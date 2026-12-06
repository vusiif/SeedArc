// SPDX-License-Identifier: GPL-3.0-or-later
// DEV-017 research tool: research container v4 (research/ideas/seed-append-r1.md, 7.5).
// EXPERIMENTAL; not the SeedArc archive format; nothing frozen. v3 (append_study.cpp, the
// tail-only baseline) was removed on 2026-12-02 with the M3 container; it is in Git history.
//
//   header (32) | gen 0: GEN record, its new dictionaries, data and redundancy records |
//   [superseded trailer + footer] | gen 1: ... | trailer | footer (24)
//
// Every generation starts with a GEN record (its Seed, key table and group table) followed by
// the dictionaries it introduces, so any prefix of the file carries what its data needs. A
// generation may keep the previous generation's Seed and dictionaries or bring its own (the
// generations form a queue); a Seed only ever applies to its own generation's files.
//
// Redundancy level (archive-wide, in the header; chosen at pack time, by recommendation or by
// the user):
//   off         no per-file records; files are listed only by trailers
//   checkpoint  a CKP record after about every N data bytes lists the files since the previous
//               one (zstd-compressed listing), so the cost hardly depends on the file count
//   file        an FIL record in front of every file
// Solid mode writes an FRM record in front of every frame unless the level is off.
//
// Records: tag (8) | body length (4) | body | CRC32C(body) (4). Every body starts with the
// record's own offset, so a record is only valid where it claims to be (copies inside stored
// data or old trailers are ignored). The trailer copies every GEN body and lists every file
// with explicit offsets; reading the whole container cross-checks the trailer against the
// records and fails closed on any difference. Recovery from a truncated or damaged file uses
// the newest intact trailer in the prefix plus every valid record, verifies every file by CRC,
// refuses conflicting copies and applies the production manifest checks (ADR-0005).
#include "append_common.hpp"
#include "seedarc/solid_archive.hpp"
#include "seedarc/safe_output.hpp"
#include "solid_plan.hpp"
#include "splitmix64/splitmix64.hpp"

#ifdef _WIN32
#include <shellapi.h>
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <iostream>
#include <mutex>
#include <numeric>
#include <optional>
#include <ranges>
#include <thread>
#include <tuple>

namespace {
using namespace seedarc::research_tools;
using namespace seedarc::research_tools::append;

constexpr std::string_view usage =
    "Research-only append study (container v4); not the SeedArc archive format.\n"
    "  append4_study --jobs N COMMAND ...   (1-16 solid frame encoder workers; same bytes)\n"
    "  append4_study --jobs auto [--memory-budget BYTES] COMMAND ...   (ADR-0009: workers from\n"
    "      half the physical memory, or BYTES; the choice is reported on stderr)\n"
    "  append4_study [--jobs ...] --stream-window jobs|all|N COMMAND ...   (DEV-052 research "
    "knob:\n"
    "      frames in flight in a parallel streamed recipe-pack, default two per worker within the\n"
    "      --jobs auto budget, `jobs` = one per worker; same bytes; reports the window wait)\n"
    "  append4_study [--jobs ...] --trailer raw|zstd COMMAND ...   (ADR-0010: trailer form of a "
    "new\n"
    "      revision-5 archive, default zstd; append keeps the archive's form)\n"
    "  append4_study trailer-recode ARCHIVE OUT raw|zstd   (one-generation archive, same records)\n"
    "  append4_study trailer-fault ARCHIVE OUT CASE   (test helper: damaged zstd trailers)\n"
    "  append4_study pack seed|explicit|solid PLAN_HEX INPUT_DIR OUT [auto|off|checkpoint|file]"
    " [CHECKPOINT_BYTES]\n"
    "  append4_study append OLD NEW_DIR OUT [segment|regroup] [--plan PLAN_HEX]\n"
    "  append4_study verify CONTAINER INPUT_DIR      (every file, byte for byte)\n"
    "  append4_study peek CONTAINER INPUT_DIR N      (N cold single-file extractions)\n"
    "  append4_study partial CONTAINER INPUT_DIR     (recovery from truncated prefixes)\n"
    "  append4_study split CONTAINER VOLUME_BYTES NEW_DIR [none|gen|dicts]   (carry; default gen)\n"
    "  append4_study vappend VOLUME_DIR NEW_DIR [--plan PLAN_HEX]   (writes new volumes only)\n"
    "  append4_study vverify VOLUME_DIR INPUT_DIR\n"
    "  append4_study vpartial VOLUME_DIR INPUT_DIR   (recovery with each volume missing)\n"
    "  append4_study search seed|coord START INPUT_DIR BUDGET_BYTES PRNG_SEED [restart|local]"
    " [STALL]\n"
    "      START: default (G5 start plan) or PLAN_HEX; restart = cold (G5), local = stop when"
    " stuck; STALL default 20\n"
    "  append4_study selftest INPUT_DIR\n"
    "  append4_study pack seed-solid|explicit-solid SOLID_PLAN_HEX INPUT_DIR OUT [off]\n"
    "  append4_study payload-compare LEFT RIGHT\n"
    "  append4_study solid-selftest INPUT_DIR\n"
    "  append4_study solid-search seed|explicit START INPUT_DIR OUT BUDGET_BYTES PRNG_SEED "
    "[near|enumerate]\n"
    "      START: default, Seed hex (seed), or rule:k (explicit)\n"
    "  append4_study bounded-pack seed|explicit FRAME_LIMIT_BYTES INPUT_DIR OUT\n"
    "  append4_study bounded-append FRAME_LIMIT_BYTES OLD NEW_DIR OUT\n"
    "  append4_study access-profile ARCHIVE INPUT_DIR UNIFORM_SAMPLE_COUNT\n"
    "  append4_study payload-fault-profile ARCHIVE INPUT_DIR\n"
    "  append4_study extract ARCHIVE PATH OUT_DIR BASENAME   (indexed read; revision-5 solid)\n"
    "  append4_study extract-profile ARCHIVE INPUT_DIR UNIFORM_SAMPLE_COUNT EMPTY_OUT_DIR\n"
    "  append4_study recipe-pack seed|explicit RECIPE INPUT_DIR OUT   (ADR-0006, mapping rev 3)\n"
    "  append4_study recipe-pack tier smallest|smaller|medium|faster|fastest INPUT_DIR OUT\n"
    "  append4_study recipe-estimate RECIPE...   (decode / pack memory estimates, JSON lines)\n"
    "      (ADR-0013 amendment 1, libseedarc's tier table: the tier's recipe;"
    " without --jobs, --jobs auto and the tier's memory budget)\n"
    "  append4_study recipe-append OLD NEW_DIR OUT [RECIPE]   (no RECIPE: keep the last one)\n"
    "  append4_study describe ARCHIVE\n"
    "  append4_study memory-estimate RECIPE   (per-worker encode memory from the codec library)\n"
    "  append4_study consolidate-check ARCHIVE [RECIPE]   (measure a one-generation rebuild)\n"
    "  append4_study consolidate ARCHIVE OUT [RECIPE]   (write it; default: last recipe)\n"
    "  append4_study drift-probe OLD_DIR NEW_DIR ZSTD_LEVEL   (append-drift references; no "
    "format)\n"
    "  append4_study codec-probe[-classes] DIR VARIANTS   (e.g. zstd-19-ldm,lzma2-9e-bcj; no "
    "format)\n"
    "  append4_study codec-probe-framed DIR VARIANTS <16MiB|32MiB|64MiB|128MiB|256MiB>\n"
    "  append4_study dup-probe DIR VARIANT <whole|16MiB|...|256MiB>   (whole-file duplicates; no "
    "format)\n"
    "  append4_study cut-probe DIR VARIANT <16MiB|...|256MiB>   (frame cut rules; no format)\n"
    "      RECIPE: solid/zstd-9/g<k>-r<rule>/frame-<whole|16MiB|32MiB|64MiB|128MiB|256MiB>"
    " or 0x Seed\n";
using Tag = std::array<char, 8>;
constexpr Tag magic{'S', 'A', 'D', 'X', 'R', '0', '0', '4'};
constexpr Tag footer_magic{'S', 'A', 'D', 'X', 'E', 'N', 'D', '4'};
constexpr std::array<Tag, 4> record_tags{{{'S', 'A', 'D', 'X', 'G', 'E', 'N', '4'},
                                          {'S', 'A', 'D', 'X', 'F', 'I', 'L', '4'},
                                          {'S', 'A', 'D', 'X', 'C', 'K', 'P', '4'},
                                          {'S', 'A', 'D', 'X', 'F', 'R', 'M', '4'}}};
enum RecordType : std::uint8_t { rec_gen = 0, rec_file = 1, rec_checkpoint = 2, rec_frame = 3 };
constexpr std::uint32_t version = 4;
constexpr std::size_t header_bytes = 32;
constexpr std::size_t footer_bytes = 24;
constexpr std::size_t record_overhead = 16;
constexpr std::size_t max_record_body = std::size_t{1} << 24;
// Largest raw solid frame a reader accepts. Only the fuzz build lowers it (append4_fuzz.cpp), so
// a mutated size field cannot make every run allocate a gigabyte.
#ifndef SEEDARC_APPEND4_MAX_FRAME_RAW
#define SEEDARC_APPEND4_MAX_FRAME_RAW codec::max_solid_bytes
#endif
constexpr std::uint64_t max_frame_raw = SEEDARC_APPEND4_MAX_FRAME_RAW;
constexpr std::uint32_t max_generations = 1024;
// ADR-0010: revision 5 may store the trailer as `raw length (8) | one zstd frame`. The raw
// length is checked against this bound before anything is allocated (the fuzz build lowers it).
#ifndef SEEDARC_APPEND4_MAX_TRAILER_RAW
#define SEEDARC_APPEND4_MAX_TRAILER_RAW (std::uint64_t{256} << 20)
#endif
constexpr std::uint64_t max_trailer_raw = SEEDARC_APPEND4_MAX_TRAILER_RAW;
constexpr std::uint32_t trailer_zstd_level = 19;
enum : std::uint32_t { flag_seed = 1, flag_solid = 2, flag_zstd_trailer = 4 };
enum : std::uint32_t { red_off = 0, red_checkpoint = 1, red_file = 2 };
constexpr std::array<const char *, 3> redundancy_names{"off", "checkpoint", "file"};
constexpr std::uint32_t min_checkpoint_bytes = 4096;
constexpr std::uint32_t max_checkpoint_bytes = 1U << 30;
// Recommendation rule "rec-r0". PROVISIONAL placeholders, not measured: the real thresholds are
// set on the dev split from H-partial and then frozen (seed-append-r1 7.5.2).
constexpr std::uint32_t default_checkpoint_bytes = 1U << 20;
constexpr std::uint64_t rec_small_archive = 4ULL << 20;
constexpr double rec_overhead_budget = 0.01;

Error bad(const char *what) {
    return {ErrorCode::integrity_error, std::string{"research container v4: "} + what};
}
int fail(const Error &e) {
    std::cerr << e.message << '\n';
    return 1;
}
std::span<const std::byte> as_bytes(const Tag &t) { return std::as_bytes(std::span{t}); }
void put_text(std::vector<std::byte> &out, std::string_view s) {
    put(out, s.size(), 2);
    for (const auto c : s) {
        out.push_back(static_cast<std::byte>(c));
    }
}
std::optional<std::string> get_text(Reader &r, std::size_t min_len) {
    const auto len = r.get(2);
    if (!len || *len < min_len || *len > max_path || r.bytes.size() - r.at < *len) {
        return std::nullopt;
    }
    std::string s(reinterpret_cast<const char *>(r.bytes.data() + r.at),
                  static_cast<std::size_t>(*len));
    r.at += static_cast<std::size_t>(*len);
    return s;
}

#include "append4_container.hpp"

#include "append4_decode.hpp"

#include "append4_encode.hpp"

// ---- reporting ----------------------------------------------------------------------------------
std::string parts_json(const Model &m, std::span<const std::byte> bytes) {
    std::uint64_t dicts = 0, data = 0, gen_records = 0, key_tables = 0;
    for (std::size_t i = 0; i < m.gens.size(); ++i) {
        const auto &g = m.gens[i];
        const auto record_end = g.record_offset + record_overhead + g.body.size();
        gen_records += record_overhead + g.body.size();
        for (const auto &grp : g.groups) {
            dicts += grp.dict_offset >= record_end ? grp.dict_size : 0;
        }
        key_tables += 4;
        for (const auto &key : g.grouping.keys | std::views::keys) {
            key_tables += 2 + key.size() + 1;
        }
    }
    for (const auto &e : m.entries) {
        for (const auto &b : e.blocks) {
            data += b.stored;
        }
    }
    for (const auto &f : m.frames) {
        data += f.stored;
    }
    const auto redundancy =
        m.record_bytes[rec_file] + m.record_bytes[rec_checkpoint] + m.record_bytes[rec_frame];
    const auto trailer = bytes.size() - footer_bytes - m.trailer_offset;
    const auto stale = m.trailer_offset - header_bytes - gen_records - dicts - data - redundancy;
    // Group metadata (H-meta): key tables plus the Seed records, or per-file group bytes (in the
    // trailer, and uncompressed in FIL records when the level is "file").
    const auto per_file = m.header.explicit_groups()
                              ? m.entries.size() * (m.header.redundancy == red_file ? 2U : 1U)
                              : 0U;
    const auto group_meta = key_tables +
                            ((m.header.seed() || m.header.revision == 5) ? 8 * m.gens.size() : 0) +
                            per_file;
    return "\"container_revision\":" + std::to_string(m.header.revision) +
           ",\"strategy_revision\":" +
           std::to_string(m.header.revision == 5 ? solid_seed_revision : seed_revision) +
           ",\"container_bytes\":" + std::to_string(bytes.size()) + ",\"redundancy\":\"" +
           redundancy_names[m.header.redundancy] +
           "\",\"checkpoint_bytes\":" + std::to_string(m.header.checkpoint_bytes) +
           ",\"parts\":{\"header\":" + std::to_string(header_bytes) +
           ",\"generation_records\":" + std::to_string(gen_records) +
           ",\"dictionaries\":" + std::to_string(dicts) + ",\"data\":" + std::to_string(data) +
           ",\"redundancy_records\":" + std::to_string(redundancy) +
           ",\"stale_trailers\":" + std::to_string(stale) +
           ",\"trailer\":" + std::to_string(trailer) +
           ",\"footer\":" + std::to_string(footer_bytes) +
           ",\"group_metadata\":" + std::to_string(group_meta) +
           "},\"files\":" + std::to_string(m.entries.size()) +
           ",\"generations\":" + std::to_string(m.gens.size());
}

std::optional<Plan> plan_arg(std::string_view hex) {
    const auto seed = hex32(hex);
    const auto plan = seed ? decode_seed(*seed) : std::nullopt;
    if (!plan || canonical(*plan) != *plan) {
        return std::nullopt;
    }
    return plan;
}

std::uint64_t input_bytes_of(const std::vector<InputFile> &files) {
    std::uint64_t n = 0;
    for (const auto &f : files) {
        n += f.data.size();
    }
    return n;
}

#include "append4_volumes.hpp"

#include "append4_plan_search.hpp"

#include "append4_commands.hpp"

std::optional<std::uint32_t> redundancy_arg(std::string_view s, bool &ok) {
    ok = true;
    for (std::uint32_t red = red_off; red <= red_file; ++red) {
        if (s == redundancy_names[red]) {
            return red;
        }
    }
    ok = s == "auto";
    return std::nullopt;
}
#include "bounded_solid.hpp"
#include "bounded_extract.hpp"
#include "stream_pack.hpp"
#include "recipe_commands.hpp"
#include "drift_probe.hpp"
#include "codec_probe.hpp"
#include "dup_probe.hpp"
#include "cut_probe.hpp"

// Command-line arguments as UTF-8. On Windows argv is in the ANSI code page, which cannot carry
// every path (archive-internal paths such as 源/文件.txt included), so the wide command line is
// converted instead.
std::optional<std::vector<std::string>> utf8_arguments([[maybe_unused]] int argc,
                                                       [[maybe_unused]] char *argv[]) {
#ifdef _WIN32
    int count = 0;
    const auto free_args = [](wchar_t **p) { LocalFree(p); };
    const std::unique_ptr<wchar_t *, decltype(free_args)> wide(
        CommandLineToArgvW(GetCommandLineW(), &count), free_args);
    if (!wide || count < 1) {
        return std::nullopt;
    }
    std::vector<std::string> out;
    for (int i = 0; i < count; ++i) {
        const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.get()[i], -1,
                                             nullptr, 0, nullptr, nullptr);
        if (size <= 0) {
            return std::nullopt;
        }
        std::string text(static_cast<std::size_t>(size), '\0');
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.get()[i], -1, text.data(), size,
                                nullptr, nullptr) != size) {
            return std::nullopt;
        }
        text.pop_back();
        out.push_back(std::move(text));
    }
    return out;
#else
    return std::vector<std::string>(argv, argv + argc);
#endif
}

} // namespace

// append4_fuzz.cpp includes this file for its parsers and has its own entry point; the command
// dispatcher is still compiled there under another name, so every command stays referenced.
#ifdef SEEDARC_APPEND4_NO_MAIN
int append4_study_main(int argc, char *argv[]) {
#else
int main(int argc, char *argv[]) {
#endif
    const auto owned = utf8_arguments(argc, argv);
    if (!owned) {
        std::cerr << "command line is not valid Unicode\n";
        return 2;
    }
    std::vector<std::string_view> a(owned->begin(), owned->end());
    // Leading option for every writing command; it changes speed and memory, never the bytes.
    bool jobs_given = false;
    if (a.size() >= 3 && a[1] == "--jobs") {
        jobs_given = true;
        const auto jobs = number(a[2]);
        if (a[2] == "auto") {
            auto_encode_jobs = true;
        } else if (!jobs || *jobs < 1 || *jobs > max_encode_jobs || std::to_string(*jobs) != a[2]) {
            std::cerr << usage;
            return 2;
        } else {
            encode_jobs = static_cast<std::size_t>(*jobs);
        }
        a.erase(a.begin() + 1, a.begin() + 3);
        // Only with auto: an explicit budget in bytes instead of half the physical memory.
        if (auto_encode_jobs && a.size() >= 3 && a[1] == "--memory-budget") {
            const auto budget = number(a[2]);
            if (!budget || *budget == 0 || std::to_string(*budget) != a[2]) {
                std::cerr << usage;
                return 2;
            }
            memory_budget_override = *budget;
            a.erase(a.begin() + 1, a.begin() + 3);
        }
    }
    if (a.size() >= 3 && a[1] == "--stream-window") {
        const auto frames = number(a[2]);
        if (a[2] == "jobs") {
            stream_window_override = StreamWindow{0, true};
        } else if (a[2] == "all") {
            stream_window_override = StreamWindow{0, false};
        } else if (!frames || *frames < 1 || *frames > 65536 || std::to_string(*frames) != a[2]) {
            std::cerr << usage;
            return 2;
        } else {
            stream_window_override = StreamWindow{static_cast<std::size_t>(*frames), false};
        }
        a.erase(a.begin() + 1, a.begin() + 3);
    }
    // ADR-0010: the trailer form of a newly written revision-5 archive (default zstd).
    if (a.size() >= 3 && a[1] == "--trailer") {
        if (a[2] != "raw" && a[2] != "zstd") {
            std::cerr << usage;
            return 2;
        }
        trailer_zstd_override = a[2] == "zstd";
        a.erase(a.begin() + 1, a.begin() + 3);
    }
    if (a.size() == 5 && a[1] == "trailer-recode" && (a[4] == "raw" || a[4] == "zstd")) {
        return cmd_trailer_recode(native(a[2]), native(a[3]), a[4] == "zstd");
    }
    if (a.size() == 5 && a[1] == "trailer-fault") {
        return cmd_trailer_fault(native(a[2]), native(a[3]), a[4]);
    }
    if (a.size() == 6 && a[1] == "bounded-pack") {
        const auto cap = number(a[3]);
        if (!cap || *cap == 0 || *cap > codec::max_solid_bytes ||
            (a[2] != "seed" && a[2] != "explicit")) {
            std::cerr << usage;
            return 2;
        }
        return cmd_pack(a[2] == "seed" ? "seed-solid" : "explicit-solid", "0x0", native(a[4]),
                        native(a[5]), red_off, 0, *cap);
    }
    if (a.size() == 6 && a[1] == "bounded-append") {
        const auto cap = number(a[2]);
        if (!cap || *cap == 0 || *cap > codec::max_solid_bytes) {
            std::cerr << usage;
            return 2;
        }
        return cmd_append(native(a[3]), native(a[4]), native(a[5]), "segment", std::nullopt, *cap,
                          true);
    }
    if (a.size() == 5 && a[1] == "access-profile") {
        const auto count = number(a[4]);
        if (!count || *count == 0 || *count > 1000) {
            return 2;
        }
        return cmd_access_profile(native(a[2]), native(a[3]), static_cast<std::size_t>(*count));
    }
    if (a.size() == 4 && a[1] == "payload-fault-profile") {
        return cmd_payload_fault_profile(native(a[2]), native(a[3]));
    }
    if (a.size() >= 3 && a[1] == "recipe-estimate") {
        return cmd_recipe_estimate(std::span<const std::string_view>{a}.subspan(2));
    }
    if (a.size() == 6 && a[1] == "recipe-pack" && a[2] == "tier") {
        return cmd_recipe_pack_tier(a[3], native(a[4]), native(a[5]), jobs_given);
    }
    if (a.size() == 6 && a[1] == "recipe-pack") {
        return cmd_recipe_pack(a[2], a[3], native(a[4]), native(a[5]));
    }
    if ((a.size() == 5 || a.size() == 6) && a[1] == "recipe-append") {
        return cmd_recipe_append(native(a[2]), native(a[3]), native(a[4]),
                                 a.size() == 6 ? std::optional{a[5]} : std::nullopt);
    }
    if (a.size() == 5 && a[1] == "drift-probe") {
        const auto zstd_level = number(a[4]);
        if (!zstd_level || *zstd_level < 1 || *zstd_level > 19) {
            return 2;
        }
        return cmd_drift_probe(native(a[2]), native(a[3]), static_cast<std::uint32_t>(*zstd_level));
    }
    if ((a.size() == 3 || a.size() == 4) && a[1] == "consolidate-check") {
        return cmd_consolidate(native(a[2]), std::nullopt,
                               a.size() == 4 ? std::optional{a[3]} : std::nullopt);
    }
    if ((a.size() == 4 || a.size() == 5) && a[1] == "consolidate") {
        return cmd_consolidate(native(a[2]), native(a[3]),
                               a.size() == 5 ? std::optional{a[4]} : std::nullopt);
    }
    if (a.size() == 4 && (a[1] == "codec-probe" || a[1] == "codec-probe-classes")) {
        return cmd_codec_probe(native(a[2]), a[3],
                               a[1] == "codec-probe-classes" ? ProbeMode::classes : ProbeMode::whole);
    }
    if (a.size() == 5 && a[1] == "codec-probe-framed") {
        // Only the recipe frame steps (not "whole"), spelled as in the recipe text.
        for (std::size_t i = 1; i < recipe_frame_limits.size(); ++i) {
            if (a[4] == std::to_string(recipe_frame_limits[i] >> 20) + "MiB") {
                return cmd_codec_probe(native(a[2]), a[3], ProbeMode::framed, recipe_frame_limits[i]);
            }
        }
        std::cerr << "unknown frame limit: " << a[4] << "\n";
        return 2;
    }
    if (a.size() == 5 && a[1] == "dup-probe") {
        return cmd_dup_probe(native(a[2]), a[3], a[4]);
    }
    if (a.size() == 5 && a[1] == "cut-probe") {
        return cmd_cut_probe(native(a[2]), a[3], a[4]);
    }
    if (a.size() == 3 && a[1] == "describe") {
        return cmd_describe(native(a[2]));
    }
    if (a.size() == 3 && a[1] == "memory-estimate") {
        return cmd_memory_estimate(a[2]);
    }
    if (a.size() == 6 && a[1] == "extract") {
        return cmd_extract(native(a[2]), a[3], native(a[4]), a[5]);
    }
    if (a.size() == 6 && a[1] == "extract-profile") {
        const auto count = number(a[4]);
        if (!count || *count == 0 || *count > 1000) {
            return 2;
        }
        return cmd_extract_profile(native(a[2]), native(a[3]), static_cast<std::size_t>(*count),
                                   native(a[5]));
    }
    if ((a.size() == 8 || a.size() == 9) && a[1] == "solid-search" &&
        (a[2] == "seed" || a[2] == "explicit")) {
        const bool seeded = a[2] == "seed";
        const auto bits = hex32(a[3]);
        const auto start = a[3] == "default" ? std::optional{Plan{}}
                           : seeded          ? (bits ? decode_solid_seed(*bits) : std::nullopt)
                                             : parse_solid_explicit(a[3]);
        const auto budget = number(a[6]), prng = number(a[7]);
        const std::string policy = a.size() == 9 ? std::string{a[8]} : "near";
        if (!start || !budget || !prng || (policy != "near" && policy != "enumerate")) {
            std::cerr << "invalid solid search arguments\n";
            return 2;
        }
        return cmd_solid_search(seeded, *start, native(a[4]), native(a[5]), *budget, *prng, policy);
    }
    if (a.size() == 4 && a[1] == "payload-compare") {
        return cmd_payload_compare(native(a[2]), native(a[3]));
    }
    if (a.size() == 3 && a[1] == "solid-selftest") {
        return cmd_solid_selftest(native(a[2]));
    }
    if (a.size() >= 6 && a.size() <= 8 && a[1] == "pack" &&
        (a[2] == "seed" || a[2] == "explicit" || a[2] == "solid" || a[2] == "seed-solid" ||
         a[2] == "explicit-solid")) {
        bool ok = true;
        const auto wanted = a.size() >= 7 ? redundancy_arg(a[6], ok) : std::nullopt;
        std::uint64_t cpb = default_checkpoint_bytes;
        if (a.size() == 8) {
            const auto n = number(a[7]);
            ok = ok && n && *n >= min_checkpoint_bytes && *n <= max_checkpoint_bytes;
            cpb = n.value_or(0);
        }
        if (!ok) {
            std::cerr << usage;
            return 2;
        }
        return cmd_pack(std::string{a[2]}, a[3], native(a[4]), native(a[5]), wanted,
                        static_cast<std::uint32_t>(cpb));
    }
    if (a.size() >= 5 && a.size() <= 8 && a[1] == "append") {
        std::string how = "segment";
        std::optional<Plan> plan;
        for (std::size_t i = 5; i < a.size(); ++i) {
            if (a[i] == "segment" || a[i] == "regroup") {
                how = std::string{a[i]};
                continue;
            }
            if (a[i] != "--plan" || i + 1 == a.size() || plan) {
                std::cerr << usage; // unknown token, missing value or a second --plan
                return 2;
            }
            plan = plan_arg(a[i + 1]);
            ++i;
            if (!plan) {
                std::cerr << usage;
                return 2;
            }
        }
        return cmd_append(native(a[2]), native(a[3]), native(a[4]), how, plan);
    }
    if (a.size() == 4 && a[1] == "verify") {
        return cmd_verify(native(a[2]), native(a[3]));
    }
    if (a.size() == 5 && a[1] == "peek") {
        const auto n = number(a[4]);
        if (!n || *n == 0 || *n > 10000) {
            std::cerr << usage;
            return 2;
        }
        return cmd_peek(native(a[2]), native(a[3]), static_cast<std::size_t>(*n));
    }
    if (a.size() == 4 && a[1] == "partial") {
        return cmd_partial(native(a[2]), native(a[3]));
    }
    if (a.size() == 3 && a[1] == "selftest") {
        return cmd_selftest(native(a[2]));
    }
    if ((a.size() == 5 || a.size() == 6) && a[1] == "split") {
        const auto n = number(a[3]);
        std::uint32_t mode = carry_gen;
        if (a.size() == 6) {
            const auto it = std::ranges::find(carry_names, a[5]);
            mode = it == carry_names.end() ? 99U
                                           : static_cast<std::uint32_t>(it - carry_names.begin());
        }
        if (!n || *n < min_volume_bytes || *n > max_logical || mode > carry_dicts) {
            std::cerr << usage;
            return 2;
        }
        return cmd_split(native(a[2]), *n, native(a[4]), mode);
    }
    if ((a.size() == 4 || a.size() == 6) && a[1] == "vappend") {
        std::optional<Plan> plan;
        if (a.size() == 6) {
            plan = a[4] == "--plan" ? plan_arg(a[5]) : std::nullopt;
            if (!plan) {
                std::cerr << usage;
                return 2;
            }
        }
        return cmd_vappend(native(a[2]), native(a[3]), plan);
    }
    if (a.size() == 4 && a[1] == "vverify") {
        return cmd_vverify(native(a[2]), native(a[3]));
    }
    if (a.size() == 4 && a[1] == "vpartial") {
        return cmd_vpartial(native(a[2]), native(a[3]));
    }
    if (a.size() >= 7 && a.size() <= 9 && a[1] == "search" && (a[2] == "seed" || a[2] == "coord")) {
        const auto start = a[3] == "default" ? std::optional{default_start()} : plan_arg(a[3]);
        const auto budget = number(a[5]);
        const auto prng = number(a[6]);
        const bool restart = a.size() < 8 || a[7] == "restart";
        const auto stall = a.size() == 9 ? number(a[8]) : std::optional<std::uint64_t>{20};
        if (!start || !budget || *budget == 0 || !prng ||
            (a.size() >= 8 && a[7] != "restart" && a[7] != "local") || !stall || *stall == 0 ||
            *stall > 10000) {
            std::cerr << usage;
            return 2;
        }
        return cmd_search(std::string{a[2]}, *start, native(a[4]), *budget, *prng, restart,
                          static_cast<int>(*stall));
    }
    std::cerr << usage;
    return 2;
}
