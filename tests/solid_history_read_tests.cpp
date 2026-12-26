// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 6.1 tests for ADR-0035 (format version 2 archive with history):
// footer feature bits, content_flags, incremental state machine, bounded-memory O(M log N) path
// validation, describe/list/extract/verify at any generation, bad-archive matrix, explicit
// refusals (append/remove/splice/non-prefix split/plain consolidate), and prefix split / strip /
// protect / encrypt-decrypt round trips.

#include "codec/sha256.hpp"
#include "codec/solid.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/encryption.hpp"
#include "solid/history.hpp"
#include "solid/recipe.hpp"
#include "test_fixture.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <psapi.h>
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using seedarc::ErrorCode;
using namespace seedarc::experimental;
namespace codec = seedarc::experimental::codec;
namespace solid = seedarc::experimental::solid;
using Bytes = std::vector<std::byte>;

int failures = 0;

void check(bool cond, const std::string &msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << '\n';
        ++failures;
    }
}

template <class T>
void check_code(const std::expected<T, seedarc::Error> &r, ErrorCode code, const std::string &msg) {
    if (r || r.error().code != code) {
        std::cerr << "FAIL: " << msg << " (got "
                  << (r ? std::string{"success"}
                        : std::to_string(static_cast<int>(r.error().code)) + ": " +
                              r.error().message)
                  << ")\n";
        ++failures;
    }
}

Bytes to_bytes(std::string_view s) {
    const auto v = std::as_bytes(std::span{s});
    return {v.begin(), v.end()};
}

std::string read_str(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

void write_bytes(const fs::path &p, std::span<const std::byte> data) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()),
              static_cast<std::streamsize>(data.size()));
}

Bytes read_bytes(const fs::path &p) {
    const auto s = read_str(p);
    return to_bytes(s);
}

// Helper to build a valid format v2 history (or plain) archive in memory generation by generation,
// using real compressed frames (zstd-3, single group) and `addition_tail`.
struct StoredSpec {
    std::string path;
    std::string content;
    std::int64_t modified = 1'700'000'000'000'000'000LL;
    bool alias_prev = false; // share exact frame_offset with previous entry of identical content
};

struct GenSpec {
    std::vector<StoredSpec> files; // must be in strict byte order
    std::vector<std::string> dirs; // strict byte order
    std::vector<std::string> deleted_files;
    std::vector<std::string> deleted_dirs;
    std::vector<solid::CrossRef> refs;
    std::optional<std::int64_t> added_time;
    std::string note;
};

struct BuiltArchive {
    Bytes bytes;
    solid::Index index;
};

BuiltArchive build_history_archive(std::span<const GenSpec> gens, bool history = true) {
    const auto recipe = *solid::parse_recipe("solid/zstd-3/g1-r0/frame-16MiB/dedup", 2);
    Bytes out;
    const auto hdr = solid::header_v2();
    out.insert(out.end(), hdr.begin(), hdr.end());

    solid::Index m;
    m.format = solid::format_version_2;
    m.history = history;

    for (std::uint32_t g = 0; g < gens.size(); ++g) {
        const auto &spec = gens[g];
        solid::Generation gen;
        gen.recipe = recipe;
        gen.grouping.other = 0;
        gen.record_offset = out.size();
        gen.first_file = static_cast<std::uint32_t>(m.entries.size());
        gen.first_frame = static_cast<std::uint32_t>(m.frames.size());

        // Pack all non-alias files of this generation into a single frame (if any files exist).
        if (!spec.files.empty()) {
            Bytes raw_frame;
            std::map<std::string, std::uint64_t> content_offset;
            for (const auto &f : spec.files) {
                solid::Entry e;
                e.path = f.path;
                e.size = f.content.size();
                e.modified = f.modified;
                e.frame = gen.first_frame;
                e.frames = 1;
                e.group = 0;
                const auto b = to_bytes(f.content);
                e.crc = crc32c(b);
                if (f.alias_prev && !f.content.empty() && content_offset.contains(f.content)) {
                    e.frame_offset = content_offset[f.content];
                } else {
                    e.frame_offset = raw_frame.size();
                    if (!f.content.empty() && !content_offset.contains(f.content)) {
                        content_offset.emplace(f.content, e.frame_offset);
                    }
                    raw_frame.insert(raw_frame.end(), b.begin(), b.end());
                }
                m.entries.push_back(std::move(e));
            }
            if (raw_frame.empty()) {
                raw_frame.push_back(std::byte{0}); // 1-byte raw floor for all-empty-files frame
            }
            const auto packed =
                codec::compress_solid_codec(recipe.fields.codec, recipe.fields.level, raw_frame,
                                            recipe.fields.extreme, solid::dict_size(recipe.fields));
            check(packed.has_value(), "compress_solid_codec in test helper");
            solid::Frame frame;
            frame.offset = out.size();
            frame.raw = raw_frame.size();
            frame.stored = packed->size();
            frame.group = 0;
            frame.generation = g;
            auto facts = solid::frame_facts(recipe.fields, 0, frame.raw);
            facts.sha256 = codec::sha256({*packed});
            out.insert(out.end(), packed->begin(), packed->end());
            m.frames.push_back(frame);
            m.facts.push_back(facts);
        }

        gen.end_file = static_cast<std::uint32_t>(m.entries.size());
        gen.end_frame = static_cast<std::uint32_t>(m.frames.size());
        m.generations.push_back(gen);

        solid::Addition add;
        add.directories = spec.dirs;
        add.deleted_files = spec.deleted_files;
        add.deleted_dirs = spec.deleted_dirs;
        add.refs = spec.refs;
        add.added_time = spec.added_time;
        add.note = spec.note;
        m.additions.push_back(std::move(add));

        m.trailer_offset = out.size();
        const auto tail = solid::addition_tail(m);
        check(tail.has_value(), "addition_tail in test helper");
        if (tail) {
            out.insert(out.end(), tail->begin(), tail->end());
        }
    }
    return {std::move(out), std::move(m)};
}

std::expected<solid::Index, seedarc::Error> read_mem(const Bytes &bytes) {
    return solid::read_index_v2(
        [&](std::uint64_t off, std::uint64_t sz) -> std::expected<Bytes, seedarc::Error> {
            if (off > bytes.size() || sz > bytes.size() - off) {
                return std::unexpected(
                    seedarc::Error{ErrorCode::malformed_archive, "out of bounds"});
            }
            return Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(off),
                         bytes.begin() + static_cast<std::ptrdiff_t>(off + sz));
        },
        bytes.size());
}

void patch_u64_le(Bytes &b, std::size_t off, std::uint64_t val) {
    for (std::size_t i = 0; i < 8; ++i) {
        b[off + i] = static_cast<std::byte>((val >> (8 * i)) & 0xff);
    }
}

void patch_u32_le(Bytes &b, std::size_t off, std::uint32_t val) {
    for (std::size_t i = 0; i < 4; ++i) {
        b[off + i] = static_cast<std::byte>((val >> (8 * i)) & 0xff);
    }
}

void fix_footer_crc(Bytes &b, std::size_t footer_at) {
    const auto crc = crc32c(std::span<const std::byte>{b}.subspan(footer_at, 32));
    patch_u32_le(b, footer_at + 32, crc);
}

void test_feature_bits_and_footer(const fs::path &work) {
    const GenSpec g0{
        {{"hello.txt", "hello world", 1'700'000'000'000'000'000LL, false}},
        {},
        {},
        {},
        {},
        1'700'000'001'000'000'000LL,
        "gen0",
    };
    const auto hist = build_history_archive(std::span{&g0, 1}, true);
    const auto plain = build_history_archive(std::span{&g0, 1}, false);

    // 1. Plain v2 has feature=0 and history=false.
    {
        const auto idx = read_mem(plain.bytes);
        check(idx.has_value(), "plain v2 opens");
        if (idx) {
            check(!idx->history, "plain v2 history is false");
            check(idx->additions[0].recovery.kind == Recovery::Kind::none, "plain v2 no recovery");
        }
    }

    // 2. History-only v2 has feature=0x02, history=true, and is NOT misclassified as recovery.
    {
        const std::size_t footer_at = hist.bytes.size() - solid::footer_v2_bytes;
        solid::Reader r{hist.bytes, footer_at + 24};
        check(r.get(8) == 2ULL, "history-only footer features == 0x02");

        const auto p = work / "hist_only.sarc";
        write_bytes(p, hist.bytes);
        const auto d = describe_archive(p);
        check(d.has_value(), "describe history-only archive succeeds");
        if (d) {
            check(d->history, "describe reports history == true");
            check(d->generations.size() == 1, "describe has 1 generation");
            check(d->generations[0].recovery.kind == Recovery::Kind::none,
                  "history-only archive is NOT misclassified as recovery");
            check(d->generations[0].recovery_bytes == 0, "history-only recovery_bytes == 0");
        }
    }

    // 3. Extra gap bytes between SARCAUX2 and SARCEND2 on history-only (no recovery) MUST fail.
    {
        Bytes gapped = hist.bytes;
        const std::size_t footer_at = gapped.size() - solid::footer_v2_bytes;
        gapped.insert(gapped.begin() + static_cast<std::ptrdiff_t>(footer_at), 8, std::byte{0});
        const std::size_t new_footer = gapped.size() - solid::footer_v2_bytes;
        patch_u64_le(gapped, new_footer, new_footer);
        fix_footer_crc(gapped, new_footer);
        check_code(read_mem(gapped), ErrorCode::malformed_archive,
                   "history-only archive with gap between aux and footer is refused");
    }

    // 4. Unknown feature bits 2..63 MUST fail with unsupported_feature.
    for (int bit : {2, 3, 15, 63}) {
        Bytes bad = hist.bytes;
        const std::size_t footer_at = bad.size() - solid::footer_v2_bytes;
        patch_u64_le(bad, footer_at + 24, (std::uint64_t{1} << 1) | (std::uint64_t{1} << bit));
        fix_footer_crc(bad, footer_at);
        check_code(read_mem(bad), ErrorCode::unsupported_feature,
                   "unknown feature bit " + std::to_string(bit) + " refused as unsupported");
    }

    // 5. Footer history=1 with content_flags=0 (and vice versa) MUST fail.
    {
        Bytes flip1 = plain.bytes;
        const std::size_t footer_at = flip1.size() - solid::footer_v2_bytes;
        patch_u64_le(flip1, footer_at + 24, 2ULL);
        fix_footer_crc(flip1, footer_at);
        check_code(read_mem(flip1), ErrorCode::malformed_archive,
                   "footer history=1 with content_flags=0 refused");

        Bytes flip2 = hist.bytes;
        const std::size_t hfooter = flip2.size() - solid::footer_v2_bytes;
        patch_u64_le(flip2, hfooter + 24, 0ULL);
        fix_footer_crc(flip2, hfooter);
        check_code(read_mem(flip2), ErrorCode::malformed_archive,
                   "footer history=0 with content_flags=1 refused");
    }
}

void test_multigen_read_extract_and_ops(const fs::path &work) {
    const std::string a_v0 = "alpha version 0 content\n";
    const std::string a_v1 = "alpha version 1 updated content\n";
    const std::string dup_body = "duplicate payload shared across two aliases and a ref\n";
    const std::string keep_body = "file that gets renamed across generations\n";
    const std::string sub_body = "file that gets deleted in gen 1\n";
    const std::string swap_v0 = "originally a file before swapping to empty dir\n";
    const std::string swap_v3 = "restored as a file after being an empty dir\n";

    constexpr std::int64_t t0 = 1'700'000'000'000'000'000LL;
    constexpr std::int64_t t1 = 1'700'000'100'000'000'000LL;
    constexpr std::int64_t t2 = 1'700'000'200'000'000'000LL;
    constexpr std::int64_t t3 = 1'700'000'300'000'000'000LL;

    // Gen 0 entries (strict byte order):
    //   0: a.txt
    //   1: dir/keep.txt
    //   2: dir/sub.txt
    //   3: dup1.txt
    //   4: dup2.txt (intra-gen alias of dup1.txt)
    //   5: swap_item
    GenSpec g0;
    g0.files = {
        {"a.txt", a_v0, t0, false},           {"dir/keep.txt", keep_body, t0, false},
        {"dir/sub.txt", sub_body, t0, false}, {"dup1.txt", dup_body, t0, false},
        {"dup2.txt", dup_body, t0, true},     {"swap_item", swap_v0, t0, false},
    };
    g0.dirs = {"empty_a", "empty_b"};
    g0.added_time = t0;
    g0.note = "snapshot 0";

    // Gen 1:
    //   - modify a.txt
    //   - add empty_a/child.txt (implicitly clears empty_a!)
    //   - add D_1 = {"empty_b/nested", "swap_item"} (empty_b/nested implicitly clears empty_b;
    //     swap_item replaces deleted file swap_item!)
    //   - delete dir/keep.txt, dir/sub.txt, swap_item
    //   - H3 refs: dup1.txt (mtime only -> (0, 3)), moved/keep.txt (rename -> (0, 1))
    GenSpec g1;
    g1.files = {
        {"a.txt", a_v1, t1, false},
        {"empty_a/child.txt", "child inside previously empty dir\n", t1, false},
    };
    g1.dirs = {"empty_b/nested", "swap_item"};
    g1.deleted_files = {"dir/keep.txt", "dir/sub.txt", "swap_item"};
    g1.refs = {
        {"dup1.txt", t1, 0, 3, dup_body.size(), crc32c(to_bytes(dup_body))},
        {"moved/keep.txt", t0, 0, 1, keep_body.size(), crc32c(to_bytes(keep_body))},
    };
    g1.added_time = t1;
    g1.note = "snapshot 1";

    // Gen 2 (0 stored files, 0 frames!):
    //   - case-only rename moved/keep.txt -> MOVED/Keep.txt (via H3 ref -> (0, 1))
    //   - delete empty_b/nested
    GenSpec g2;
    g2.deleted_files = {"moved/keep.txt"};
    g2.deleted_dirs = {"empty_b/nested"};
    g2.refs = {
        {"MOVED/Keep.txt", t2, 0, 1, keep_body.size(), crc32c(to_bytes(keep_body))},
    };
    g2.added_time = t2;
    g2.note = "snapshot 2 (refs & deletes only)";

    // Gen 3:
    //   - swap empty dir swap_item back to stored file swap_item
    //   - revert a.txt to Gen 0 content via H3 ref -> (0, 0)
    GenSpec g3;
    g3.files = {
        {"swap_item", swap_v3, t3, false},
    };
    g3.deleted_dirs = {"swap_item"};
    g3.refs = {
        {"a.txt", t3, 0, 0, a_v0.size(), crc32c(to_bytes(a_v0))},
    };
    g3.added_time = t3;
    g3.note = "snapshot 3";

    const std::vector<GenSpec> specs = {g0, g1, g2, g3};
    const auto built = build_history_archive(specs, true);
    const auto arc = work / "multi.sarc";
    write_bytes(arc, built.bytes);

    // 1. Verify entire history archive.
    {
        const auto v = verify_archive(arc);
        check(v.has_value(), "verify_archive on 4-gen history archive");
        if (v) {
            check(v->files == 9, "verify checks all 9 stored entries across all generations");
            check(v->frames == 3, "verify checks all 3 frames (gen 2 had 0 frames)");
        }
    }

    // 2. Describe archive.
    {
        const auto d = describe_archive(arc);
        check(d.has_value(), "describe_archive on 4-gen history archive");
        if (d) {
            check(d->history, "describe history == true");
            check(d->generations.size() == 4, "describe 4 generations");
            // Latest snapshot (Gen 3) has: MOVED/Keep.txt, a.txt, dup1.txt, dup2.txt,
            // empty_a/child.txt, swap_item = 6 files, 0 empty dirs.
            check(d->files == 6, "describe latest snapshot files == 6");
            check(d->empty_directories == 0, "describe latest snapshot empty_directories == 0");
            check(d->stored_files == 9, "describe cumulative stored_files == 9");
            check(d->ref_files == 4, "describe cumulative ref_files == 4");
            check(d->generations[1].ref_files == 2 && d->generations[1].deleted_files == 3,
                  "describe gen 1 delta counts");
            check(d->generations[2].files == 0 && d->generations[2].frames == 0 &&
                      d->generations[2].ref_files == 1 && d->generations[2].deleted_dirs == 1,
                  "describe gen 2 zero-frame delta counts");
        }
    }

    // 3. list_archive at default (latest = 3) and each --at k, checking ListedFile semantics.
    {
        const auto l_def = list_archive(arc);
        check(l_def.has_value(), "list_archive default");
        if (l_def) {
            check(l_def->history && l_def->snapshot_generation == 3,
                  "default list shows snapshot 3");
            check(l_def->files.size() == 6 && l_def->empty_directories.empty(),
                  "snapshot 3 has 6 files and 0 empty dirs");
            const auto find_file = [&](std::string_view path) -> const ListedFile * {
                for (const auto &f : l_def->files) {
                    if (f.path == path) {
                        return &f;
                    }
                }
                return nullptr;
            };
            const auto *f_moved = find_file("MOVED/Keep.txt");
            check(f_moved != nullptr, "MOVED/Keep.txt present in snapshot 3");
            if (f_moved != nullptr) {
                check(f_moved->generation == 2, "H3 ref generation == 2 (when ref was created)");
                check(f_moved->source_generation == std::optional<std::uint32_t>{0},
                      "H3 ref source_generation == 0");
                check(f_moved->first_frame == 0 && f_moved->frames == 1 && !f_moved->alias,
                      "H3 ref frame points to gen 0 frame and alias == false");
            }
            const auto *f_dup2 = find_file("dup2.txt");
            check(f_dup2 != nullptr && f_dup2->alias && !f_dup2->source_generation.has_value(),
                  "intra-gen alias keeps alias == true and source_generation == nullopt");
            const auto *f_dup1 = find_file("dup1.txt");
            check(f_dup1 != nullptr && f_dup1->generation == 1 &&
                      f_dup1->source_generation == std::optional<std::uint32_t>{0} &&
                      !f_dup1->alias,
                  "mtime-updated dup1.txt is H3 ref from gen 1 to gen 0");
            const auto *f_a = find_file("a.txt");
            check(f_a != nullptr && f_a->generation == 3 &&
                      f_a->source_generation == std::optional<std::uint32_t>{0} &&
                      f_a->size == a_v0.size(),
                  "reverted a.txt in snapshot 3 points to gen 0");
        }

        // Snapshot 1 should have empty dirs {"empty_b/nested", "swap_item"} (empty_a & empty_b
        // implicitly removed!).
        ListOptions opt1;
        opt1.at_generation = 1;
        const auto l1 = list_archive(arc, opt1);
        check(l1.has_value(), "list_archive --at 1");
        if (l1) {
            check(l1->snapshot_generation == 1, "snapshot 1 index");
            check(l1->empty_directories == std::vector<std::string>{"empty_b/nested", "swap_item"},
                  "snapshot 1 empty dirs: empty_a & empty_b implicitly removed");
            check(l1->files.size() == 5, "snapshot 1 has 5 live files");
        }

        ListOptions bad_at;
        bad_at.at_generation = 4;
        check_code(list_archive(arc, bad_at), ErrorCode::invalid_argument,
                   "list_archive --at out of range refused");
    }

    // 4. extract_archive at every snapshot 0..3 and verify exact contents.
    {
        for (std::uint32_t k = 0; k < 4; ++k) {
            const auto dir = work / ("extract_g" + std::to_string(k));
            ExtractOptions opts;
            opts.at_generation = k;
            const auto ex = extract_archive(arc, dir, {}, opts);
            check(ex.has_value(), "extract_archive --at " + std::to_string(k));
        }
        check(read_str(work / "extract_g0/a.txt") == a_v0, "gen 0 a.txt content");
        check(read_str(work / "extract_g0/dir/keep.txt") == keep_body, "gen 0 dir/keep.txt");
        check(read_str(work / "extract_g0/swap_item") == swap_v0, "gen 0 swap_item file");
        check(fs::is_directory(work / "extract_g0/empty_a") &&
                  fs::is_directory(work / "extract_g0/empty_b"),
              "gen 0 empty dirs");

        check(read_str(work / "extract_g1/a.txt") == a_v1, "gen 1 a.txt updated");
        check(read_str(work / "extract_g1/moved/keep.txt") == keep_body, "gen 1 H3 renamed keep");
        check(!fs::exists(work / "extract_g1/dir/sub.txt"), "gen 1 dir/sub.txt deleted");
        check(fs::is_directory(work / "extract_g1/swap_item"), "gen 1 swap_item is empty dir");
        check(fs::is_directory(work / "extract_g1/empty_b/nested"), "gen 1 empty_b/nested exists");

        check(read_str(work / "extract_g2/MOVED/Keep.txt") == keep_body,
              "gen 2 case-only rename H3 ref");
        check(!fs::exists(work / "extract_g2/empty_b/nested"), "gen 2 empty_b/nested deleted");

        check(read_str(work / "extract_g3/a.txt") == a_v0, "gen 3 a.txt reverted via H3 ref");
        check(read_str(work / "extract_g3/swap_item") == swap_v3, "gen 3 swap_item back to file");

        // Default extract (no at_generation) must match snapshot 3.
        const auto dir_def = work / "extract_default";
        const auto ex_def = extract_archive(arc, dir_def);
        check(ex_def.has_value(), "default extract_archive on history archive");
        check(read_str(dir_def / "a.txt") == a_v0 && read_str(dir_def / "swap_item") == swap_v3 &&
                  read_str(dir_def / "MOVED/Keep.txt") == keep_body,
              "default extract produces latest snapshot (gen 3)");
    }

    // 5. Explicit refusals (ADR-0035 §6.4 & §6.5).
    {
        const auto dummy_in = work / "dummy_in";
        write_bytes(dummy_in / "x.txt", to_bytes("x"));
        PackOptions po;
        check_code(append_tree(arc, dummy_in, work / "app_out.sarc", po),
                   ErrorCode::unsupported_feature, "append_tree refuses history archive");
        check_code(append_in_place(arc, std::span{&dummy_in, 1}, po),
                   ErrorCode::unsupported_feature, "append_in_place refuses history archive");

        const std::string rm_path = "a.txt";
        const auto rm_chk = check_remove(arc, std::span{&rm_path, 1}, work / "rm_out.sarc");
        check(!rm_chk.ok() && rm_chk.issues[0].code == ErrorCode::unsupported_feature,
              "check_remove refuses history archive");
        check_code(remove_from_archive(arc, std::span{&rm_path, 1}, work / "rm_out.sarc"),
                   ErrorCode::unsupported_feature, "remove_from_archive refuses history archive");

        const std::vector<fs::path> splice_in = {arc, arc};
        const auto sp_chk = check_splice(splice_in, work / "sp_out.sarc");
        check(!sp_chk.ok() && sp_chk.issues[0].code == ErrorCode::unsupported_feature,
              "check_splice refuses history archive");
        check_code(splice_archives(splice_in, work / "sp_out.sarc", SpliceOptions{}),
                   ErrorCode::unsupported_feature, "splice_archives refuses history archive");

        check_code(consolidate_archive(arc, work / "cons_out.sarc", po),
                   ErrorCode::invalid_argument,
                   "consolidate_archive with HistoryKeep::none refuses history archive");

        // Non-prefix split refused (middle gen, gap, out-of-order).
        for (const auto &bad_gens : std::vector<std::vector<std::uint32_t>>{{1}, {0, 2}, {1, 0}}) {
            const auto sc = check_split(arc, bad_gens, work / "bad_split.sarc");
            check(!sc.ok() && sc.issues[0].code == ErrorCode::unsupported_feature,
                  "non-prefix split refused");
            check_code(split_archive(arc, bad_gens, work / "bad_split.sarc", SplitOptions{}),
                       ErrorCode::unsupported_feature, "split_archive non-prefix refused");
        }
    }

    // 6. Supported container operations: prefix split, strip, protect, encrypt/decrypt.
    {
        const auto orig_desc = *describe_archive(arc);

        // Prefix split 0,1.
        const std::vector<std::uint32_t> prefix = {0, 1};
        const auto sp_out = work / "split_01.sarc";
        const auto sp = split_archive(arc, prefix, sp_out, SplitOptions{});
        check(sp.has_value(), "prefix split 0,1 succeeds");
        if (sp) {
            const auto sd = describe_archive(sp_out);
            check(sd.has_value() && sd->history && sd->generations.size() == 2,
                  "split 0,1 is 2-gen history archive");
            if (sd) {
                check(sd->generations[0].content_fingerprint ==
                              orig_desc.generations[0].content_fingerprint &&
                          sd->generations[1].content_fingerprint ==
                              orig_desc.generations[1].content_fingerprint,
                      "split 0,1 preserves content fingerprints");
            }
            check(verify_archive(sp_out).has_value(), "split 0,1 verifies");
        }

        // Strip preserves history & all fingerprints.
        const auto st_out = work / "stripped.sarc";
        const auto st = strip_archive(arc, st_out, StripOptions{});
        check(st.has_value(), "strip_archive on history archive succeeds");
        if (st) {
            const auto sd = describe_archive(st_out);
            check(sd.has_value() && sd->history && sd->generations.size() == 4,
                  "stripped history archive keeps 4 gens");
            if (sd) {
                for (std::size_t i = 0; i < 4; ++i) {
                    check(sd->generations[i].content_fingerprint ==
                              orig_desc.generations[i].content_fingerprint,
                          "strip keeps fingerprint gen " + std::to_string(i));
                    check(!sd->generations[i].added_time.has_value() &&
                              sd->generations[i].note.empty(),
                          "strip removes added_time and note");
                }
            }
            check(verify_archive(st_out).has_value(), "stripped history archive verifies");
        }

        // Protect (unencrypted: features = 0x03) preserves history & all fingerprints.
        const auto pr_out = work / "protected.sarc";
        GenerationsOptions pr_opts;
        pr_opts.recovery = Recovery{Recovery::Kind::percent, 5};
        const auto pr = protect_archive(arc, pr_out, pr_opts);
        check(pr.has_value(), "protect_archive on unencrypted history archive succeeds");
        if (pr) {
            const auto raw = read_bytes(pr_out);
            const std::size_t footer_at = raw.size() - solid::footer_v2_bytes;
            solid::Reader r{raw, footer_at + 24};
            check(r.get(8) == 3ULL, "unencrypted history+recovery footer features == 0x03");
            const auto pd = describe_archive(pr_out);
            check(pd.has_value() && pd->history, "protected archive stays history");
            if (pd) {
                for (std::size_t i = 0; i < 4; ++i) {
                    check(pd->generations[i].content_fingerprint ==
                              orig_desc.generations[i].content_fingerprint,
                          "protect keeps fingerprint gen " + std::to_string(i));
                    check(pd->generations[i].recovery_bytes > 0, "protect adds recovery bytes");
                }
            }
            check(verify_archive(pr_out).has_value(), "protected history archive verifies");
        }

        // Encrypt + protect + decrypt (encrypted inner footer must stay 0x02, recovery outer only).
        const auto enc_out = work / "encrypted.sarc";
        const auto enc_pr_out = work / "encrypted_protected.sarc";
        const auto dec_out = work / "decrypted.sarc";
        const auto enc = encrypt_archive(arc, enc_out, "secret-history-pw");
        check(enc.has_value(), "encrypt_archive on history archive succeeds");
        if (enc) {
            ListOptions lo;
            lo.password = "secret-history-pw";
            lo.at_generation = 1;
            const auto el = list_archive(enc_out, lo);
            check(el.has_value() && el->history && el->snapshot_generation == 1 &&
                      el->files.size() == 5,
                  "list_archive --at 1 on encrypted history archive");

            GenerationsOptions epo;
            epo.password = "secret-history-pw";
            epo.recovery = Recovery{Recovery::Kind::percent, 5};
            const auto epr = protect_archive(enc_out, enc_pr_out, epo);
            check(epr.has_value(), "protect_archive on encrypted history archive succeeds");
            if (epr) {
                VerifyOptions vo;
                vo.password = "secret-history-pw";
                check(verify_archive(enc_pr_out, vo).has_value(),
                      "verify encrypted+protected history archive");
                const auto dec = decrypt_archive(enc_pr_out, dec_out, "secret-history-pw");
                check(dec.has_value(), "decrypt_archive on encrypted+protected history archive");
                if (dec) {
                    // Check inner plaintext of encrypted+protected archive via open_with_password:
                    // inner plain footer has ONLY feature_history (0x02), recovery is outer.
                    auto opened = solid::open_with_password(enc_pr_out, "secret-history-pw");
                    check(opened.has_value(), "open encrypted+protected archive");
                    if (opened) {
                        const auto inner_footer = solid::reader_of(opened->file)(
                            opened->file.size - solid::footer_v2_bytes, solid::footer_v2_bytes);
                        check(inner_footer.has_value(), "read inner plaintext footer");
                        if (inner_footer) {
                            solid::Reader r{*inner_footer, 24};
                            check(r.get(8) == 2ULL,
                                  "encrypted+protected inner footer features == 0x02 only");
                        }
                    }
                }
            }
        }
    }
}

void test_bad_history_matrix() {
    const std::string body = "sample content";
    const auto crc = crc32c(to_bytes(body));
    constexpr std::int64_t t0 = 1'700'000'000'000'000'000LL;
    constexpr std::int64_t t1 = 1'700'000'100'000'000'000LL;

    const GenSpec base0{{{"a.txt", body, t0, false}}, {"empty_d"}, {}, {}, {}, t0, ""};

    auto expect_bad = [&](std::vector<GenSpec> gens, ErrorCode expected, const std::string &name) {
        const auto built = build_history_archive(gens, true);
        check_code(read_mem(built.bytes), expected, "bad matrix: " + name);
    };

    // 1. target_gen >= g (self-ref).
    expect_bad({base0, {{}, {}, {}, {}, {{"b.txt", t1, 1, 0, body.size(), crc}}, t1, ""}},
               ErrorCode::malformed_archive, "target_gen == g");
    // 2. target_entry out of range.
    expect_bad({base0, {{}, {}, {}, {}, {{"b.txt", t1, 0, 1, body.size(), crc}}, t1, ""}},
               ErrorCode::malformed_archive, "target_entry out of range");
    // 3. ref size mismatch.
    expect_bad({base0, {{}, {}, {}, {}, {{"b.txt", t1, 0, 0, body.size() + 1, crc}}, t1, ""}},
               ErrorCode::malformed_archive, "ref size mismatch");
    // 4. ref CRC mismatch.
    expect_bad({base0, {{}, {}, {}, {}, {{"b.txt", t1, 0, 0, body.size(), crc ^ 1U}}, t1, ""}},
               ErrorCode::malformed_archive, "ref crc mismatch");
    // 5. No-op H3 ref (same path, same source, same mtime).
    expect_bad({base0, {{}, {}, {}, {}, {{"a.txt", t0, 0, 0, body.size(), crc}}, t1, ""}},
               ErrorCode::malformed_archive, "no-op H3 ref");
    // 6. Gen 0 with deletion or ref.
    {
        GenSpec bad0 = base0;
        bad0.deleted_files = {"ghost.txt"};
        expect_bad({bad0}, ErrorCode::malformed_archive, "gen 0 with deleted_files");
    }
    {
        GenSpec bad0 = base0;
        bad0.refs = {{"r.txt", t0, 0, 0, body.size(), crc}};
        expect_bad({bad0}, ErrorCode::malformed_archive, "gen 0 with refs");
    }
    // 7. Gen > 0 completely empty.
    expect_bad({base0, {{}, {}, {}, {}, {}, t1, ""}}, ErrorCode::malformed_archive,
               "empty gen > 0");
    // 8. Delete non-existent file / dir.
    expect_bad({base0, {{}, {}, {"nope.txt"}, {}, {}, t1, ""}}, ErrorCode::malformed_archive,
               "delete non-existent file");
    expect_bad({base0, {{}, {}, {}, {"nope_d"}, {}, t1, ""}}, ErrorCode::malformed_archive,
               "delete non-existent dir");
    // 9. Delete and write same path in same gen.
    expect_bad({base0, {{{"a.txt", "new", t1, false}}, {}, {"a.txt"}, {}, {}, t1, ""}},
               ErrorCode::malformed_archive, "delete and write same file");
    // 10. Explicitly delete empty dir while adding child under it.
    expect_bad({base0, {{{"empty_d/c.txt", "c", t1, false}}, {}, {}, {"empty_d"}, {}, t1, ""}},
               ErrorCode::malformed_archive, "deleted_dirs with new child");
    // 11. F_g ∩ R_g != ∅.
    expect_bad({base0,
                {{{"b.txt", "x", t1, false}},
                 {},
                 {},
                 {},
                 {{"b.txt", t1, 0, 0, body.size(), crc}},
                 t1,
                 ""}},
               ErrorCode::malformed_archive, "path in both F_g and R_g");
    // 12. D_g has both parent and child in same gen.
    expect_bad({base0, {{}, {"p", "p/c"}, {}, {}, {}, t1, ""}}, ErrorCode::malformed_archive,
               "D_g parent and child in same gen");
    // 13. File used as directory prefix.
    expect_bad({base0, {{{"a.txt/child", "x", t1, false}}, {}, {}, {}, {}, t1, ""}},
               ErrorCode::unsafe_path, "file used as directory");
    // 14. Case collision with live file.
    expect_bad({base0, {{{"A.TXT", "x", t1, false}}, {}, {}, {}, {}, t1, ""}},
               ErrorCode::unsafe_path, "case collision with live file");
    // 15. Case collision with live empty dir ancestor.
    expect_bad({base0, {{{"EMPTY_D/x", "x", t1, false}}, {}, {}, {}, {}, t1, ""}},
               ErrorCode::unsafe_path, "case collision with live empty dir");
}

void test_dos_1024_gens_and_deep_paths() {
    // Part A: 1,024 generations, 10,000 baseline files in Gen 0 + small delta each gen.
    // Tests O(M log N) incremental path check does not stall, and detects a clash at gen 500.
    const auto recipe = *solid::parse_recipe("solid/zstd-3/g1-r0/frame-16MiB", 2);
    auto make_index_1024 = [&](bool inject_clash_at_500) {
        solid::Index m;
        m.format = solid::format_version_2;
        m.history = true;
        m.generations.reserve(1024);
        m.additions.reserve(1024);

        solid::Generation g0;
        g0.recipe = recipe;
        g0.first_file = 0;
        constexpr std::uint32_t base_files = 10'000;
        m.entries.reserve(base_files + 1024);
        for (std::uint32_t i = 0; i < base_files; ++i) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "base/f_%05u.dat", i);
            solid::Entry e;
            e.path = buf;
            e.size = 1;
            e.crc = 0;
            m.entries.push_back(std::move(e));
        }
        g0.end_file = base_files;
        m.generations.push_back(g0);
        m.additions.emplace_back();

        for (std::uint32_t g = 1; g < 1024; ++g) {
            solid::Generation gen;
            gen.recipe = recipe;
            gen.first_file = static_cast<std::uint32_t>(m.entries.size());
            char buf[48];
            if (inject_clash_at_500 && g == 500) {
                std::snprintf(buf, sizeof(buf), "BASE/f_00001.dat");
            } else {
                std::snprintf(buf, sizeof(buf), "delta/g_%04u.dat", g);
            }
            solid::Entry e;
            e.path = buf;
            e.size = 1;
            e.crc = 0;
            m.entries.push_back(std::move(e));
            gen.end_file = static_cast<std::uint32_t>(m.entries.size());
            m.generations.push_back(gen);
            solid::Addition add;
            if (g > 1 && !(inject_clash_at_500 && g == 500)) {
                char prev_buf[48];
                std::snprintf(prev_buf, sizeof(prev_buf), "delta/g_%04u.dat", g - 1);
                add.deleted_files.push_back(prev_buf);
            }
            m.additions.push_back(std::move(add));
        }
        return m;
    };

    {
        auto m = make_index_1024(false);
        const auto t_start = std::chrono::steady_clock::now();
        const auto ok = solid::check_history_index(m);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t_start)
                            .count();
        check(ok.has_value(), "1024-gen x 10k-file incremental check succeeds");
        check(ms < 10'000,
              "1024-gen incremental check finishes quickly (took " + std::to_string(ms) + " ms)");
    }
    {
        auto m = make_index_1024(true);
        check_code(solid::check_history_index(m), ErrorCode::unsafe_path,
                   "case clash injected at gen 500 of 1024-gen archive is caught");
    }

    // Part B: Long & deep paths (~3.5 KiB each, 60 components deep, disjoint ancestors).
    // 2,000 paths = ~7 MiB raw paths; naive implicit-directory expansion would expand to ~210 MiB.
    {
        solid::Index m;
        m.format = solid::format_version_2;
        m.history = true;
        solid::Generation g0;
        g0.recipe = recipe;
        g0.first_file = 0;
        constexpr std::uint32_t count = 2000;
        m.entries.reserve(count);
        std::uint64_t total_path_bytes = 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            char root[16];
            std::snprintf(root, sizeof(root), "r%04u", i);
            std::string p = root;
            for (int depth = 1; depth < 60; ++depth) {
                p += "/d";
                p += std::to_string(depth);
                p.append(52, 'x');
            }
            p += "/leaf.bin";
            total_path_bytes += p.size();
            solid::Entry e;
            e.path = std::move(p);
            e.size = 1;
            m.entries.push_back(std::move(e));
        }
        g0.end_file = count;
        m.generations.push_back(g0);
        m.additions.emplace_back();

        auto get_rss = []() -> std::uint64_t {
#ifdef _WIN32
            PROCESS_MEMORY_COUNTERS pmc{};
            if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
                return pmc.WorkingSetSize;
            }
#endif
            return 0;
        };
        const auto rss_before = get_rss();
        const auto ok = solid::check_history_index(m);
        const auto rss_after = get_rss();
        check(ok.has_value(), "long & deep 60-level path history check succeeds");
        if (rss_before > 0 && rss_after > rss_before) {
            const auto growth = rss_after - rss_before;
            // Naive expansion of 60 levels would grow by > 200 MiB; bounded set grows by ~10-20
            // MiB.
            check(growth < total_path_bytes * 8, "deep-path memory stays bounded (growth " +
                                                     std::to_string(growth) + " vs raw paths " +
                                                     std::to_string(total_path_bytes) + ")");
        }
    }
}
} // namespace

int main(int argc, char *argv[]) {
    try {
        const fs::path work =
            argc > 1 ? fs::path{argv[1]} : fs::temp_directory_path() / "seedarc-history-read-test";
        std::error_code ec;
        fs::remove_all(work, ec);
        fs::create_directories(work);

        test_feature_bits_and_footer(work);
        test_multigen_read_extract_and_ops(work);
        test_bad_history_matrix();
        test_dos_1024_gens_and_deep_paths();

        fs::remove_all(work, ec);
        if (failures == 0) {
            std::cout << "solid_history_read_tests: all passed\n";
            return 0;
        }
        std::cerr << "solid_history_read_tests: " << failures << " failure(s)\n";
        return 1;
    } catch (const std::exception &e) {
        std::cerr << "solid_history_read_tests: exception: " << e.what() << '\n';
        return 1;
    }
}
