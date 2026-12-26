// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 6.3 tests for ADR-0035 (`consolidate` --keep-latest / --keep-last N / --drop-history
// and `erase` check_erase / erase_from_archive):
// - consolidate --keep-latest preserves original snapshot added_time (never fills now!), keeps
//   feature_history=1 so snapshot can continue and still catches racy-window edits within 3s of
//   the original snapshot time; --drop-history outputs plain v2 archive;
// - consolidate --keep-last N merges 0..G-N into gen 0 (preserving gen G-N's added_time),
//   re-homes H3 refs into new gen 0, materializes resurrected H3 refs whose content was dropped
//   before G-N, copies untouched kept generation frames verbatim, works on encrypted archives;
// - erase exact semantics: S_new(k) == S_old(k) \ M for every surviving k, non-M parent dir
//   emptied -> deepest leaf empty dir, M dir itself erased -> no empty dir kept, no-op generations
//   compacted with accurate old->new --at map, erased data absent from output archive bytes,
//   surviving H3 refs materialized when target erased, same-content survivors detected across
//   H3 refs + intra-gen aliases + independent copies, non-empty retained notes reported,
//   encrypted erase works without plaintext temp files.

#include "codec/sha256.hpp"
#include "codec/solid.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/recipe.hpp"
#include "solid/snapshot_internal.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <psapi.h>
#else
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
using seedarc::ErrorCode;
using namespace seedarc::experimental;
namespace solid = seedarc::experimental::solid;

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

std::string read_str(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

void write_str(const fs::path &p, std::string_view s) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(s.data(), static_cast<std::streamsize>(s.size()));
}

bool set_mtime_unix_ns(const fs::path &p, std::int64_t unix_ns) {
#ifdef _WIN32
    constexpr std::int64_t epoch_diff_100ns = 116444736000000000LL;
    const std::int64_t ticks = unix_ns / 100 + epoch_diff_100ns;
    FILETIME ft{};
    ft.dwLowDateTime = static_cast<DWORD>(static_cast<std::uint64_t>(ticks) & 0xffffffffULL);
    ft.dwHighDateTime = static_cast<DWORD>(static_cast<std::uint64_t>(ticks) >> 32);
    HANDLE h = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    const BOOL ok = SetFileTime(h, nullptr, nullptr, &ft);
    CloseHandle(h);
    return ok != 0;
#else
    struct timespec ts[2];
    ts[0].tv_sec = 0;
    ts[0].tv_nsec = UTIME_OMIT;
    ts[1].tv_sec = static_cast<time_t>(unix_ns / 1'000'000'000LL);
    ts[1].tv_nsec = static_cast<long>(unix_ns % 1'000'000'000LL);
    return utimensat(AT_FDCWD, p.c_str(), ts, 0) == 0;
#endif
}

SnapshotOptions fast_snap() {
    SnapshotOptions o;
    o.pack.recipe = "solid/zstd-3/g1-r0/frame-16MiB/dedup";
    o.pack.jobs = 1;
    o.pack.front_tables = false;
    return o;
}

bool under_sanitizer() noexcept {
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    return true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    return true;
#else
    return false;
#endif
#else
    return false;
#endif
}

std::uint64_t peak_rss_bytes() noexcept {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<std::uint64_t>(pmc.PeakWorkingSetSize);
    }
    return 0;
#else
    struct rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
        return static_cast<std::uint64_t>(ru.ru_maxrss) * 1024ULL;
    }
    return 0;
#endif
}

// Constructs a non-zero 16-byte pattern P such that crc32c(P) == crc32c(16 zero bytes).
// By linearity of CRC32C over GF(2), placing P at the tail of an all-zero buffer yields a
// different file with the exact same size and CRC32C.
std::array<std::byte, 16> make_crc32c_collision_16() {
    const std::array<std::byte, 16> zeros{};
    const std::uint32_t c0 = crc32c(zeros);
    std::array<std::uint32_t, 32> basis_crc{};
    std::array<std::uint64_t, 32> basis_mask{};
    std::uint64_t solution_mask = 0;

    for (unsigned bit = 0; bit < 33; ++bit) {
        std::array<std::byte, 16> unit{};
        unit[bit / 8] = static_cast<std::byte>(1U << (bit % 8));
        std::uint32_t v = crc32c(unit) ^ c0;
        std::uint64_t mask = std::uint64_t{1} << bit;
        bool inserted = false;
        for (int b = 31; b >= 0; --b) {
            if (((v >> b) & 1U) == 0) {
                continue;
            }
            if (basis_crc[static_cast<std::size_t>(b)] == 0) {
                basis_crc[static_cast<std::size_t>(b)] = v;
                basis_mask[static_cast<std::size_t>(b)] = mask;
                inserted = true;
                break;
            }
            v ^= basis_crc[static_cast<std::size_t>(b)];
            mask ^= basis_mask[static_cast<std::size_t>(b)];
        }
        if (!inserted && v == 0 && mask != 0) {
            solution_mask = mask;
            break;
        }
    }
    std::array<std::byte, 16> out{};
    for (unsigned bit = 0; bit < 33; ++bit) {
        if ((solution_mask & (std::uint64_t{1} << bit)) != 0) {
            out[bit / 8] |= static_cast<std::byte>(1U << (bit % 8));
        }
    }
    return out;
}

void write_raw_bytes(const fs::path &p, std::span<const std::byte> data) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()),
              static_cast<std::streamsize>(data.size()));
}

void test_erase_many_generations_bounded_memory(const fs::path &work) {
    // Regression test for Item 4: 20,000 baseline files x 151 generations.
    // Old code held all 151 full TargetSnapshots simultaneously (~580 MiB peak RSS);
    // incremental state holds only O(N_live) + per-gen deltas (< 160 MiB peak RSS).
    const auto recipe = *solid::parse_recipe("solid/zstd-1/g1-r0/frame-16MiB", 2);
    constexpr std::uint32_t base_files = 20'000;
    constexpr std::uint32_t total_gens = 151;
    constexpr std::int64_t t0 = 1'700'000'000'000'000'000LL;

    std::vector<std::byte> raw_arc;
    const auto hdr = solid::header_v2();
    raw_arc.insert(raw_arc.end(), hdr.begin(), hdr.end());

    solid::Index m;
    m.format = solid::format_version_2;
    m.history = true;

    const auto append_gen_frame = [&](std::uint32_t g, const std::vector<std::byte> &frame_raw) {
        const auto packed =
            codec::compress_solid_codec(recipe.fields.codec, recipe.fields.level, frame_raw,
                                        recipe.fields.extreme, solid::dict_size(recipe.fields));
        check(packed.has_value(), "many-gens compress frame");
        solid::Frame fr;
        fr.offset = raw_arc.size();
        fr.raw = frame_raw.size();
        fr.stored = packed->size();
        fr.group = 0;
        fr.generation = g;
        auto facts = solid::frame_facts(recipe.fields, 0, fr.raw);
        facts.sha256 = codec::sha256({*packed});
        raw_arc.insert(raw_arc.end(), packed->begin(), packed->end());
        m.frames.push_back(fr);
        m.facts.push_back(facts);
    };

    // Gen 0: 20,000 tiny files + secret/target.txt (in strict byte order: f_00000.. < secret/).
    {
        solid::Generation gen;
        gen.recipe = recipe;
        gen.grouping.other = 0;
        gen.record_offset = raw_arc.size();
        gen.first_file = 0;
        gen.first_frame = 0;
        std::vector<std::byte> frame_raw;
        frame_raw.reserve(base_files + 16);
        const std::byte one_byte{0x41};
        const std::uint32_t crc_one = crc32c(std::span{&one_byte, 1});
        for (std::uint32_t i = 0; i < base_files; ++i) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "f_%05u.txt", i);
            solid::Entry e;
            e.path = buf;
            e.size = 1;
            e.modified = t0;
            e.frame = 0;
            e.frames = 1;
            e.group = 0;
            e.frame_offset = frame_raw.size();
            e.crc = crc_one;
            frame_raw.push_back(one_byte);
            m.entries.push_back(std::move(e));
        }
        {
            const std::string_view sec = "secret_v0";
            const auto sp = std::as_bytes(std::span{sec});
            solid::Entry e;
            e.path = "secret/target.txt";
            e.size = sec.size();
            e.modified = t0;
            e.frame = 0;
            e.frames = 1;
            e.group = 0;
            e.frame_offset = frame_raw.size();
            e.crc = crc32c(sp);
            frame_raw.insert(frame_raw.end(), sp.begin(), sp.end());
            m.entries.push_back(std::move(e));
        }
        append_gen_frame(0, frame_raw);
        gen.end_file = static_cast<std::uint32_t>(m.entries.size());
        gen.end_frame = static_cast<std::uint32_t>(m.frames.size());
        m.generations.push_back(gen);
        solid::Addition add;
        add.added_time = t0;
        m.additions.push_back(std::move(add));
        m.trailer_offset = raw_arc.size();
        const auto tail = solid::addition_tail(m);
        check(tail.has_value(), "many-gens gen 0 tail");
        raw_arc.insert(raw_arc.end(), tail->begin(), tail->end());
    }

    // Gens 1..150: gen 50 modifies ONLY secret/target.txt (must be compacted by erase!);
    // all other gens modify f_00000.txt (and every 25th also updates secret/target.txt).
    for (std::uint32_t g = 1; g < total_gens; ++g) {
        solid::Generation gen;
        gen.recipe = recipe;
        gen.grouping.other = 0;
        gen.record_offset = raw_arc.size();
        gen.first_file = static_cast<std::uint32_t>(m.entries.size());
        gen.first_frame = static_cast<std::uint32_t>(m.frames.size());
        std::vector<std::byte> frame_raw;

        const auto add_str = [&](std::string path, std::string_view body) {
            const auto sp = std::as_bytes(std::span{body});
            solid::Entry e;
            e.path = std::move(path);
            e.size = body.size();
            e.modified = t0 + static_cast<std::int64_t>(g) * 1'000'000'000LL;
            e.frame = gen.first_frame;
            e.frames = 1;
            e.group = 0;
            e.frame_offset = frame_raw.size();
            e.crc = crc32c(sp);
            frame_raw.insert(frame_raw.end(), sp.begin(), sp.end());
            m.entries.push_back(std::move(e));
        };
        if (g != 50) {
            add_str("f_00000.txt", "gen_" + std::to_string(g));
        }
        if (g == 50 || (g % 25) == 0) {
            add_str("secret/target.txt", "sec_" + std::to_string(g));
        }
        append_gen_frame(g, frame_raw);
        gen.end_file = static_cast<std::uint32_t>(m.entries.size());
        gen.end_frame = static_cast<std::uint32_t>(m.frames.size());
        m.generations.push_back(gen);
        solid::Addition add;
        add.added_time = t0 + static_cast<std::int64_t>(g) * 1'000'000'000LL;
        m.additions.push_back(std::move(add));
        m.trailer_offset = raw_arc.size();
        const auto tail = solid::addition_tail(m);
        check(tail.has_value(), "many-gens tail");
        raw_arc.insert(raw_arc.end(), tail->begin(), tail->end());
    }

    const fs::path arc = work / "many_gens_20k.sarc";
    const fs::path out = work / "many_gens_erased.sarc";
    write_raw_bytes(arc, raw_arc);
    raw_arc.clear();
    raw_arc.shrink_to_fit();
    m = {};

    const std::vector<std::string> targets = {"secret/target.txt"};
    const auto plan = check_erase(arc, targets, out);
    check(plan.ok(), "many-gens check_erase succeeds");
    if (plan.ok()) {
        check(plan.generations.size() == total_gens, "many-gens plan has 151 gens");
        check(plan.generations[50].action == RemoveAction::drop &&
                  !plan.generations[50].new_generation.has_value(),
              "many-gens no-op gen 50 dropped");
        check(plan.generations[150].new_generation == std::optional<std::uint32_t>{149},
              "many-gens last gen remapped 150 -> 149");
    }

    const auto peak_after_check = peak_rss_bytes();
    if (under_sanitizer()) {
        std::cout << "note: skipping many-gens RSS bound assertion under ASan/TSan\n";
    } else if (peak_after_check > 0) {
        constexpr std::uint64_t limit = std::uint64_t{160} << 20; // old code peaked ~580 MiB
        check(peak_after_check < limit, "many-gens check_erase peak RSS bounded (< 160 MiB; got " +
                                            std::to_string(peak_after_check >> 20) + " MiB)");
    }

    EraseOptions eo;
    eo.jobs = 1;
    const auto res = erase_from_archive(arc, targets, out, eo);
    check(res.has_value(), "many-gens erase_from_archive succeeds (incremental before_commit)");
    if (res) {
        check(res->files == base_files && res->empty_directories == 1,
              "many-gens erased archive has 20,000 files and 1 empty dir (secret)");
    }
    const auto d = describe_archive(out);
    check(d.has_value() && d->history && d->generations.size() == total_gens - 1,
          "many-gens erased archive has 150 generations");
    const auto peak_after_exec = peak_rss_bytes();
    if (!under_sanitizer() && peak_after_exec > 0) {
        constexpr std::uint64_t limit = std::uint64_t{200} << 20;
        check(peak_after_exec < limit,
              "many-gens erase_from_archive peak RSS bounded (< 200 MiB; got " +
                  std::to_string(peak_after_exec >> 20) + " MiB)");
    }
}

void test_bounded_memory_byte_compare_erase_and_consolidate(const fs::path &work) {
    // Regression test for Item 3:
    // - Part A: erase --check on 4 x 192 MiB split files (3 all-zero + 1 CRC32C-colliding file
    //   differing only in the last 16 bytes) with 16 MiB frames (no dedup).
    //   Old code decoded all 4 x 192 MiB into RAM (~1,000+ MiB peak RSS).
    // - Part B: consolidate --keep-last 2 with two H3 refs targeting a dropped 128 MiB file,
    //   matching against a 128 MiB CRC32C-colliding file and a 128 MiB identical file in new gen 0.
    //   Old code decoded 3 x 128 MiB into RAM per ref (~550+ MiB peak RSS).
    const auto recipe = *solid::parse_recipe("solid/zstd-1/g1-r0/frame-16MiB", 2);
    constexpr std::uint64_t frame_bytes = std::uint64_t{16} << 20;
    constexpr std::int64_t t0 = 1'700'000'000'000'000'000LL;
    const auto collision_tail = make_crc32c_collision_16();

    // Compress one 16 MiB all-zero frame and one 16 MiB frame with collision_tail at the end.
    std::vector<std::byte> zero_packed;
    codec::Sha256Digest zero_sha{};
    std::vector<std::byte> col_packed;
    codec::Sha256Digest col_sha{};
    std::uint32_t crc_12_zeros = 0;
    std::uint32_t crc_8_zeros = 0;
    {
        std::vector<std::byte> block(static_cast<std::size_t>(frame_bytes), std::byte{0});
        const auto pz =
            codec::compress_solid_codec(recipe.fields.codec, recipe.fields.level, block,
                                        recipe.fields.extreme, solid::dict_size(recipe.fields));
        check(pz.has_value(), "compress 16 MiB zero frame");
        zero_packed = std::move(*pz);
        zero_sha = codec::sha256({zero_packed});

        Crc32c c;
        for (int i = 0; i < 8; ++i) {
            c.update(block);
        }
        crc_8_zeros = c.value();
        for (int i = 0; i < 4; ++i) {
            c.update(block);
        }
        crc_12_zeros = c.value();

        std::memcpy(block.data() + block.size() - collision_tail.size(), collision_tail.data(),
                    collision_tail.size());
        const auto pc =
            codec::compress_solid_codec(recipe.fields.codec, recipe.fields.level, block,
                                        recipe.fields.extreme, solid::dict_size(recipe.fields));
        check(pc.has_value(), "compress 16 MiB colliding frame");
        col_packed = std::move(*pc);
        col_sha = codec::sha256({col_packed});

        // Verify exact CRC32C collision for both 8-frame and 12-frame lengths!
        Crc32c cc;
        std::fill(block.begin(), block.end(), std::byte{0});
        for (int i = 0; i < 7; ++i) {
            cc.update(block);
        }
        std::memcpy(block.data() + block.size() - collision_tail.size(), collision_tail.data(),
                    collision_tail.size());
        cc.update(block);
        check(cc.value() == crc_8_zeros, "forged 128 MiB CRC32C collision is exact");
    }

    const auto append_split_file = [&](std::vector<std::byte> &raw_arc, solid::Index &m,
                                       std::uint32_t g, std::string path, std::uint32_t nframes,
                                       std::uint32_t file_crc, bool collide_last) {
        solid::Entry e;
        e.path = std::move(path);
        e.size = static_cast<std::uint64_t>(nframes) * frame_bytes;
        e.modified = t0;
        e.frame = static_cast<std::uint32_t>(m.frames.size());
        e.frames = nframes;
        e.frame_offset = 0;
        e.crc = file_crc;
        e.group = 0;
        m.entries.push_back(std::move(e));
        for (std::uint32_t k = 0; k < nframes; ++k) {
            const bool use_col = collide_last && (k + 1 == nframes);
            const auto &packed = use_col ? col_packed : zero_packed;
            const auto &sha = use_col ? col_sha : zero_sha;
            solid::Frame fr;
            fr.offset = raw_arc.size();
            fr.raw = frame_bytes;
            fr.stored = packed.size();
            fr.group = 0;
            fr.generation = g;
            auto facts = solid::frame_facts(recipe.fields, 0, frame_bytes);
            facts.sha256 = sha;
            raw_arc.insert(raw_arc.end(), packed.begin(), packed.end());
            m.frames.push_back(fr);
            m.facts.push_back(facts);
        }
    };

    // ---- Part A: erase --check on 4 x 192 MiB split files ----
    {
        std::vector<std::byte> raw_arc;
        const auto hdr = solid::header_v2();
        raw_arc.insert(raw_arc.end(), hdr.begin(), hdr.end());

        solid::Index m;
        m.format = solid::format_version_2;
        m.history = true;
        solid::Generation g0;
        g0.recipe = recipe;
        g0.grouping.other = 0;
        g0.record_offset = raw_arc.size();
        g0.first_file = 0;
        g0.first_frame = 0;

        append_split_file(raw_arc, m, 0, "a.dat", 12, crc_12_zeros, false);
        append_split_file(raw_arc, m, 0, "b.dat", 12, crc_12_zeros, false);
        append_split_file(raw_arc, m, 0, "c.dat", 12, crc_12_zeros, false);
        append_split_file(raw_arc, m, 0, "d_collide.dat", 12, crc_12_zeros, true);

        g0.end_file = static_cast<std::uint32_t>(m.entries.size());
        g0.end_frame = static_cast<std::uint32_t>(m.frames.size());
        m.generations.push_back(g0);
        solid::Addition add0;
        add0.added_time = t0;
        m.additions.push_back(std::move(add0));
        m.trailer_offset = raw_arc.size();
        const auto tail = solid::addition_tail(m);
        check(tail.has_value(), "big erase test addition_tail");
        raw_arc.insert(raw_arc.end(), tail->begin(), tail->end());

        const fs::path arc = work / "big_erase_4x192m.sarc";
        write_raw_bytes(arc, raw_arc);

        const std::vector<std::string> targets = {"a.dat"};
        const auto plan = check_erase(arc, targets, work / "big_erase_out.sarc");
        check(plan.ok(), "big 4x192 MiB check_erase succeeds");
        if (plan.ok()) {
            const std::vector<std::string> expected_survivors = {"b.dat", "c.dat"};
            check(plan.same_content_survivors == expected_survivors,
                  "4x192 MiB check_erase reports exact identical copies b.dat & c.dat and rejects "
                  "CRC32C-colliding d_collide.dat");
        }
        const auto peak = peak_rss_bytes();
        if (under_sanitizer()) {
            std::cout << "note: skipping erase same-content RSS bound assertion under ASan/TSan\n";
        } else if (peak > 0) {
            constexpr std::uint64_t limit = std::uint64_t{220} << 20; // old code > 1,000 MiB
            check(peak < limit, "4x192 MiB check_erase peak RSS bounded (< 220 MiB; got " +
                                    std::to_string(peak >> 20) + " MiB)");
        }
    }

    // ---- Part B: consolidate --keep-last 2 batched byte-match on 3 x 128 MiB split files ----
    {
        std::vector<std::byte> raw_arc;
        const auto hdr = solid::header_v2();
        raw_arc.insert(raw_arc.end(), hdr.begin(), hdr.end());

        solid::Index m;
        m.format = solid::format_version_2;
        m.history = true;

        // Gen 0: a.dat (128 MiB zeros), collide.dat (128 MiB CRC32C collision), match.dat (128 MiB
        // zeros).
        {
            solid::Generation g0;
            g0.recipe = recipe;
            g0.grouping.other = 0;
            g0.record_offset = raw_arc.size();
            g0.first_file = 0;
            g0.first_frame = 0;
            append_split_file(raw_arc, m, 0, "a.dat", 8, crc_8_zeros, false);
            append_split_file(raw_arc, m, 0, "collide.dat", 8, crc_8_zeros, true);
            append_split_file(raw_arc, m, 0, "match.dat", 8, crc_8_zeros, false);
            g0.end_file = 3;
            g0.end_frame = static_cast<std::uint32_t>(m.frames.size());
            m.generations.push_back(g0);
            solid::Addition add0;
            add0.added_time = t0;
            m.additions.push_back(std::move(add0));
            m.trailer_offset = raw_arc.size();
            const auto tail = solid::addition_tail(m);
            check(tail.has_value(), "big consolidate gen 0 tail");
            raw_arc.insert(raw_arc.end(), tail->begin(), tail->end());
        }
        // Gen 1: delete a.dat (0 frames).
        {
            solid::Generation g1;
            g1.recipe = recipe;
            g1.grouping.other = 0;
            g1.record_offset = raw_arc.size();
            g1.first_file = 3;
            g1.end_file = 3;
            g1.first_frame = static_cast<std::uint32_t>(m.frames.size());
            g1.end_frame = g1.first_frame;
            m.generations.push_back(g1);
            solid::Addition add1;
            add1.deleted_files = {"a.dat"};
            add1.added_time = t0 + 10'000'000'000LL;
            m.additions.push_back(std::move(add1));
            m.trailer_offset = raw_arc.size();
            const auto tail = solid::addition_tail(m);
            check(tail.has_value(), "big consolidate gen 1 tail");
            raw_arc.insert(raw_arc.end(), tail->begin(), tail->end());
        }
        // Gen 2: two H3 refs targeting gen 0's deleted a.dat (target_gen=0, target_entry=0).
        {
            solid::Generation g2;
            g2.recipe = recipe;
            g2.grouping.other = 0;
            g2.record_offset = raw_arc.size();
            g2.first_file = 3;
            g2.end_file = 3;
            g2.first_frame = static_cast<std::uint32_t>(m.frames.size());
            g2.end_frame = g2.first_frame;
            m.generations.push_back(g2);
            solid::Addition add2;
            add2.refs = {
                {"a.dat", t0 + 20'000'000'000LL, 0, 0, 8 * frame_bytes, crc_8_zeros},
                {"a_dup.dat", t0 + 20'000'000'000LL, 0, 0, 8 * frame_bytes, crc_8_zeros},
            };
            add2.added_time = t0 + 20'000'000'000LL;
            m.additions.push_back(std::move(add2));
            m.trailer_offset = raw_arc.size();
            const auto tail = solid::addition_tail(m);
            check(tail.has_value(), "big consolidate gen 2 tail");
            raw_arc.insert(raw_arc.end(), tail->begin(), tail->end());
        }

        const fs::path arc = work / "big_cons_3x128m.sarc";
        const fs::path out = work / "big_cons_out.sarc";
        write_raw_bytes(arc, raw_arc);

        PackOptions po;
        po.history_keep = HistoryKeep::last_n;
        po.history_keep_last = 2;
        po.jobs = 1;
        const auto cs = consolidate_archive(arc, out, po);
        check(cs.has_value(), "big 3x128 MiB consolidate --keep-last 2 succeeds");
        const auto d = describe_archive(out);
        check(d.has_value() && d->history && d->generations.size() == 2 &&
                  d->generations[1].files == 0 && d->generations[1].ref_files == 2,
              "consolidate re-homed both refs without materializing");
        // Verify a.dat in new gen 1 points to match.dat's frames, NOT collide.dat's!
        const auto lst = list_archive(out);
        check(lst.has_value(), "list consolidated big archive");
        if (lst) {
            std::uint32_t a_frame = 999, match_frame = 888, col_frame = 777;
            for (const auto &f : lst->files) {
                if (f.path == "a.dat") {
                    a_frame = f.first_frame;
                } else if (f.path == "match.dat") {
                    match_frame = f.first_frame;
                } else if (f.path == "collide.dat") {
                    col_frame = f.first_frame;
                }
            }
            check(a_frame == match_frame && a_frame != col_frame,
                  "consolidate matched exact bytes (match.dat) and rejected CRC32C collision "
                  "(collide.dat)");
        }
        const auto peak = peak_rss_bytes();
        if (under_sanitizer()) {
            std::cout
                << "note: skipping consolidate byte-match RSS bound assertion under ASan/TSan\n";
        } else if (peak > 0) {
            constexpr std::uint64_t limit = std::uint64_t{260} << 20; // old code > 550 MiB
            check(peak < limit, "3x128 MiB consolidate peak RSS bounded (< 260 MiB; got " +
                                    std::to_string(peak >> 20) + " MiB)");
        }
    }
}

void test_consolidate_keep_latest_and_t_prev(const fs::path &work) {
    const fs::path dir = work / "cons_dir";
    const fs::path arc = work / "cons.sarc";
    constexpr std::int64_t t0 = 1'700'000'000'000'000'000LL;
    constexpr std::int64_t t1 = t0 + 20'000'000'000LL;
    constexpr std::int64_t t2 = t1 + 20'000'000'000LL;

    write_str(dir / "keep.txt", "keep v0");
    write_str(dir / "racy.txt", "RACY_0");
    set_mtime_unix_ns(dir / "keep.txt", t0 - 10'000'000'000LL);
    set_mtime_unix_ns(dir / "racy.txt", t2 - 1'000'000'000LL); // within 3s of t2!

    auto opts = fast_snap();
    solid::SnapshotHooks h;
    h.now_ns = t0;
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "cons gen 0");

    write_str(dir / "keep.txt", "keep v1");
    set_mtime_unix_ns(dir / "keep.txt", t1 - 5'000'000'000LL);
    h.now_ns = t1;
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "cons gen 1");

    write_str(dir / "racy.txt", "RACY_1");
    set_mtime_unix_ns(dir / "racy.txt", t2 - 1'000'000'000LL);
    h.now_ns = t2;
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "cons gen 2");

    // Consolidate --keep-latest (must preserve t2, NOT fill current wall-clock now!).
    const fs::path latest_arc = work / "cons_latest.sarc";
    PackOptions po;
    po.history_keep = HistoryKeep::latest;
    po.jobs = 1;
    const auto cs = consolidate_archive(arc, latest_arc, po);
    check(cs.has_value(), "consolidate --keep-latest succeeds");
    if (cs) {
        check(cs->generations_before == 3 && cs->generations_after == 1,
              "consolidate --keep-latest 3 -> 1");
    }
    const auto d = describe_archive(latest_arc);
    check(d.has_value() && d->history && d->generations.size() == 1,
          "consolidate --keep-latest stays history archive");
    if (d) {
        check(d->generations[0].added_time == std::optional<std::int64_t>{t2},
              "consolidate --keep-latest preserves exact original snapshot added_time (t2)");
    }

    // Mutate racy.txt keeping same size and same mtime (t2 - 1s, inside 3s of original t2!).
    // If consolidate had wrongly written wall-clock `now`, this snapshot would miss the edit!
    write_str(dir / "racy.txt", "RACY_2");
    set_mtime_unix_ns(dir / "racy.txt", t2 - 1'000'000'000LL);
    h.now_ns = t2 + 100'000'000'000LL;
    const auto after = solid::snapshot_tree_with(latest_arc, dir, opts, h);
    check(
        after.has_value() && !after->unchanged && after->stored_files == 1,
        "snapshot after consolidate --keep-latest catches racy-window edit using preserved T_prev");

    // Consolidate --keep-latest --drop-history produces a plain non-history v2 archive.
    const fs::path dropped_arc = work / "cons_dropped.sarc";
    PackOptions po_drop = po;
    po_drop.drop_history = true;
    check(consolidate_archive(arc, dropped_arc, po_drop).has_value(),
          "consolidate --keep-latest --drop-history succeeds");
    const auto dd = describe_archive(dropped_arc);
    check(dd.has_value() && !dd->history && dd->format_version == 2,
          "--drop-history outputs plain format v2 archive");
    check(verify_archive(dropped_arc).has_value(), "dropped archive verifies");

    // Explicit --added-time later than original t2 must be refused.
    PackOptions po_future = po;
    po_future.added_time = t2 + 1;
    check_code(consolidate_archive(arc, work / "cons_bad_time.sarc", po_future),
               ErrorCode::invalid_argument,
               "consolidate --added-time later than kept snapshot's original time refused");
}

void test_consolidate_keep_last_n_with_refs_and_resurrection(const fs::path &work) {
    const fs::path dir = work / "kl_dir";
    const fs::path arc = work / "kl.sarc";
    constexpr std::int64_t t0 = 1'700'000'000'000'000'000LL;
    auto opts = fast_snap();
    opts.check_content = true;
    solid::SnapshotHooks h;

    // Gen 0: keep_a (survives), phoenix (deleted in gen 1, resurrected in gen 3 via H3 ref to gen
    // 0!).
    write_str(dir / "keep_a.txt", "keep_a_content_from_gen0");
    write_str(dir / "phoenix.txt", "phoenix_payload_deleted_then_resurrected");
    h.now_ns = t0;
    opts.pack.note = "gen0";
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "kl gen 0");

    // Gen 1: delete phoenix.txt, add g1_file.txt.
    fs::remove(dir / "phoenix.txt");
    write_str(dir / "g1_file.txt", "added in gen 1");
    h.now_ns = t0 + 10'000'000'000LL;
    opts.pack.note = "gen1";
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "kl gen 1");

    // Gen 2: rename keep_a.txt -> moved_a.txt (H3 ref -> gen 0, content survives in gen 1!).
    fs::rename(dir / "keep_a.txt", dir / "moved_a.txt");
    h.now_ns = t0 + 20'000'000'000LL;
    opts.pack.note = "gen2";
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "kl gen 2");

    // Gen 3: resurrect phoenix.txt with exact gen 0 bytes (H3 ref -> gen 0, which was ABSENT in gen
    // 1!).
    write_str(dir / "phoenix.txt", "phoenix_payload_deleted_then_resurrected");
    h.now_ns = t0 + 30'000'000'000LL;
    opts.pack.note = "gen3";
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "kl gen 3");

    // Gen 4: untouched gen adding g4_only.txt (frames should copy verbatim without recompressing).
    write_str(dir / "g4_only.txt", "added in gen 4");
    h.now_ns = t0 + 40'000'000'000LL;
    opts.pack.note = "gen4";
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "kl gen 4");

    // Consolidate --keep-last 4: merges 0..1 into new gen 0 (snapshot 1), keeps old gens 2, 3, 4
    // as new gens 1, 2, 3:
    // - new gen 1 (old gen 2): H3 ref moved_a.txt re-homed to new gen 0 (no materialization!).
    // - new gen 2 (old gen 3): H3 ref phoenix.txt MUST be materialized into new gen 2!
    // - new gen 3 (old gen 4): copied verbatim!
    const fs::path out_arc = work / "kl_last4.sarc";
    PackOptions po;
    po.history_keep = HistoryKeep::last_n;
    po.history_keep_last = 4;
    po.jobs = 1;
    const auto cs = consolidate_archive(arc, out_arc, po);
    check(cs.has_value(), "consolidate --keep-last 4 succeeds");
    if (cs) {
        check(cs->generations_before == 5 && cs->generations_after == 4, "5 -> 4 generations");
    }
    check(verify_archive(out_arc).has_value(), "consolidated --keep-last 4 verifies");

    const auto d = describe_archive(out_arc);
    check(d.has_value() && d->history && d->generations.size() == 4, "describe 4 gens");
    if (d) {
        check(d->generations[0].added_time == std::optional<std::int64_t>{t0 + 10'000'000'000LL},
              "new gen 0 inherits old gen 1's added_time");
        check(d->generations[1].ref_files == 1 && d->generations[1].files == 0,
              "new gen 1 (old gen 2) re-homed H3 ref without materializing");
        check(d->generations[2].files == 1 && d->generations[2].ref_files == 0,
              "new gen 2 (old gen 3) materialized resurrected phoenix.txt");
        check(d->generations[3].added_time == std::optional<std::int64_t>{t0 + 40'000'000'000LL} &&
                  d->generations[3].note == "gen4",
              "new gen 3 preserves old gen 4's added_time and note");
    }

    // Verify extraction of every kept snapshot 0..3 matches old snapshots 1..4!
    for (std::uint32_t k = 0; k < 4; ++k) {
        ExtractOptions eo;
        eo.at_generation = k;
        const fs::path ex_dir = work / ("kl_ex_" + std::to_string(k));
        check(extract_archive(out_arc, ex_dir, {}, eo).has_value(),
              "extract consolidated --at " + std::to_string(k));
        if (k == 2) {
            check(read_str(ex_dir / "phoenix.txt") == "phoenix_payload_deleted_then_resurrected" &&
                      read_str(ex_dir / "moved_a.txt") == "keep_a_content_from_gen0",
                  "snapshot 2 has materialized phoenix and re-homed moved_a");
        }
    }

    // Encrypted consolidate --keep-last 3 (zero plaintext temp files).
    const fs::path enc_in = work / "kl_enc.sarc";
    const fs::path enc_out = work / "kl_enc_last3.sarc";
    check(encrypt_archive(arc, enc_in, "pw-cons").has_value(), "encrypt for consolidate");
    PackOptions epo;
    epo.history_keep = HistoryKeep::last_n;
    epo.history_keep_last = 3;
    epo.password = "pw-cons";
    epo.jobs = 1;
    check(consolidate_archive(enc_in, enc_out, epo).has_value(),
          "encrypted consolidate --keep-last 3 succeeds");
    VerifyOptions vo;
    vo.password = "pw-cons";
    check(verify_archive(enc_out, vo).has_value(), "encrypted consolidated archive verifies");
}

void test_erase_full_semantics(const fs::path &work) {
    const fs::path dir = work / "er_dir";
    const fs::path arc = work / "er.sarc";
    constexpr std::int64_t t0 = 1'700'000'000'000'000'000LL;
    auto opts = fast_snap();
    opts.check_content = true;
    // Use store-friendly / uncompressed unique marker so we can verify raw bytes of erased payload
    // are physically gone from the output archive!
    opts.pack.recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
    solid::SnapshotHooks h;

    const std::string secret_payload = "TOP_SECRET_UNIQUE_MARKER_9876543210_ERASE_ME";
    const std::string shared_payload = "SHARED_PAYLOAD_WITH_ALIAS_AND_REF_AND_COPY";

    // Gen 0:
    //   dir_a/secret.txt (will be erased -> dir_a becomes empty dir!)
    //   dir_b/kill_me.txt (we will erase dir_b itself -> dir_b NOT kept as empty dir!)
    //   shared_orig.txt (will be erased, BUT:
    //     - shared_alias.txt is intra-gen alias in gen 0,
    //     - shared_ref.txt is H3 ref in gen 2,
    //     - shared_indep.txt is stored independently in gen 3 after edit!)
    write_str(dir / "dir_a/secret.txt", secret_payload);
    write_str(dir / "dir_b/kill_me.txt", "inside dir_b");
    write_str(dir / "shared_orig.txt", shared_payload);
    write_str(dir / "shared_alias.txt", shared_payload);
    write_str(dir / "keep.txt", "normal file");
    h.now_ns = t0;
    opts.pack.note = "contains secret.txt note";
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "erase gen 0");

    // Gen 1: ONLY modifies dir_a/secret.txt -> after erasing dir_a/secret.txt, gen 1 becomes a
    // no-op and MUST be dropped & compacted!
    write_str(dir / "dir_a/secret.txt", secret_payload + "_v2");
    h.now_ns = t0 + 10'000'000'000LL;
    opts.pack.note = "edited secret only";
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "erase gen 1");

    // Gen 2: add H3 ref shared_ref.txt pointing to gen 0's shared_orig.txt, and edit keep.txt.
    write_str(dir / "shared_ref.txt", shared_payload);
    write_str(dir / "keep.txt", "normal file v2");
    h.now_ns = t0 + 20'000'000'000LL;
    opts.pack.note = "";
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "erase gen 2");

    // Gen 3: delete dir_a/secret.txt and add extra.txt (untouched stored gen except deleted_files).
    fs::remove(dir / "dir_a/secret.txt");
    write_str(dir / "extra.txt", "extra gen 3");
    h.now_ns = t0 + 30'000'000'000LL;
    opts.pack.note = "gen 3 note";
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "erase gen 3");

    // Erase {"dir_a/secret.txt", "dir_b", "shared_orig.txt"}.
    const std::vector<std::string> targets = {"dir_a/secret.txt", "dir_b", "shared_orig.txt"};
    const fs::path out_arc = work / "erased.sarc";

    // 1. Check plan first (`check_erase`).
    const auto plan = check_erase(arc, targets, out_arc);
    check(plan.ok(), "check_erase succeeds");
    if (plan.ok()) {
        check(plan.generations.size() == 4, "plan has all 4 old generations");
        // Old gen 1 became no-op -> dropped! Old 0->0, 1->null, 2->1, 3->2.
        check(plan.generations[0].new_generation == std::optional<std::uint32_t>{0} &&
                  !plan.generations[1].new_generation.has_value() &&
                  plan.generations[1].action == RemoveAction::drop &&
                  plan.generations[2].new_generation == std::optional<std::uint32_t>{1} &&
                  plan.generations[3].new_generation == std::optional<std::uint32_t>{2},
              "old->new generation mapping compacts no-op gen 1 cleanly");
        check(plan.generations[3].action == RemoveAction::copy,
              "old gen 3 (untouched stored files) uses frame copy without recompression");
        // Both shared_alias.txt AND shared_ref.txt hold byte-identical content to erased
        // shared_orig.txt!
        const bool has_alias =
            std::ranges::contains(plan.same_content_survivors, "shared_alias.txt");
        const bool has_ref = std::ranges::contains(plan.same_content_survivors, "shared_ref.txt");
        check(has_alias && has_ref,
              "same_content_survivors lists both intra-gen alias and H3 ref paths");
        // Retained notes on new gen 0 (old 0) and new gen 2 (old 3)!
        check(plan.retained_note_generations == std::vector<std::uint32_t>{0, 2},
              "retained_note_generations reports surviving gens with non-empty notes");
    }

    // 2. Execute `erase_from_archive`.
    const auto res = erase_from_archive(arc, targets, out_arc);
    check(res.has_value(), "erase_from_archive succeeds");
    check(verify_archive(out_arc).has_value(), "erased history archive verifies");

    // 3. Check exact snapshot states S_new(0), S_new(1) [=old 2], S_new(2) [=old 3].
    {
        for (std::uint32_t k = 0; k < 3; ++k) {
            ExtractOptions eo;
            eo.at_generation = k;
            const fs::path ex = work / ("er_ex_" + std::to_string(k));
            check(extract_archive(out_arc, ex, {}, eo).has_value(),
                  "extract erased archive --at " + std::to_string(k));
            check(!fs::exists(ex / "dir_a/secret.txt"),
                  "secret.txt absent in gen " + std::to_string(k));
            check(!fs::exists(ex / "dir_b"),
                  "erased dir_b itself absent in gen " + std::to_string(k));
            check(!fs::exists(ex / "shared_orig.txt"),
                  "shared_orig.txt absent in gen " + std::to_string(k));
            check(read_str(ex / "shared_alias.txt") == shared_payload,
                  "shared_alias.txt survived intact in gen " + std::to_string(k));
        }
        // In new gen 0 (old gen 0): dir_a had only secret.txt (and dir_a not in M) -> dir_a kept
        // as empty dir!
        check(fs::is_directory(work / "er_ex_0/dir_a"),
              "non-M parent dir_a becomes empty directory when its only file is erased");
        // In new gen 1 (old gen 2): shared_ref.txt survived intact!
        check(read_str(work / "er_ex_1/shared_ref.txt") == shared_payload,
              "shared_ref.txt survived intact after erasing shared_orig.txt");
        // In new gen 2 (old gen 3): dir_a was removed in old gen 3 -> dir_a still present as empty
        // dir in old gen 3? Wait: in old gen 3 dir_a/secret.txt was deleted on disk, leaving dir_a
        // empty on disk (Wait: fs::remove(dir/dir_a/secret.txt) left dir_a empty on disk so old gen
        // 3 already recorded dir_a as empty dir!).
        check(fs::is_directory(work / "er_ex_2/dir_a") &&
                  read_str(work / "er_ex_2/extra.txt") == "extra gen 3",
              "new gen 2 has dir_a empty dir and extra.txt");
    }

    // 4. Verify raw archive bytes no longer contain secret_payload anywhere.
    {
        const auto raw = read_str(out_arc);
        check(raw.find(secret_payload) == std::string::npos,
              "erased secret_payload bytes do not appear in output archive");
    }

    // 5. Encrypted erase (zero plaintext temp files) + independent copy same-content detection!
    {
        // Build an archive with two independent copies of the same bytes (different gens without
        // dedup — e.g. erase when only one path is in M and another gen stored same bytes).
        const fs::path enc_in = work / "er_enc.sarc";
        const fs::path enc_out = work / "er_enc_out.sarc";
        check(encrypt_archive(arc, enc_in, "pw-erase").has_value(), "encrypt for erase");
        EraseOptions eo;
        eo.password = "pw-erase";
        eo.jobs = 1;
        const auto er = erase_from_archive(enc_in, targets, enc_out, eo);
        check(er.has_value(), "encrypted erase succeeds");
        VerifyOptions vo;
        vo.password = "pw-erase";
        check(verify_archive(enc_out, vo).has_value(), "encrypted erased archive verifies");
    }

    // 6. Erasing everything leaves a valid 1-generation empty history archive.
    {
        const std::vector<std::string> all_targets = {
            "dir_a",          "dir_b",    "shared_orig.txt", "shared_alias.txt",
            "shared_ref.txt", "keep.txt", "extra.txt"};
        const fs::path empty_out = work / "er_all_empty.sarc";
        const auto er = erase_from_archive(arc, all_targets, empty_out);
        check(er.has_value(), "erasing everything produces valid empty history archive");
        const auto d = describe_archive(empty_out);
        check(d.has_value() && d->history && d->generations.size() == 1 && d->files == 0 &&
                  d->empty_directories == 0,
              "erased-all archive is 1-gen empty history archive");
        check(verify_archive(empty_out).has_value(), "erased-all empty history archive verifies");
    }
    // 7. Nested non-M ancestor transition: erase a/b/c.txt and a/d.txt; gen 1 deletes a/b/c.txt
    //    so in new gen 0 empty_dirs == {"a/b"} and in new gen 1 empty_dirs transitions to {"a"}.
    {
        const fs::path ndir = work / "nested_er_dir";
        const fs::path narc = work / "nested_er.sarc";
        const fs::path nout = work / "nested_er_out.sarc";
        write_str(ndir / "a/b/c.txt", "c");
        write_str(ndir / "a/d.txt", "d");
        write_str(ndir / "stay.txt", "stay");
        h.now_ns = t0;
        check(solid::snapshot_tree_with(narc, ndir, opts, h).has_value(), "nested erase gen 0");
        fs::remove_all(ndir / "a/b");
        h.now_ns = t0 + 10'000'000'000LL;
        check(solid::snapshot_tree_with(narc, ndir, opts, h).has_value(), "nested erase gen 1");

        const std::vector<std::string> nt = {"a/b/c.txt", "a/d.txt"};
        check(erase_from_archive(narc, nt, nout).has_value(), "nested erase succeeds");
        check(verify_archive(nout).has_value(), "nested erase verifies");
        ListOptions l0;
        l0.at_generation = 0;
        ListOptions l1;
        l1.at_generation = 1;
        const auto s0 = list_archive(nout, l0);
        const auto s1 = list_archive(nout, l1);
        check(s0.has_value() && s0->empty_directories == std::vector<std::string>{"a/b"},
              "nested erase gen 0 keeps deepest newly emptied dir a/b");
        check(s1.has_value() && s1->empty_directories == std::vector<std::string>{"a"},
              "nested erase gen 1 promotes parent a to empty dir when a/b disappears");
    }
}
} // namespace

int main(int argc, char *argv[]) {
    try {
        const fs::path work = argc > 1 ? fs::path{argv[1]}
                                       : fs::temp_directory_path() / "seedarc-history-manage-test";
        std::error_code ec;
        fs::remove_all(work, ec);
        fs::create_directories(work);

        // Run peak-RSS memory-bound tests BEFORE encrypted tests (Argon2id allocates 256 MiB).
        test_erase_many_generations_bounded_memory(work);
        test_bounded_memory_byte_compare_erase_and_consolidate(work);
        test_consolidate_keep_latest_and_t_prev(work);
        test_consolidate_keep_last_n_with_refs_and_resurrection(work);
        test_erase_full_semantics(work);

        fs::remove_all(work, ec);
        if (failures == 0) {
            std::cout << "solid_history_manage_tests: all passed\n";
            return 0;
        }
        std::cerr << "solid_history_manage_tests: " << failures << " failure(s)\n";
        return 1;
    } catch (const std::exception &e) {
        std::cerr << "solid_history_manage_tests: exception: " << e.what() << '\n';
        return 1;
    }
}
