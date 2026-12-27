// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 6.2 tests for ADR-0035 (`snapshot_tree` / H1 / H2 mass-delete / H3 / H5):
// - 20+ sequential snapshots (adds, edits, deletes, empty dirs, file<->dir swaps, case-only
//   renames, Unicode paths, empty files, empty history archive, split large file) + round-trip at
//   every --at k;
// - No-op snapshot leaves archive untouched;
// - Deterministic content fingerprint with default added_time, byte-identical archive with fixed
//   --added-time across --jobs;
// - H1 mtime/size & T_prev: mtime-only edit -> H3 ref (earliest gen smallest entry_idx); mixed
//   --exact-times vs default 100 ns; T_prev - 3s racy window catches same-mtime same-size edit;
//   outside window caught by default & skipped by --trust-times; future --added-time refused;
//   clock rollback (T_prev > T_now) forces full content check; stripped/missing T_prev forces full
//   content check even with future-mtime files; unreadable/locked file fails snapshot and never
//   deletes; self-exclusion for single-file and volume archives inside folder; TOCTOU mutation
//   aborts and rolls back;
// - H2 mass deletion: >50% net delete refused, --allow-mass-delete allowed, renaming a folder with
//   >50% files including intra-gen dedup aliases has net_deleted == 0;
// - H3 CRC32C collision: distinct bytes with identical (size, CRC32C) never produce a false ref;
// - H5 large-file re-storage warning (>= 4 MiB replaced);
// - Encrypted, recovery, and volume snapshot combos.

#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container_v2.hpp"
#include "solid/snapshot_internal.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <span>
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

fs::path u8p(std::string_view s) { return fs::path{std::u8string{s.begin(), s.end()}}; }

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
    if (ts[1].tv_nsec < 0) {
        ts[1].tv_sec -= 1;
        ts[1].tv_nsec += 1'000'000'000L;
    }
    return utimensat(AT_FDCWD, p.c_str(), ts, 0) == 0;
#endif
}

SnapshotOptions fast_opts() {
    SnapshotOptions o;
    o.pack.recipe = "solid/zstd-3/g1-r0/frame-16MiB/dedup";
    o.pack.jobs = 1;
    o.pack.front_tables = false;
    return o;
}

// Snapshots a folder's exact file & empty-dir tree for comparison against `extract_archive --at k`.
struct TreeState {
    std::map<std::string, std::string> files;
    std::vector<std::string> empty_dirs;
    bool operator==(const TreeState &) const = default;
};

TreeState capture_tree(const fs::path &root) {
    TreeState st;
    std::vector<std::string> all_dirs;
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
        const auto rel = fs::relative(entry.path(), root).generic_u8string();
        std::string key(reinterpret_cast<const char *>(rel.data()), rel.size());
        if (entry.is_directory()) {
            all_dirs.push_back(std::move(key));
        } else if (entry.is_regular_file()) {
            st.files.emplace(std::move(key), read_str(entry.path()));
        }
    }
    std::ranges::sort(all_dirs);
    for (const auto &d : all_dirs) {
        const std::string prefix = d + "/";
        bool has_child = false;
        for (const auto &[fp, _] : st.files) {
            if (fp.starts_with(prefix)) {
                has_child = true;
                break;
            }
        }
        if (!has_child) {
            for (const auto &other : all_dirs) {
                if (other.starts_with(prefix)) {
                    has_child = true;
                    break;
                }
            }
        }
        if (!has_child) {
            st.empty_dirs.push_back(d);
        }
    }
    return st;
}

// Forges a distinct 8-byte payload with the exact same CRC32C as `orig` (GF(2) linear solve).
std::string forge_crc32c_collision(std::string_view orig) {
    check(orig.size() == 8, "forge_crc32c_collision expects 8 bytes");
    const std::uint32_t target = crc32c(std::as_bytes(std::span{orig}));
    std::array<std::byte, 8> base{};
    for (std::size_t i = 0; i < 4; ++i) {
        base[i] = static_cast<std::byte>(orig[i]);
    }
    base[0] ^= std::byte{0x01}; // flip 1 bit in prefix so payload is guaranteed distinct
    const std::uint32_t c_base = crc32c(base);
    std::uint32_t rhs = c_base ^ target;

    // Columns: effect of flipping bit k (0..31) in bytes 4..7 on CRC32C.
    std::array<std::uint32_t, 32> col{};
    for (std::uint32_t k = 0; k < 32; ++k) {
        auto probe = base;
        probe[4 + (k / 8)] ^= static_cast<std::byte>(1U << (k % 8));
        col[k] = crc32c(probe) ^ c_base;
    }
    // Build 32 rows (each row is bitmask of columns + augmented rhs bit).
    std::array<std::uint64_t, 32> rows{};
    for (std::uint32_t r = 0; r < 32; ++r) {
        std::uint64_t mask = 0;
        for (std::uint32_t c = 0; c < 32; ++c) {
            if (((col[c] >> r) & 1U) != 0) {
                mask |= (std::uint64_t{1} << c);
            }
        }
        if (((rhs >> r) & 1U) != 0) {
            mask |= (std::uint64_t{1} << 32);
        }
        rows[r] = mask;
    }
    // Gauss-Jordan over GF(2).
    for (std::uint32_t p = 0; p < 32; ++p) {
        std::uint32_t pivot = p;
        while (pivot < 32 && ((rows[pivot] >> p) & 1ULL) == 0) {
            ++pivot;
        }
        check(pivot < 32, "CRC32C matrix invertible");
        if (pivot < 32) {
            std::swap(rows[p], rows[pivot]);
            for (std::uint32_t r = 0; r < 32; ++r) {
                if (r != p && ((rows[r] >> p) & 1ULL) != 0) {
                    rows[r] ^= rows[p];
                }
            }
        }
    }
    std::uint32_t sol = 0;
    for (std::uint32_t p = 0; p < 32; ++p) {
        if (((rows[p] >> 32) & 1ULL) != 0) {
            sol |= (1U << p);
        }
    }
    for (std::uint32_t k = 0; k < 32; ++k) {
        if (((sol >> k) & 1U) != 0) {
            base[4 + (k / 8)] ^= static_cast<std::byte>(1U << (k % 8));
        }
    }
    std::string out(8, '\0');
    for (std::size_t i = 0; i < 8; ++i) {
        out[i] = static_cast<char>(base[i]);
    }
    check(out != orig && crc32c(std::as_bytes(std::span{out})) == target,
          "forged exact 8-byte CRC32C collision");
    return out;
}

void test_22_snapshots_roundtrip_and_determinism(const fs::path &work) {
    const fs::path folder = work / "seq_folder";
    const fs::path arc = work / "seq.sarc";
    fs::create_directories(folder);

    std::vector<TreeState> expected;
    auto opts = fast_opts();
    opts.pack.allow_empty = true;
    std::int64_t clock_ns = 1'700'000'000'000'000'000LL;
    const auto take_snap = [&](const std::string &note, bool expect_unchanged = false) {
        clock_ns += 10'000'000'000LL; // +10s per snapshot (past 3s window)
        opts.pack.note = note;
        solid::SnapshotHooks hooks;
        hooks.now_ns = clock_ns;
        const auto r = solid::snapshot_tree_with(arc, folder, opts, hooks);
        check(r.has_value(), "snapshot '" + note + "' succeeds");
        if (r) {
            check(r->unchanged == expect_unchanged,
                  "snapshot '" + note + "' unchanged == " + (expect_unchanged ? "true" : "false"));
            if (!expect_unchanged) {
                expected.push_back(capture_tree(folder));
            }
        }
        return r;
    };

    // Gen 0: empty history archive (--allow-empty).
    (void)take_snap("g0 empty");
    // No-op right after empty archive.
    (void)take_snap("g0 noop", true);

    // Gen 1: add files, Unicode path, empty file, empty dirs.
    write_str(folder / "alpha.txt", "alpha v1");
    write_str(folder / "zero.bin", "");
    write_str(folder / u8p("文档/说明.txt"), "中文内容 v1");
    fs::create_directories(folder / "empty_one");
    fs::create_directories(folder / "empty_two");
    set_mtime_unix_ns(folder / "alpha.txt", clock_ns - 5'000'000'000LL);
    (void)take_snap("g1 initial files");
    (void)take_snap("g1 noop", true);

    // Gen 2: edit alpha.txt, add file under empty_one (implicitly clears empty_one), add sub dir
    // under empty_two (implicitly clears empty_two).
    write_str(folder / "alpha.txt", "alpha v2 modified");
    write_str(folder / "empty_one/inside.txt", "inside");
    fs::create_directories(folder / "empty_two/deeper");
    (void)take_snap("g2 edits and dir transitions");

    // Gen 3: rename alpha.txt -> renamed/alpha.txt (should become H3 ref, 0 stored files!).
    fs::create_directories(folder / "renamed");
    fs::rename(folder / "alpha.txt", folder / "renamed/alpha.txt");
    {
        const auto r = take_snap("g3 rename");
        if (r) {
            check(r->stored_files == 0 && r->ref_files == 1 && r->deleted_files == 1 &&
                      r->net_deleted_files == 0,
                  "g3 pure rename creates H3 ref with 0 stored and 0 net deleted");
        }
    }

    // Gen 4: case-only rename renamed/alpha.txt -> RENAMED/Alpha.txt.
    fs::create_directories(folder / "tmp_case");
    fs::rename(folder / "renamed/alpha.txt", folder / "tmp_case/Alpha.txt");
    fs::remove(folder / "renamed");
    fs::rename(folder / "tmp_case", folder / "RENAMED");
    {
        const auto r = take_snap("g4 case rename");
        if (r) {
            check(r->stored_files == 0 && r->ref_files == 1, "g4 case-only rename uses H3 ref");
        }
    }

    // Gen 5: file <-> dir swap (replace zero.bin with empty dir zero.bin).
    fs::remove(folder / "zero.bin");
    fs::create_directories(folder / "zero.bin");
    (void)take_snap("g5 file to empty dir");

    // Gen 6: swap empty dir zero.bin back to a non-empty file.
    fs::remove(folder / "zero.bin");
    write_str(folder / "zero.bin", "now a real file");
    (void)take_snap("g6 empty dir to file");

    // Gen 7..21: 15 incremental edits, additions, reverts (H3 ref back to gen 1!), deletions.
    for (int step = 7; step <= 21; ++step) {
        const auto p = folder / ("series/item_" + std::to_string(step) + ".txt");
        write_str(p, "payload step " + std::to_string(step));
        if (step == 10) {
            write_str(folder / "RENAMED/Alpha.txt", "alpha v1"); // reverts to gen 1 content!
        }
        if (step == 14) {
            fs::remove(folder / "series/item_8.txt");
            fs::remove(folder / "empty_two/deeper");
        }
        if (step == 18) {
            write_str(folder / u8p("文档/说明.txt"), "中文内容 v2 更新");
        }
        (void)take_snap("g" + std::to_string(step));
    }

    check(expected.size() == 22, "22 distinct snapshots created");
    check(verify_archive(arc).has_value(), "22-gen history archive verifies");

    // Extract & verify byte-exact round-trip at every single generation 0..21!
    for (std::uint32_t k = 0; k < expected.size(); ++k) {
        const fs::path out = work / ("roundtrip_" + std::to_string(k));
        ExtractOptions eo;
        eo.at_generation = k;
        const auto ex = extract_archive(arc, out, {}, eo);
        check(ex.has_value(), "extract 22-gen archive --at " + std::to_string(k));
        if (ex) {
            check(capture_tree(out) == expected[k],
                  "round-trip tree exact match at gen " + std::to_string(k));
        }
    }

    // Determinism check: fixed --added-time across --jobs 1 vs --jobs 4 yields identical bytes;
    // different default added_time yields identical content_fingerprint.
    {
        const fs::path src = work / "det_src";
        write_str(src / "f1.txt", "determinism file one");
        write_str(src / "f2.txt", "determinism file two");
        set_mtime_unix_ns(src / "f1.txt", 1'700'000'000'000'000'000LL);
        set_mtime_unix_ns(src / "f2.txt", 1'700'000'000'000'000'000LL);

        const fs::path a1 = work / "det_j1.sarc";
        const fs::path a2 = work / "det_j4.sarc";
        const fs::path a3 = work / "det_t2.sarc";
        auto o1 = fast_opts();
        o1.added_time_mode = SnapshotAddedTimeMode::explicit_utc;
        o1.explicit_added_time = 1'700'000'010'000'000'000LL;
        solid::SnapshotHooks h1;
        h1.now_ns = 1'700'000'020'000'000'000LL;
        check(solid::snapshot_tree_with(a1, src, o1, h1).has_value(), "det j1 gen 0");
        auto o2 = o1;
        o2.pack.jobs = 4;
        check(solid::snapshot_tree_with(a2, src, o2, h1).has_value(), "det j4 gen 0");
        check(read_str(a1) == read_str(a2),
              "fixed --added-time produces byte-identical archive across --jobs 1 and 4");

        auto o3 = fast_opts();
        solid::SnapshotHooks h3;
        h3.now_ns = 1'700'000'099'000'000'000LL;
        check(solid::snapshot_tree_with(a3, src, o3, h3).has_value(), "det different time");
        const auto d1 = describe_archive(a1);
        const auto d3 = describe_archive(a3);
        check(d1 && d3 &&
                  d1->generations[0].content_fingerprint == d3->generations[0].content_fingerprint,
              "default added_time keeps identical content_fingerprint");
        check(read_str(a1) != read_str(a3),
              "different added_time produces different whole-archive bytes");
    }
}

void test_h1_change_detection_and_t_prev_security(const fs::path &work) {
    const fs::path folder = work / "h1_folder";
    const fs::path arc = work / "h1.sarc";
    fs::create_directories(folder);

    constexpr std::int64_t t_base = 1'700'000'000'000'000'000LL;
    write_str(folder / "old.txt", "AAAAAA");
    write_str(folder / "near.txt", "BBBBBB");
    write_str(folder / "touch.txt", "CCCCCC");
    set_mtime_unix_ns(folder / "old.txt", t_base - 10'000'000'000LL); // T0 - 10s (outside 3s)
    set_mtime_unix_ns(folder / "near.txt", t_base - 1'500'000'000LL); // T0 - 1.5s (inside 3s!)
    set_mtime_unix_ns(folder / "touch.txt", t_base - 10'000'000'000LL);

    // Sections 2 to 6 are about the fast way, except 3; sections 3 and 7 about the default.
    auto opts = fast_opts();
    check(opts.check_content, "contents are compared by default");
    opts.check_content = false;
    solid::SnapshotHooks hooks;
    hooks.now_ns = t_base;
    check(solid::snapshot_tree_with(arc, folder, opts, hooks).has_value(), "h1 gen 0");

    // 1. Future --added-time > T_now MUST be refused.
    {
        auto bad = opts;
        bad.added_time_mode = SnapshotAddedTimeMode::explicit_utc;
        bad.explicit_added_time = t_base + 5'000'000'000LL;
        solid::SnapshotHooks h;
        h.now_ns = t_base + 1'000'000'000LL;
        check_code(solid::snapshot_tree_with(arc, folder, bad, h), ErrorCode::invalid_argument,
                   "future --added-time rejected");
    }

    // 2. Racy window (T_prev - 3s): modify near.txt keeping SAME size and SAME mtime (simulating
    //    FAT/exFAT 2s granularity). Also modify old.txt keeping SAME size and backdated mtime
    //    outside 3s window. Also touch touch.txt (mtime changed, content unchanged).
    write_str(folder / "near.txt", "BBXXBB");
    set_mtime_unix_ns(folder / "near.txt", t_base - 1'500'000'000LL); // unchanged mtime inside 3s
    write_str(folder / "old.txt", "AAXXAA");
    set_mtime_unix_ns(folder / "old.txt", t_base - 10'000'000'000LL);  // unchanged mtime outside 3s
    set_mtime_unix_ns(folder / "touch.txt", t_base + 5'000'000'000LL); // mtime changed, same bytes

    hooks.now_ns = t_base + 20'000'000'000LL;
    {
        const auto r = solid::snapshot_tree_with(arc, folder, opts, hooks);
        check(r.has_value(), "h1 gen 1 --trust-times");
        if (r) {
            check(r->stored_files == 1, "racy-window near.txt detected & stored, old.txt skipped");
            check(r->ref_files == 1, "mtime-only touch.txt became H3 ref (not re-stored)");
        }
        const auto ex = extract_archive(arc, work / "h1_g1");
        check(ex.has_value(), "extract h1 gen 1");
        check(read_str(work / "h1_g1/near.txt") == "BBXXBB", "near.txt edit captured");
        check(read_str(work / "h1_g1/old.txt") == "AAAAAA",
              "outside-window backdated old.txt skipped with --trust-times");
    }

    // 3. The default catches outside-window old.txt!
    {
        const auto cc = fast_opts();
        hooks.now_ns = t_base + 30'000'000'000LL;
        const auto r = solid::snapshot_tree_with(arc, folder, cc, hooks);
        check(r.has_value(), "h1 gen 2 default");
        if (r) {
            check(r->stored_files == 1 && r->ref_files == 0,
                  "the default catches backdated old.txt");
        }
        check(extract_archive(arc, work / "h1_g2").has_value(), "extract h1 gen 2");
        check(read_str(work / "h1_g2/old.txt") == "AAXXAA", "old.txt updated by default");
    }

    // 4. Clock rollback (T_prev > T_now) forces automatic full content check!
    {
        write_str(folder / "old.txt", "AAYYAA");
        set_mtime_unix_ns(folder / "old.txt", t_base - 10'000'000'000LL);
        hooks.now_ns = t_base + 15'000'000'000LL; // earlier than T_prev (t_base + 30s)!
        const auto r = solid::snapshot_tree_with(arc, folder, opts, hooks);
        check(r.has_value(), "h1 gen 3 clock rollback");
        if (r) {
            check(r->clock_fallback && r->stored_files == 1,
                  "clock rollback triggers full content fallback and catches old.txt");
        }
    }

    // 5. Stripped archive (missing T_prev) with a future-mtime file still forces full content
    // check!
    {
        const fs::path stripped = work / "h1_stripped.sarc";
        check(strip_archive(arc, stripped, StripOptions{}).has_value(), "strip h1 archive");
        write_str(folder / "old.txt", "AAZZAA");
        set_mtime_unix_ns(folder / "old.txt", t_base - 10'000'000'000LL);
        write_str(folder / "future.txt", "FUTURE");
        set_mtime_unix_ns(folder / "future.txt", t_base + 1'000'000'000'000LL); // far future mtime
        hooks.now_ns = t_base + 50'000'000'000LL;
        const auto r = solid::snapshot_tree_with(stripped, folder, opts, hooks);
        check(r.has_value(), "snapshot after strip");
        if (r) {
            check(
                r->clock_fallback && r->stored_files == 2,
                "missing T_prev after strip forces full content check (both old.txt & future.txt)");
        }
    }

    // 6. Mixing --exact-times and default 100 ns precision: 100 ns rounded comparison avoids
    //    spurious updates.
    {
        auto ex_opts = opts;
        ex_opts.pack.time_resolution_ns = exact_time_resolution_ns;
        hooks.now_ns = t_base + 60'000'000'000LL;
        // Take a snapshot of folder with --exact-times, then immediately with default 100ns.
        const fs::path mix_arc = work / "mix_time.sarc";
        check(solid::snapshot_tree_with(mix_arc, folder, ex_opts, hooks).has_value(),
              "exact-times gen 0");
        hooks.now_ns = t_base + 70'000'000'000LL;
        const auto r = solid::snapshot_tree_with(mix_arc, folder, opts, hooks);
        check(r.has_value() && r->unchanged,
              "default 100 ns snapshot after --exact-times sees unchanged files as unchanged");
    }

    // 7. Two releases from different folders with one fixed file time: the default stores what
    //    changed and nothing else, on any number of threads, without a note about the clock.
    const auto release = [&](const char *name, std::string_view app) {
        fs::path dir = work / name;
        fs::create_directories(dir / "lib");
        write_str(dir / "app.bin", app);
        write_str(dir / "same.txt", "unchanged");
        write_str(dir / "lib/big.txt", std::string(100'000, 'x'));
        for (const auto *f : {"app.bin", "same.txt", "lib/big.txt"}) {
            set_mtime_unix_ns(dir / f, t_base - 86'400'000'000'000LL);
        }
        return dir;
    };
    const auto one = release("rel_1", "version AAAA");
    const auto two = release("rel_2", "version BBBB");
    std::string first;
    for (const auto jobs : {std::optional<std::uint32_t>{1}, std::optional<std::uint32_t>{4},
                            std::optional<std::uint32_t>{}}) {
        const auto tag = jobs ? std::to_string(*jobs) : std::string{"auto"};
        const fs::path rel = work / ("rel_" + tag + ".sarc");
        auto o = fast_opts();
        o.pack.jobs = jobs;
        hooks.now_ns = t_base;
        check(solid::snapshot_tree_with(rel, one, o, hooks).has_value(), "release 1");
        hooks.now_ns = t_base + 1'000'000'000LL;
        const auto r = solid::snapshot_tree_with(rel, two, o, hooks);
        check(r && r->stored_files == 1 && r->ref_files == 0 && !r->clock_fallback,
              "only the changed file of release 2 is stored");
        const fs::path out = work / ("rel_out_" + tag);
        check(extract_archive(rel, out).has_value(), "extract release 2");
        check(read_str(out / "app.bin") == "version BBBB", "release 2 has its own app.bin");
        hooks.now_ns = t_base - 1'000'000'000LL; // before the last snapshot
        const auto again = solid::snapshot_tree_with(rel, two, o, hooks);
        check(again && again->unchanged && !again->clock_fallback,
              "the same release again is no change, and the clock does not matter");
        const auto bytes = read_str(rel);
        if (first.empty()) {
            first = bytes;
        }
        check(bytes == first, "the archive does not depend on the number of threads");
    }
}

void test_read_error_self_exclusion_toctou_mass_delete_and_crc_collision(const fs::path &work) {
    // 1. Unreadable/locked file fails snapshot and NEVER deletes (Windows exclusive lock / Linux
    // chmod).
    {
        const fs::path dir = work / "lock_dir";
        const fs::path arc = work / "lock.sarc";
        write_str(dir / "keep.txt", "keep");
        write_str(dir / "secret.txt", "cannot read while locked");
        auto opts = fast_opts();
        opts.check_content = true;
        check(snapshot_tree(arc, dir, opts).has_value(), "lock test gen 0");
        const auto before_bytes = read_str(arc);

#ifdef _WIN32
        HANDLE h = CreateFileW((dir / "secret.txt").c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        check(h != INVALID_HANDLE_VALUE, "exclusively locked secret.txt");
        const auto r = snapshot_tree(arc, dir, opts);
        CloseHandle(h);
        check(!r.has_value(), "locked file causes snapshot to fail");
        check(read_str(arc) == before_bytes,
              "failed snapshot leaves archive byte-for-byte unchanged");
#else
        if (geteuid() != 0) {
            check(chmod((dir / "secret.txt").c_str(), 0) == 0, "chmod 000 secret.txt");
            const auto r = snapshot_tree(arc, dir, opts);
            (void)chmod((dir / "secret.txt").c_str(), 0600);
            check(!r.has_value(), "unreadable file causes snapshot to fail");
            check(read_str(arc) == before_bytes, "failed snapshot leaves archive unchanged");
        }
#endif
    }

    // 2. Self-exclusion: archive & volumes inside source folder are skipped automatically.
    {
        const fs::path dir = work / "self_dir";
        write_str(dir / "doc.txt", "hello self exclusion");
        const fs::path arc = dir / "inside.sarc";
        auto opts = fast_opts();
        check(snapshot_tree(arc, dir, opts).has_value(), "self-inside gen 0");
        write_str(dir / "doc2.txt", "second file");
        const auto r1 = snapshot_tree(arc, dir, opts);
        check(r1.has_value(), "self-inside gen 1");
        if (r1) {
            check(r1->skipped_self >= 1, "self-inside skipped_self >= 1");
        }
        const auto l = list_archive(arc);
        check(l.has_value() && l->files.size() == 2,
              "archive inside folder is never archived into itself");

        // Volumes inside folder.
        const fs::path vdir = work / "self_vol_dir";
        write_str(vdir / "v1.bin", std::string(100'000, 'V'));
        const fs::path varc = vdir / "vol.sarc";
        auto vopts = fast_opts();
        vopts.pack.volume_size = 65536;
        check(snapshot_tree(varc, vdir, vopts).has_value(), "volume self-inside gen 0");
        write_str(vdir / "v2.bin", "small extra");
        const auto vr1 = snapshot_tree(varc, vdir, vopts);
        check(vr1.has_value() && vr1->skipped_self >= 1,
              "volume archive inside folder auto-excluded on incremental snapshot");
        const auto vl = list_archive(volume_path(varc, 1));
        check(vl.has_value() && vl->files.size() == 2,
              "volume files are never archived into themselves");
    }

    // 3. TOCTOU defense: mutate source file after comparison/encoding, right before commit.
    {
        const fs::path dir = work / "toctou_dir";
        const fs::path arc = work / "toctou.sarc";
        write_str(dir / "a.txt", "original payload");
        auto opts = fast_opts();
        check(snapshot_tree(arc, dir, opts).has_value(), "toctou gen 0");
        const auto before_bytes = read_str(arc);

        // Prepare a rename (H3 ref) and mutate the renamed file in before_toctou_recheck!
        fs::rename(dir / "a.txt", dir / "b.txt");
        solid::SnapshotHooks hooks;
        hooks.before_toctou_recheck = [&]() { write_str(dir / "b.txt", "TAMPERED MID-SNAPSHOT"); };
        const auto r = solid::snapshot_tree_with(arc, dir, opts, hooks);
        check_code(r, ErrorCode::io_error, "TOCTOU mutation aborts snapshot with io_error");
        check(read_str(arc) == before_bytes, "TOCTOU abort truncates archive back to exact bytes");
        check(verify_archive(arc).has_value(), "archive intact after TOCTOU rollback");
    }

    // 4. Mass deletion & directory rename with intra-gen dedup aliases (Mandatory Fix #4).
    {
        const fs::path dir = work / "mass_dir";
        const fs::path arc = work / "mass.sarc";
        fs::create_directories(dir / "sub");
        // Create 12 files inside sub/: 6 unique + 6 intra-gen dedup aliases!
        for (int i = 0; i < 6; ++i) {
            const std::string body = "dedup-group-payload-" + std::to_string(i);
            write_str(dir / "sub" / ("u" + std::to_string(i) + ".txt"), body);
            write_str(dir / "sub" / ("alias_" + std::to_string(i) + ".txt"), body);
        }
        auto opts = fast_opts();
        check(snapshot_tree(arc, dir, opts).has_value(), "mass test gen 0 (12 files)");

        // Rename entire sub/ -> moved_sub/ (100% of old paths vanish, but all content stays!).
        fs::rename(dir / "sub", dir / "moved_sub");
        const auto mv = snapshot_tree(arc, dir, opts);
        check(mv.has_value(),
              "renaming folder with >50% files including intra-gen dedup aliases succeeds");
        if (mv) {
            check(mv->net_deleted_files == 0 && mv->ref_files == 12 && mv->stored_files == 0,
                  "rename with aliases has net_deleted == 0 and 12 H3 refs");
        }

        // Now truly delete 8 of 12 files (66% > 50%) -> MUST be refused!
        for (int i = 0; i < 4; ++i) {
            fs::remove(dir / "moved_sub" / ("u" + std::to_string(i) + ".txt"));
            fs::remove(dir / "moved_sub" / ("alias_" + std::to_string(i) + ".txt"));
        }
        const auto before_del = read_str(arc);
        check_code(snapshot_tree(arc, dir, opts), ErrorCode::invalid_argument,
                   "deleting >50% net files refused without --allow-mass-delete");
        check(read_str(arc) == before_del, "refused mass delete leaves archive unchanged");

        auto allow = opts;
        allow.allow_mass_delete = true;
        const auto ok = snapshot_tree(arc, dir, allow);
        check(ok.has_value() && ok->net_deleted_files == 8,
              "--allow-mass-delete allows >50% net deletion");
    }

    // 5. Forged CRC32C collision MUST NOT create a false H3 ref!
    {
        const fs::path dir = work / "crc_dir";
        const fs::path arc = work / "crc.sarc";
        const std::string p1 = "SeedArc!";
        const std::string p2 = forge_crc32c_collision(p1);
        write_str(dir / "x.bin", p1);
        auto opts = fast_opts();
        opts.check_content = true;
        check(snapshot_tree(arc, dir, opts).has_value(), "crc collision gen 0");

        write_str(dir / "y.bin", p2);
        const auto r = snapshot_tree(arc, dir, opts);
        check(r.has_value(), "crc collision gen 1");
        if (r) {
            check(r->stored_files == 1 && r->ref_files == 0,
                  "CRC32C collision with distinct bytes is stored fresh, NOT falsely referenced");
        }
        check(extract_archive(arc, work / "crc_out").has_value(), "extract crc collision archive");
        check(read_str(work / "crc_out/x.bin") == p1 && read_str(work / "crc_out/y.bin") == p2,
              "both colliding files round-trip with exact distinct bytes");
    }

    // 6. H5 large-file re-storage warning (>= 4 MiB replaced).
    {
        const fs::path dir = work / "large_dir";
        const fs::path arc = work / "large.sarc";
        std::string big(4U << 20, 'A');
        write_str(dir / "big.bin", big);
        auto opts = fast_opts();
        check(snapshot_tree(arc, dir, opts).has_value(), "large file gen 0");
        big[0] = 'B';
        write_str(dir / "big.bin", big);
        opts.check_content = true;
        const auto r = snapshot_tree(arc, dir, opts);
        check(r.has_value() && !r->warnings.empty(),
              "replacing >= 4 MiB file emits H5 whole-file re-storage warning");
    }

    // 7. Encrypted + Recovery + Volume snapshot combinations.
    {
        const fs::path dir = work / "combo_dir";
        write_str(dir / "one.txt", "encrypted history file 1");
        const fs::path enc_arc = work / "enc_hist.sarc";
        auto opts = fast_opts();
        opts.pack.password = "hist-pw-123";
        opts.pack.recovery = Recovery{Recovery::Kind::percent, 5};
        check(snapshot_tree(enc_arc, dir, opts).has_value(), "encrypted+recovery history gen 0");

        write_str(dir / "two.txt", "encrypted history file 2");
        fs::rename(dir / "one.txt", dir / "one_moved.txt");
        const auto r1 = snapshot_tree(enc_arc, dir, opts);
        check(r1.has_value() && r1->stored_files == 1 && r1->ref_files == 1,
              "encrypted+recovery history incremental snapshot with H3 ref");

        VerifyOptions vo;
        vo.password = "hist-pw-123";
        check(verify_archive(enc_arc, vo).has_value(), "verify encrypted+recovery history");

        ExtractOptions eo;
        eo.password = "hist-pw-123";
        eo.at_generation = 0;
        check(extract_archive(enc_arc, work / "combo_g0", {}, eo).has_value(),
              "extract encrypted history --at 0");
        check(read_str(work / "combo_g0/one.txt") == "encrypted history file 1",
              "encrypted history gen 0 content");
        eo.at_generation = 1;
        check(extract_archive(enc_arc, work / "combo_g1", {}, eo).has_value(),
              "extract encrypted history --at 1");
        check(read_str(work / "combo_g1/one_moved.txt") == "encrypted history file 1" &&
                  read_str(work / "combo_g1/two.txt") == "encrypted history file 2",
              "encrypted history gen 1 content");
    }
}
} // namespace

int main(int argc, char *argv[]) {
    try {
        const fs::path work =
            argc > 1 ? fs::path{argv[1]} : fs::temp_directory_path() / "seedarc-history-snap-test";
        std::error_code ec;
        fs::remove_all(work, ec);
        fs::create_directories(work);

        test_22_snapshots_roundtrip_and_determinism(work);
        test_h1_change_detection_and_t_prev_security(work);
        test_read_error_self_exclusion_toctou_mass_delete_and_crc_collision(work);

        fs::remove_all(work, ec);
        if (failures == 0) {
            std::cout << "solid_history_snapshot_tests: all passed\n";
            return 0;
        }
        std::cerr << "solid_history_snapshot_tests: " << failures << " failure(s)\n";
        return 1;
    } catch (const std::exception &e) {
        std::cerr << "solid_history_snapshot_tests: exception: " << e.what() << '\n';
        return 1;
    }
}
