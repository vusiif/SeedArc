// SPDX-License-Identifier: GPL-3.0-or-later
// Solid archives on real directories (REF-002, split from solid_tests.cpp): pack / describe /
// verify / extract with round trips, refusals and damage; dedup with copies, size-only and
// CRC32C-only matches (P5); deep trees.
#include "solid_test_support.hpp"

#include "filesystem/input_tree.hpp"
#include "filesystem/safe_output_internal.hpp"
#include "seedarc/foreign_archive.hpp"

#include <initializer_list>
#include <set>
#include <stdexcept>
#include <stop_token>

#ifdef _WIN32
#include "win_test_support.hpp"
#else
#include <sys/stat.h>
#endif

#if defined(_WIN32) || defined(__linux__)
namespace solid_test {
namespace {
void extract_tests(const fs::path &work, const fs::path &tree, const fs::path &archive,
                   const fs::path &frame_hit) {
    const auto out = work / "out";
    const auto got = extract_archive(archive, out);
    check(got.has_value(), "extract" + (got ? "" : ": " + got.error().message));
    if (!got) {
        return;
    }
    // Five files in a, b, b/中文 (the empty directory-free tree of make_tree).
    const auto described = describe_archive(archive);
    check(got->files == 5 && got->directories == 3 && described && got->frames == described->frames,
          "extract summary");
    check_same_tree(snapshot(out), snapshot(tree), "the extracted tree equals the input");
    check_code(extract_archive(archive, out), ErrorCode::output_conflict,
               "existing target refused");

    // Failures publish nothing and leave no staging directory.
    check_code(extract_archive(frame_hit, work / "damaged-out"), ErrorCode::integrity_error,
               "a damaged frame stops the extraction");
    std::stop_source stop;
    stop.request_stop();
    check_code(extract_archive(archive, work / "stopped-out", stop.get_token()),
               ErrorCode::cancelled, "cancelled extraction");
    check_code(extract_archive(work / "missing.sarc", work / "missing-out"), ErrorCode::io_error,
               "missing archive");
    fs::create_directories(work / "file-parent");
    write_all(work / "file-parent" / "plain", text("x", 1));
    // The parent is opened as a directory: a file there is not followed (Windows: the opened
    // object is not a directory; Linux: O_DIRECTORY gives ENOTDIR), so unsafe_path.
    check_code(extract_archive(archive, work / "file-parent" / "plain" / "out"),
               ErrorCode::unsafe_path, "a file as the parent is refused");
#ifdef __linux__
    {
        // The one flush of the staged tree before publication (DES-002) fails: nothing appears.
        seedarc::experimental::internal::WriteFaults faults;
        faults.fail_tree_sync = true;
        const seedarc::experimental::internal::ScopedWriteFaults scope{faults};
        check_code(extract_archive(archive, work / "unsynced-out"), ErrorCode::io_error,
                   "a failed tree flush stops the extraction");
    }
#endif
    for (const auto *name : {"damaged-out", "stopped-out", "missing-out", "unsynced-out"}) {
        check(!fs::exists(work / name), std::string{"no output: "} + name);
    }
    check(!leftovers(work), "no staging directory left behind");
}
} // namespace

void archive_tests(const fs::path &work) {
    const auto tree = work / "tree";
    make_tree(tree);
    const std::string recipe = "solid/zstd-3/g3-r0/frame-16MiB/dedup";
    PackOptions one = pack_options(recipe, 1u);
    const auto a1 = work / "j1.sarc";
    const auto packed = pack_tree(tree, a1, one);
    check(packed.has_value(),
          "pack with one worker" + (packed ? "" : ": " + packed.error().message));
    if (!packed) {
        return;
    }
    check(packed->files == 5 && packed->recipe == recipe && packed->jobs.workers == 1,
          "pack summary");
    check(packed->archive_bytes == fs::file_size(a1), "summary size is the file size");
    PackOptions two = one;
    two.jobs = 2u;
    PackOptions automatic = pack_options(recipe, std::nullopt);
    check(pack_tree(tree, work / "j2.sarc", two).has_value() &&
              pack_tree(tree, work / "ja.sarc", automatic).has_value(),
          "pack with two and automatic workers");
    check(read_all(a1) == read_all(work / "j2.sarc") && read_all(a1) == read_all(work / "ja.sarc"),
          "worker count does not change the bytes");
    {
        // REV-002: several workers really running. The tree above is one frame (workers = 1
        // whatever --jobs says); a 50 MiB file in 16 MiB frames is split into four, so four
        // workers encode at once while one of them writes finished frames in order.
        const auto big_tree = work / "big-tree";
        fs::create_directories(big_tree);
        {
            std::ofstream big(big_tree / "big.bin", std::ios::binary);
            std::uint32_t state = 12345;
            std::string line;
            for (std::size_t written = 0; written < (50u << 20); written += line.size()) {
                state = state * 1664525u + 1013904223u; // fixed LCG: same file on every platform
                line = "row " + std::to_string(state >> 8) + " value " +
                       std::to_string(state % 1000) + "\n";
                big << line;
            }
        }
        PackOptions big_one = pack_options(recipe, 1u);
        PackOptions big_four = pack_options(recipe, 4u);
        const auto b1 = pack_tree(big_tree, work / "big-j1.sarc", big_one);
        const auto b4 = pack_tree(big_tree, work / "big-j4.sarc", big_four);
        check(b1 && b4 && b4->jobs.workers == 4, "a four-frame input packs with four workers");
        check(read_all(work / "big-j1.sarc") == read_all(work / "big-j4.sarc"),
              "four workers write the same bytes as one");
        const auto big_verified = verify_archive(work / "big-j4.sarc");
        check(big_verified && big_verified->bytes == fs::file_size(big_tree / "big.bin"),
              "the four-worker archive verifies");
        std::error_code ignored;
        fs::remove_all(big_tree, ignored);
        fs::remove(work / "big-j1.sarc", ignored);
        fs::remove(work / "big-j4.sarc", ignored);
    }
    const auto seed = solid::parse_recipe(recipe);
    PackOptions by_seed = pack_options(solid::seed_text(solid::encode_seed(*seed)), 1u);
    check(pack_tree(tree, work / "seed.sarc", by_seed).has_value() &&
              read_all(a1) == read_all(work / "seed.sarc"),
          "the 0x Seed form writes the same bytes");
    // A non-canonical Seed of the same recipe: same bytes (the canonical Seed is recorded); the
    // summary keeps the value given.
    const auto canonical = solid::encode_seed(*seed);
    const auto given = canonical + 7 * solid::recipe_count;
    const auto by_alias =
        pack_tree(tree, work / "seed-alias.sarc", pack_options(solid::seed_text(given), 1u));
    check(by_alias && by_alias->recipe_seed == canonical && by_alias->given_seed == given &&
              read_all(a1) == read_all(work / "seed-alias.sarc"),
          "a non-canonical Seed writes the canonical archive");
    const auto by_text = pack_tree(tree, work / "seed-text.sarc", pack_options(recipe, 1u));
    check(by_text && !by_text->given_seed, "no given Seed for a recipe text");

    const auto described = describe_archive(a1);
    check(described && described->files == 5 && described->recipe == recipe &&
              described->alias_files == 1 &&
              described->alias_bytes == fs::file_size(tree / "a" / "x.txt") &&
              described->archive_bytes == fs::file_size(a1),
          "describe");
    const auto verified = verify_archive(a1);
    std::uint64_t total = 0;
    for (const auto &e : fs::recursive_directory_iterator(tree)) {
        total += e.is_regular_file() ? e.file_size() : 0;
    }
    check(verified && verified->files == 5 && verified->bytes == total, "verify");

    // Refusals publish nothing and touch nothing.
    const auto before = read_all(a1);
    check_code(pack_tree(tree, a1, one), ErrorCode::output_conflict, "existing output refused");
    check(read_all(a1) == before, "existing output untouched");
    PackOptions bad = one;
    bad.recipe = "solid/zstd-9/g1-r1/frame-whole";
    check_code(pack_tree(tree, work / "bad.sarc", bad), ErrorCode::invalid_argument,
               "bad recipe refused");
    check(!fs::exists(work / "bad.sarc"), "bad recipe leaves no output");
    PackOptions zero = one;
    zero.jobs = 0u;
    check_code(pack_tree(tree, work / "zero.sarc", zero), ErrorCode::invalid_argument,
               "zero jobs refused");
    fs::create_directories(work / "empty-tree");
    check_code(pack_tree(work / "empty-tree", work / "empty.sarc", one),
               ErrorCode::invalid_argument, "an empty input is refused");
    std::stop_source stop;
    stop.request_stop();
    check_code(pack_tree(tree, work / "stopped.sarc", one, stop.get_token()), ErrorCode::cancelled,
               "cancelled before it starts");
    for (const auto *name : {"empty.sarc", "stopped.sarc", "zero.sarc"}) {
        check(!fs::exists(work / name), std::string{"no output: "} + name);
    }

    // Frame limit: a file of exactly the limit fits one frame (split cases: split_tests).
    const auto limit_tree = work / "limit";
    write_all(limit_tree / "exact", std::vector<char>(16u << 20, 'z'));
    PackOptions fast = pack_options("solid/zstd-1/g1-r0/frame-16MiB", 1u);
    const auto exact = pack_tree(limit_tree, work / "exact.sarc", fast);
    check(exact && exact->frames == 1 && exact->split_files == 0 &&
              verify_archive(work / "exact.sarc").has_value(),
          "a file of exactly the frame limit");

    // An archive written inside its own input does not list itself.
    const auto inner = tree / "inner.sarc";
    const auto self = pack_tree(tree, inner, one);
    check(self && self->files == 5, "the output inside the input is left out");
    fs::remove(inner);

    // Damage: frame bytes (index still fine), trailer bytes, truncation, revision, flags.
    const auto damaged = [&](const std::string &name, auto &&change) {
        auto bytes = before;
        change(bytes);
        const auto path = work / name;
        write_all(path, bytes);
        return path;
    };
    const auto frame_hit = damaged("frame.sarc", [&](std::vector<char> &b) {
        // The first frame starts right after the GEN record: header 32 | tag 8 | length 4.
        std::uint32_t body = 0;
        for (int i = 0; i < 4; ++i) {
            body |= std::uint32_t{static_cast<unsigned char>(b[40 + i])} << (8 * i);
        }
        b[32 + 16 + body + 4] ^= 0x40;
    });
    check(describe_archive(frame_hit).has_value(), "frame damage leaves the index readable");
    check_code(verify_archive(frame_hit), ErrorCode::integrity_error,
               "frame damage found by verify");
    const auto trailer_hit =
        damaged("trailer.sarc", [](std::vector<char> &b) { b[b.size() - 30] ^= 1; });
    check_code(describe_archive(trailer_hit), ErrorCode::integrity_error, "trailer damage refused");
    const auto cut = damaged("cut.sarc", [](std::vector<char> &b) { b.pop_back(); });
    check_code(describe_archive(cut), ErrorCode::malformed_archive, "truncation refused");
    const auto revision = damaged("rev.sarc", [](std::vector<char> &b) { b[8] = 4; });
    check_code(verify_archive(revision), ErrorCode::unsupported_feature, "another version refused");
    const auto flags = damaged("flags.sarc", [](std::vector<char> &b) { b[12] = 3; });
    check_code(verify_archive(flags), ErrorCode::unsupported_feature, "unknown flags refused");
    // A pre-freeze experimental archive (flag 1, ADR-0017) is refused by describe, verify and
    // extract alike, and extract leaves no output behind.
    const auto old = damaged("experimental.sarc", [](std::vector<char> &b) { b[12] = 1; });
    check_code(describe_archive(old), ErrorCode::unsupported_feature,
               "experimental archive: describe");
    check_code(verify_archive(old), ErrorCode::unsupported_feature, "experimental archive: verify");
    check_code(extract_archive(old, work / "experimental-out"), ErrorCode::unsupported_feature,
               "experimental archive: extract");
    check(!fs::exists(work / "experimental-out"), "experimental archive: nothing extracted");
    const auto level = damaged("level.sarc", [](std::vector<char> &b) { b[16] = 3; });
    check_code(verify_archive(level), ErrorCode::malformed_archive,
               "a changed header fails the trailer's header checksum");
    const auto not_ours = damaged("magic.sarc", [](std::vector<char> &b) { b[0] = 'X'; });
    check_code(verify_archive(not_ours), ErrorCode::malformed_archive, "other magic refused");
    check_code(verify_archive(work / "missing.sarc"), ErrorCode::io_error, "missing archive");

    // The in-memory reader (fuzz target) sees what the file reader sees.
    const std::vector<std::byte> image(reinterpret_cast<const std::byte *>(before.data()),
                                       reinterpret_cast<const std::byte *>(before.data()) +
                                           before.size());
    auto in_memory = solid::open_archive_bytes(image);
    check(in_memory && in_memory->index.entries.size() == 5 &&
              solid::visit_files(*in_memory,
                                 [](const solid::Entry &, std::span<const std::byte>,
                                    solid::Piece) { return std::expected<void, seedarc::Error>{}; },
                                 {})
                  .has_value(),
          "in-memory reader");
    check_code(solid::open_archive_bytes(std::span{image}.first(image.size() - 1)),
               ErrorCode::malformed_archive, "in-memory truncation refused");

    extract_tests(work, tree, a1, frame_hit);
}

namespace {
std::uint32_t crc_of(const std::vector<char> &bytes) {
    return crc32c(std::as_bytes(std::span{bytes}));
}

// Other bytes of the same size and CRC32C: the first byte changed, and bits of the last four
// bytes flipped to cancel it (a CRC over inputs of one length is affine in the input bits).
std::vector<char> crc_twin(const std::vector<char> &p) {
    const auto base = crc_of(p);
    const auto delta = [&](std::size_t byte, unsigned bit) {
        auto q = p;
        q[byte] = static_cast<char>(q[byte] ^ (1 << bit));
        return crc_of(q) ^ base;
    };
    std::uint32_t basis[32] = {}, combo[32] = {};
    for (unsigned k = 0; k < 32; ++k) {
        auto v = delta(p.size() - 4 + k / 8, k % 8);
        std::uint32_t c = 1U << k;
        for (int b = 31; b >= 0 && v != 0; --b) {
            if (((v >> b) & 1U) == 0) {
                continue;
            }
            if (basis[b] == 0) {
                basis[b] = v;
                combo[b] = c;
                break;
            }
            v ^= basis[b];
            c ^= combo[b];
        }
    }
    auto target = delta(0, 0);
    std::uint32_t flips = 0;
    for (int b = 31; b >= 0; --b) {
        if (((target >> b) & 1U) != 0 && basis[b] != 0) {
            target ^= basis[b];
            flips ^= combo[b];
        }
    }
    auto q = p;
    q[0] = static_cast<char>(q[0] ^ 1);
    for (unsigned k = 0; k < 32; ++k) {
        if (((flips >> k) & 1U) != 0) {
            const auto at = p.size() - 4 + k / 8;
            q[at] = static_cast<char>(q[at] ^ (1 << (k % 8)));
        }
    }
    return q;
}
} // namespace

// ADR-0008 dedup (P5 settles it per class of equal size and CRC32C, in parallel): copies become
// aliases of the first copy, files that only share the size or even the CRC32C do not, empty
// files never do, and none of it depends on the number of threads.
void dedup_tests(const fs::path &work) {
    const auto tree = work / "dedup";
    const auto x = text("repeated line ", 400);
    const auto p = noise(3000, 7);
    const auto q = crc_twin(p);
    check(q.size() == p.size() && q != p && crc_of(q) == crc_of(p), "a CRC32C twin is built");
    auto s2 = noise(3000, 8);
    write_all(tree / "a" / "one.txt", x);
    write_all(tree / "b" / "two.txt", x);
    write_all(tree / "c" / "three.txt", x);
    write_all(tree / "d" / "p", p);
    write_all(tree / "d" / "q", q);
    write_all(tree / "d" / "r", q);
    write_all(tree / "e" / "s1", noise(3000, 9));
    write_all(tree / "e" / "s2", s2);
    write_all(tree / "z" / "empty1", {});
    write_all(tree / "z" / "empty2", {});

    const std::string recipe = "solid/zstd-3/g1-r0/frame-16MiB/dedup";
    const auto a1 = work / "dedup-j1.sarc";
    check(pack_tree(tree, a1, pack_options(recipe, 1u)).has_value(), "dedup pack, one thread");
    check(
        pack_tree(tree, work / "dedup-j4.sarc", pack_options(recipe, 4u)).has_value() &&
            pack_tree(tree, work / "dedup-ja.sarc", pack_options(recipe, std::nullopt)).has_value(),
        "dedup pack, four and automatic threads");
    check(read_all(a1) == read_all(work / "dedup-j4.sarc") &&
              read_all(a1) == read_all(work / "dedup-ja.sarc"),
          "dedup bytes do not depend on the thread count");

    const auto described = describe_archive(a1);
    check(described && described->files == 10 && described->alias_files == 3 &&
              described->alias_bytes == 2 * x.size() + q.size(),
          "three aliases: two copies of one.txt, one of q");
    const auto opened = solid::open_archive(a1);
    check(opened.has_value(), "dedup archive opens");
    if (!opened) {
        return;
    }
    std::map<std::string, const solid::Entry *> by_path;
    for (const auto &e : opened->index.entries) {
        by_path[e.path] = &e;
    }
    const auto place = [&](const std::string &path) {
        const auto *e = by_path.at(path);
        return std::pair{e->frame, e->frame_offset};
    };
    check(place("b/two.txt") == place("a/one.txt") && place("c/three.txt") == place("a/one.txt"),
          "copies point at the first copy");
    check(place("d/r") == place("d/q"), "a copy of the twin points at the twin");
    check(place("d/q") != place("d/p"), "same size and CRC32C but other bytes is no alias");
    check(place("e/s2") != place("e/s1"), "same size, other bytes is no alias");
    check(by_path.at("d/q")->crc == crc_of(q) && by_path.at("e/s2")->crc == crc_of(s2) &&
              by_path.at("a/one.txt")->crc == crc_of(x),
          "entries carry their CRC32C");
    check(verify_archive(a1).has_value(), "dedup archive verifies");
    const auto out = work / "dedup-out";
    check(extract_archive(a1, out).has_value() && snapshot(out) == snapshot(tree),
          "dedup archive extracts to the input");

    // Expansion (research/ideas/expansion-limits.md D2, D3): the declared total counts every copy;
    // extraction reports its plan and refuses past --max-output before creating anything.
    std::uint64_t total = 0;
    for (const auto &entry : snapshot(tree)) {
        total += entry.second.size();
    }
    const auto expanded = describe_archive(a1);
    check(expanded && expanded->alias_bytes > 0 && expanded->expanded_bytes == total,
          "expanded bytes count every copy");
    std::uint64_t planned = 0;
    std::uint64_t planned_archive = 0;
    ExtractOptions options;
    options.on_plan = [&](std::uint64_t output, std::uint64_t archive_bytes) {
        planned = output;
        planned_archive = archive_bytes;
    };
    options.max_output_bytes = total - 1;
    check_code(extract_archive(a1, work / "dedup-capped", std::span<const std::string>{}, options),
               ErrorCode::resource_limit, "more than --max-output refused");
    // The limit is checked before on_plan (review 2026-12-14 R14): a refused plan is not offered.
    check(!fs::exists(work / "dedup-capped") && planned == 0,
          "refused before anything is created, and before on_plan");
    options.max_output_bytes = total;
    check(extract_archive(a1, work / "dedup-exact", std::span<const std::string>{}, options)
                  .has_value() &&
              snapshot(work / "dedup-exact") == snapshot(tree),
          "exactly --max-output is allowed");
    check(planned == total && planned_archive == fs::file_size(a1),
          "the plan names the total and the archive size");
    const std::array<std::string, 1> one_file{"a/one.txt"};
    options.max_output_bytes = std::nullopt;
    check(extract_archive(a1, work / "dedup-one", one_file, options).has_value() &&
              planned == x.size(),
          "a selection plans only its own bytes");
    // A front end refuses the plan by requesting a stop from on_plan (GUI-001): cancelled, and
    // neither the target nor a staging directory is created next to it.
    const auto refuse_parent = work / "plan-refused";
    fs::create_directories(refuse_parent);
    std::stop_source refuse;
    ExtractOptions refusing;
    refusing.on_plan = [&](std::uint64_t, std::uint64_t) { refuse.request_stop(); };
    int reports = 0;
    refusing.on_progress = [&](const Progress &) { ++reports; };
    check_code(extract_archive(a1, refuse_parent / "out", std::span<const std::string>{}, refusing,
                               refuse.get_token()),
               ErrorCode::cancelled, "a stop requested from on_plan cancels");
    check(fs::is_empty(refuse_parent) && reports == 0,
          "a refused plan creates nothing and starts no phase (no staging directory, no decoding)");
    // It returns before touching the file system at all: even a target whose parent does not
    // exist reports the refusal, not the missing parent (the staging directory is never opened).
    std::stop_source refuse_again;
    refusing.on_plan = [&](std::uint64_t, std::uint64_t) { refuse_again.request_stop(); };
    check_code(extract_archive(a1, work / "plan-no-parent" / "out", std::span<const std::string>{},
                               refusing, refuse_again.get_token()),
               ErrorCode::cancelled,
               "a refused plan is reported before the target's parent is opened");

    const auto plain = work / "dedup-off.sarc";
    const bool off =
        pack_tree(tree, plain, pack_options("solid/zstd-3/g1-r0/frame-16MiB", 2u)).has_value();
    const auto off_described = describe_archive(plain);
    check(off && off_described && off_described->alias_files == 0 &&
              verify_archive(plain).has_value(),
          "without dedup every file is stored and verifies");
}

// Reads go through per-thread directory caches (P5) that hold at most 16 levels: a tree deeper
// than that, with files at every level and directories that share only part of their path, packs
// to the same bytes with any thread count and extracts to the input.
void deep_tests(const fs::path &work) {
    const auto tree = work / "deep";
    auto dir = tree;
    for (int level = 0; level < 20; ++level) {
        dir /= "d" + std::to_string(level);
        write_all(dir / "f.txt", text("level " + std::to_string(level) + " ", 20));
        write_all(dir / ("side" + std::to_string(level)) / "g.bin", noise(500, 100 + level));
    }
    const std::string recipe = "solid/zstd-3/g1-r0/frame-16MiB/dedup";
    const auto a1 = work / "deep-j1.sarc";
    const auto packed = pack_tree(tree, a1, pack_options(recipe, 1u));
    check(packed && packed->files == 40, "a tree 21 directories deep (40 files) packs");
    check(pack_tree(tree, work / "deep-j4.sarc", pack_options(recipe, 4u)).has_value() &&
              read_all(a1) == read_all(work / "deep-j4.sarc"),
          "deep tree bytes do not depend on the thread count");
    const auto out = work / "deep-out";
    check(verify_archive(a1).has_value() && extract_archive(a1, out).has_value() &&
              snapshot(out) == snapshot(tree),
          "deep tree round trip");

    // REV-002 4.2 item 9: a path of exactly 64 components is storable, so an empty directory at
    // that depth is read; a file inside it (65 components) is refused.
    namespace in = seedarc::experimental::internal;
    const auto chain_root = work / "d64";
    auto deepest = chain_root;
    for (int level = 0; level < 64; ++level) {
        deepest /= "x";
    }
#ifdef _WIN32
    const auto native = [](const fs::path &p) { return fs::path{L"\\\\?\\" + p.wstring()}; };
#else
    const auto native = [](const fs::path &p) { return p; };
#endif
    fs::create_directories(native(deepest));
    {
        auto opened = in::InputTree::open(chain_root);
        const auto listed = opened ? opened->enumerate(in::InputLimits{}, nullptr, {})
                                   : std::expected<std::vector<in::InputEntry>, seedarc::Error>{
                                         std::unexpected(opened.error())};
        check(listed && listed->size() == 64 && listed->back().components.size() == 64,
              "an empty directory 64 levels deep is read" +
                  (listed ? std::string{} : " (" + listed.error().message + ")"));
    }
    std::ofstream{native(deepest / "f"), std::ios::binary} << "too deep";
    {
        auto opened = in::InputTree::open(chain_root);
        check(opened.has_value(), "open the 65-level tree");
        if (opened) {
            check_code(opened->enumerate(in::InputLimits{}, nullptr, {}), ErrorCode::resource_limit,
                       "a file 65 levels deep is refused");
        }
    }
    std::error_code ignored;
    fs::remove_all(native(chain_root), ignored);

#ifdef _WIN32
    // REV-0101 M1, M2: an archive is a file on a disk. std::filesystem takes a pipe for a regular
    // file, so the handle is asked. Several instances: each look at the pipe uses one up.
    {
        const auto pipe = L"\\\\.\\pipe\\seedarc-test-" + std::to_wstring(GetCurrentProcessId());
        std::vector<HANDLE> servers;
        for (int i = 0; i < 16; ++i) {
            servers.push_back(CreateNamedPipeW(pipe.c_str(), PIPE_ACCESS_DUPLEX,
                                               PIPE_TYPE_BYTE | PIPE_NOWAIT, 16, 4096, 4096, 0,
                                               nullptr));
            check(servers.back() != INVALID_HANDLE_VALUE, "create a pipe");
        }
        for (const auto &path : {fs::path{pipe}, fs::path{L"\\\\.\\NUL"}}) {
            const auto refused = [&](const auto &result, const std::string &what) {
                check(!result && result.error().code == ErrorCode::io_error &&
                          result.error().message.contains("not a regular file"),
                      what + " refuses what is not a file on a disk" +
                          (result ? std::string{} : ": " + result.error().message));
            };
            refused(describe_archive(path), "describe");
            refused(verify_archive(path), "verify");
            refused(detect_foreign_archive(path), "detect");
            refused(list_foreign_archive(path), "list of another program's archive");
        }
        for (const HANDLE server : servers) {
            CloseHandle(server);
        }
    }
    // Review 2026-12-14 R9: device paths are refused before they are opened, and a trailing
    // separator after "\\?\X:" is kept (stripping it named the volume device).
    for (const auto *device : {L"\\\\.\\NUL", L"\\\\.\\pipe\\seedarc-none", L"//./NUL",
                               L"\\\\?\\pipe\\seedarc-none", L"//?/pipe/seedarc-none",
                               L"\\\\?\\NUL", L"\\\\?\\GLOBALROOT\\Device\\Null", L"\\\\?\\C:"}) {
        check_code(in::InputTree::open(fs::path{device}), ErrorCode::unsupported_feature,
                   "a device path is refused");
    }
    {
        // Opened only (the drive is not walked): "\\?\X:\" is the root directory.
        const auto drive = fs::absolute(work).root_name().wstring(); // "X:"
        auto root = in::InputTree::open(fs::path{L"\\\\?\\" + drive + L"\\"});
        check(root && root->is_directory(),
              "\\\\?\\X:\\ opens the drive's root directory" +
                  (root ? std::string{} : " (" + root.error().message + ")"));
        check(root && !root->root_name(), "which has no name to be stored under");
    }
#endif
    // A single-file input that is the excluded object (the archive being written) lists nothing,
    // as in a directory walk.
    const auto lone = work / "lone.bin";
    write_all(lone, text("lone ", 10));
    auto single = in::InputTree::open(lone);
    const auto first = single ? single->enumerate(in::InputLimits{}, nullptr, {})
                              : std::expected<std::vector<in::InputEntry>, seedarc::Error>{
                                    std::unexpected(single.error())};
    check(first && first->size() == 1, "a single-file input lists itself");
    if (first && first->size() == 1) {
        const auto excluded = single->enumerate(in::InputLimits{}, &first->front().id, {});
        check(excluded && excluded->empty(), "a single-file input that is excluded lists nothing");
    }
}

// Inputs by name (2026-12-13): one directory alone is stored as its contents; a single file, or
// each of several inputs, under its own name. The order of the inputs never changes the bytes;
// clashing names are refused before anything is written; append takes the same inputs.
void input_names_tests(const fs::path &work) {
    const auto base = work / "names";
    make_tree(base / "tree");
    write_all(base / "solo.txt", text("solo ", 50));
    fs::create_directories(base / "hollow");
    write_all(base / "other" / "TREE" / "t.txt", text("t", 3));
    const PackOptions one = pack_options("solid/zstd-3/g1-r0/frame-16MiB/dedup", 1u);

    const auto lone = pack_tree(base / "solo.txt", base / "lone.sarc", one);
    check(lone && lone->files == 1 && lone->empty_directories == 0,
          "a single file packs" + (lone ? "" : ": " + lone.error().message));
    const auto lone_out = extract_archive(base / "lone.sarc", base / "lone-out");
    check(lone_out && snapshot(base / "lone-out") ==
                          std::map<std::string, std::vector<char>>{
                              {"solo.txt", read_all(base / "solo.txt")}},
          "a single file extracts under its own name");

    const std::vector<fs::path> mixed{base / "solo.txt", base / "tree", base / "hollow"};
    const std::vector<fs::path> reversed{mixed.rbegin(), mixed.rend()};
    const auto m1 = pack_tree(mixed, base / "m1.sarc", one);
    const auto m2 = pack_tree(reversed, base / "m2.sarc", one);
    check(m1 && m2 && m1->files == 6 && m1->empty_directories == 1,
          "several inputs pack" + (m1 ? "" : ": " + m1.error().message));
    check(m1 && m2 && read_all(base / "m1.sarc") == read_all(base / "m2.sarc"),
          "the order of the inputs does not change the bytes");
    const auto m_out = extract_archive(base / "m1.sarc", base / "m-out");
    check(m_out.has_value(), "several inputs extract");
    if (m_out) {
        check_same_tree(snapshot(base / "m-out" / "tree"), snapshot(base / "tree"),
                        "a named directory extracts below its name");
        check(read_all(base / "m-out" / "solo.txt") == read_all(base / "solo.txt") &&
                  fs::is_directory(base / "m-out" / "hollow") &&
                  fs::is_empty(base / "m-out" / "hollow"),
              "a named file and an empty directory extract as given");
    }

    const std::vector<fs::path> twice{base / "solo.txt", base / "solo.txt"};
    check_code(pack_tree(twice, base / "twice.sarc", one), ErrorCode::invalid_argument,
               "an input given twice is refused");
    const std::vector<fs::path> cased{base / "tree", base / "other" / "TREE"};
    check_code(pack_tree(cased, base / "cased.sarc", one), ErrorCode::invalid_argument,
               "inputs whose names differ only in case are refused");
    check_code(pack_tree(std::span<const fs::path>{}, base / "none.sarc", one),
               ErrorCode::invalid_argument, "no input is refused");

    const std::vector<fs::path> more{base / "other", base / "hollow"};
    const auto appended = append_tree(base / "lone.sarc", more, base / "lone-2.sarc", one);
    check(appended && appended->added.files == 1 && appended->added.empty_directories == 1,
          "append takes several inputs" + (appended ? "" : ": " + appended.error().message));
    const std::vector<fs::path> again{base / "solo.txt"};
    check_code(append_tree(base / "lone.sarc", again, base / "lone-3.sarc", one),
               ErrorCode::output_conflict, "append refuses a named input the archive holds");

    // Below a folder of the archive (ADR-0025).
    PackOptions below = one;
    below.into = "new/place";
    const auto placed = append_tree(base / "m1.sarc", mixed, base / "into.sarc", below);
    check(placed && placed->added.files == 6,
          "append below a folder" + (placed ? "" : ": " + placed.error().message));
    const auto placed_out = extract_archive(base / "into.sarc", base / "into-out");
    check(placed_out.has_value(), "it extracts");
    if (placed_out) {
        check(snapshot(base / "into-out" / "new" / "place") == snapshot(base / "m-out") &&
                  fs::is_empty(base / "into-out" / "new" / "place" / "hollow"),
              "the same tree below the folder");
        check(read_all(base / "into-out" / "solo.txt") == read_all(base / "solo.txt"),
              "what was there stays");
    }
    const auto packed_below = pack_tree(base / "tree", base / "into-pack.sarc", below);
    const auto packed_out = extract_archive(base / "into-pack.sarc", base / "into-pack-out");
    check(packed_below && packed_out, "pack below a folder");
    if (packed_out) {
        check_same_tree(snapshot(base / "into-pack-out" / "new" / "place"), snapshot(base / "tree"),
                        "a tree packed below a folder");
    }
    check_code(append_tree(base / "into.sarc", mixed, base / "into-no.sarc", below),
               ErrorCode::output_conflict, "the same files below the same folder are refused");
    below.into = "solo.txt";
    check_code(append_tree(base / "m1.sarc", again, base / "into-no.sarc", below),
               ErrorCode::output_conflict, "a file is no folder");
    for (const auto *bad : {"..", "a/../b", "/a", "a/", "a//b", "C:/x", "a\\b", "nul"}) {
        below.into = bad;
        check_code(append_tree(base / "m1.sarc", again, base / "into-no.sarc", below),
                   ErrorCode::invalid_argument, std::string{"not a folder path: "} + bad);
        check_code(pack_tree(again, base / "into-no.sarc", below), ErrorCode::invalid_argument,
                   std::string{"not a folder path to pack below: "} + bad);
    }
    below.into = "x";
    check_code(consolidate_archive(base / "into.sarc", base / "into-no.sarc", below),
               ErrorCode::invalid_argument, "consolidate takes no folder");
    check(!fs::exists(base / "into-no.sarc"), "refused: no output");

    for (const auto *name : {"twice.sarc", "cased.sarc", "none.sarc", "lone-3.sarc"}) {
        check(!fs::exists(base / name), std::string{"no output: "} + name);
    }
    check(!leftovers(base), "no temporaries left behind");
}

// A single-file input opened twice: each InputFile has its own read position (REV-002 3.1
// item 1; on Windows a duplicated handle shared the offset, so reading one moved the other).
void input_file_tests(const fs::path &work) {
    namespace in = seedarc::experimental::internal;
    const auto file = work / "single.bin";
    const auto bytes = noise(64 * 1024, 7);
    write_all(file, bytes);
    auto tree = in::InputTree::open(file);
    check(tree.has_value(), "single-file input opens");
    if (!tree) {
        return;
    }
    const auto entries = tree->enumerate(in::InputLimits{}, nullptr, {});
    check(entries && entries->size() == 1 && !entries->front().directory,
          "single-file input lists one file");
    if (!entries || entries->size() != 1) {
        return;
    }
    auto first = tree->open_file(entries->front());
    auto second = tree->open_file(entries->front());
    check(first && second, "single-file input opens twice");
    if (!first || !second) {
        return;
    }
    std::vector<std::byte> head(1000);
    const auto read_head = first->read(head);
    check(read_head && *read_head == head.size(), "first reader takes 1000 bytes");
    std::vector<std::byte> all(bytes.size() + 1);
    std::size_t got = 0;
    for (;;) {
        const auto n = second->read(std::span{all}.subspan(got));
        if (!n || *n == 0) {
            check(n.has_value(), "second reader reads");
            break;
        }
        got += *n;
    }
    const auto same = got == bytes.size() &&
                      std::ranges::equal(std::span{all}.first(got), bytes, [](std::byte a, char b) {
                          return std::to_integer<unsigned char>(a) == static_cast<unsigned char>(b);
                      });
    check(same, "second reader starts at 0 and reads the whole file");
    check(second->confirm_unchanged().has_value(), "second reader ends at the enumerated size");

    // Review 2026-12-14 R27: links on the input side are refused, inside a tree and as the input
    // itself, and so are pack and append with them; nothing is written.
    const auto options = pack_options("solid/zstd-1/g1-r0/frame-16MiB", 1u);
    const auto refused_input = [&](const fs::path &input, const std::string &what) {
        const auto out = work / "linked.sarc";
        check_code(pack_tree(input, out, options), ErrorCode::unsupported_feature, what);
        check(!fs::exists(out) && !leftovers(work), what + ": nothing written");
    };
    const auto outside = work / "outside";
    write_all(outside / "secret", text("outside ", 4));
#ifdef _WIN32
    {
        const auto linked = work / "junction-tree";
        write_all(linked / "plain", text("p", 3));
        fs::create_directory(linked / "jump");
        check(seedarc_test::set_junction(linked / "jump", outside),
              "create a junction in the input");
        refused_input(linked, "a junction inside the input");
        refused_input(linked / "jump", "a junction as the input");
        fs::remove(linked / "jump"); // removes the junction, not its target
        fs::remove_all(linked);
    }
#else
    {
        const auto linked = work / "symlink-tree";
        write_all(linked / "plain", text("p", 3));
        fs::create_directory_symlink(outside, linked / "jump");
        refused_input(linked, "a directory symlink inside the input");
        refused_input(linked / "jump", "a directory symlink as the input");
        fs::remove(linked / "jump");
        fs::create_symlink(outside / "missing", linked / "dangling");
        refused_input(linked, "a dangling symlink inside the input");
        fs::remove(linked / "dangling");
        check(::mkfifo((linked / "fifo").c_str(), 0600) == 0, "create a FIFO in the input");
        refused_input(linked, "a FIFO inside the input");
        refused_input(linked / "fifo", "a FIFO as the input");
        fs::remove(linked / "fifo");
        // append: the archive is fine, the new input holds a link.
        check(pack_tree(linked, work / "base.sarc", options).has_value(), "pack the plain tree");
        const auto more = work / "more";
        write_all(more / "x", text("x", 3));
        fs::create_directory_symlink(outside, more / "jump");
        check_code(append_tree(work / "base.sarc", more, work / "base-2.sarc", options),
                   ErrorCode::unsupported_feature, "append with a symlink in the input");
        check(!fs::exists(work / "base-2.sarc") && !leftovers(work), "append: nothing written");
        fs::remove(more / "jump");
        for (const auto *name : {"symlink-tree", "more", "base.sarc"}) {
            fs::remove_all(work / name);
        }
    }
#endif
    fs::remove_all(outside);

    // A file that changes size after the listing, before its frame is read: refused, nothing
    // written. One thread, so frame 1 is read only after frame 0 is reported.
    {
        const auto changing = work / "changing";
        write_all(changing / "a", blocks((16u << 20) + 4096, 41)); // fills frame 0, spills into 1
        write_all(changing / "z", text("late ", 100));
        auto watched = options;
        bool changed = false;
        watched.on_progress = [&](const Progress &p) {
            if (p.phase == ProgressPhase::encoding && p.done != 0 && !changed) {
                changed = true;
                std::ofstream{changing / "z", std::ios::binary | std::ios::app} << "more";
            }
        };
        const auto packed = pack_tree(changing, work / "changing.sarc", watched);
        check(changed, "the file was changed during the pack");
        check(!packed && packed.error().code == ErrorCode::io_error &&
                  packed.error().message.find("changed") != std::string::npos,
              "a file changed after the listing is refused" +
                  (packed ? std::string{} : ": " + packed.error().message));
        check(!fs::exists(work / "changing.sarc") && !leftovers(work), "and nothing is written");
        fs::remove_all(changing);
    }
}

// GUI-001: progress reports. Phases in order, each from 0 and (when complete) ending at its total;
// done never falls or passes the total; a callback changes no bytes; one that throws stops the
// reports and nothing else.
namespace {
struct Recorded {
    std::vector<Progress> calls;
    ProgressCallback callback() {
        return [this](const Progress &p) { calls.push_back(p); };
    }
};
bool well_formed(const std::vector<Progress> &calls, std::initializer_list<ProgressPhase> phases) {
    auto expected = phases.begin();
    for (std::size_t i = 0; i < calls.size(); ++i) {
        const auto &c = calls[i];
        const bool first = i == 0 || calls[i - 1].phase != c.phase;
        if (first) {
            while (expected != phases.end() && *expected != c.phase) {
                ++expected;
            }
            if (expected == phases.end() || c.done != 0) {
                return false; // out of order, repeated, or not starting at 0
            }
            ++expected;
        } else if (c.done < calls[i - 1].done || c.total != calls[i - 1].total ||
                   c.files_done < calls[i - 1].files_done ||
                   c.files_total != calls[i - 1].files_total) {
            return false;
        }
        if ((c.total != 0 && c.done > c.total) ||
            (c.files_total != 0 && c.files_done > c.files_total)) {
            return false;
        }
    }
    return expected == phases.end();
}
// The last report of `phase`, or a default one when there is none.
Progress last_of(const std::vector<Progress> &calls, ProgressPhase phase) {
    Progress out;
    out.phase = phase;
    out.total = UINT64_MAX;
    for (const auto &c : calls) {
        if (c.phase == phase) {
            out = c;
        }
    }
    return out;
}
} // namespace

void progress_tests(const fs::path &work) {
    const auto tree = work / "progress-tree";
    fs::create_directories(tree / "sub");
    write_all(tree / "a.bin", blocks(12u << 20, 3));
    write_all(tree / "sub" / "b.bin", blocks(8u << 20, 4));
    write_all(tree / "sub" / "c.txt", text("progress ", 1000));
    const std::uint64_t input = (12u << 20) + (8u << 20) + fs::file_size(tree / "sub" / "c.txt");
    const std::string recipe = "solid/zstd-3/g3-r0/frame-16MiB/dedup";

    PackOptions plain = pack_options(recipe, 2u);
    PackOptions reported = plain;
    Recorded pack;
    reported.on_progress = pack.callback();
    const auto quiet = pack_tree(tree, work / "progress-quiet.sarc", plain);
    const auto loud = pack_tree(tree, work / "progress.sarc", reported);
    check(quiet && loud, "pack with and without a progress callback");
    if (!quiet || !loud) {
        return;
    }
    check(read_all(work / "progress-quiet.sarc") == read_all(work / "progress.sarc"),
          "a progress callback does not change the archive");
    check(well_formed(pack.calls,
                      {ProgressPhase::preparing, ProgressPhase::encoding, ProgressPhase::checking}),
          "pack: phases in order, each from 0, done never falling");
    const auto encoded = last_of(pack.calls, ProgressPhase::encoding);
    check(encoded.total == input && encoded.done == input,
          "pack: encoding ends at the input bytes");
    const auto written = last_of(pack.calls, ProgressPhase::checking);
    check(written.total == loud->archive_bytes && written.done == written.total,
          "pack: checking ends at the archive bytes");
    const auto encoding_calls = std::ranges::count_if(
        pack.calls, [](const Progress &p) { return p.phase == ProgressPhase::encoding; });
    // Two frames, each reported once written, plus the start and the end.
    check(encoding_calls >= 3 && pack.calls.size() < 20, "pack: a few reports, not one per byte");

    Recorded verify;
    VerifyOptions vo;
    vo.jobs = 2;
    vo.on_progress = verify.callback();
    const auto verified = verify_archive(work / "progress.sarc", vo);
    check(verified.has_value(), "verify with a progress callback");
    check(well_formed(verify.calls, {ProgressPhase::decoding}), "verify: one phase from 0");
    const auto decoded = last_of(verify.calls, ProgressPhase::decoding);
    check(verified && decoded.total == input && decoded.done == input,
          "verify: decoding ends at the expanded bytes");

    Recorded extract;
    ExtractOptions eo;
    eo.decode_jobs = 2;
    eo.write_jobs = 2;
    eo.on_progress = extract.callback();
    const auto out = work / "progress-out";
    const auto extracted = extract_archive(work / "progress.sarc", out, {}, eo);
    check(extracted.has_value(), "extract with a progress callback");
    check(well_formed(extract.calls, {ProgressPhase::decoding, ProgressPhase::checking}),
          "extract: decoding then checking, each from 0");
    check(last_of(extract.calls, ProgressPhase::decoding).done == input &&
              last_of(extract.calls, ProgressPhase::checking).done == input &&
              last_of(extract.calls, ProgressPhase::checking).total == input,
          "extract: both phases end at the output bytes");
    check_same_tree(snapshot(out), snapshot(tree), "extract with progress");

    // One LZMA2 frame for everything: reports from inside it, with the file at that place, both
    // ways; the repeated file counts, and a stop does not wait for the end of the frame.
    {
        const auto one = work / "progress-one";
        fs::create_directories(one);
        write_all(one / "a.bin", blocks(9u << 20, 11));
        write_all(one / "b.bin", blocks(9u << 20, 12));
        write_all(one / "c.bin", blocks(9u << 20, 12)); // the same as b.bin
        struct Seen {
            std::vector<Progress> calls;
            std::set<std::string> names;
            std::size_t inside = 0; // reports between the start and the end of `phase`
            bool sane = true;
            ProgressCallback callback(ProgressPhase phase) {
                return [this, phase](const Progress &p) {
                    calls.push_back(p);
                    calls.back().files = {}; // valid only during the call
                    for (const auto &f : p.files) {
                        names.insert(f.path);
                        sane = sane && f.done <= f.size;
                    }
                    inside += p.phase == phase && p.done != 0 && p.done != p.total ? 1U : 0U;
                };
            }
        };
        const auto two = std::set<std::string>{"a.bin", "b.bin"};
        PackOptions whole = pack_options("solid/lzma2-5-sdk/g1-r0/frame-whole/dedup", 1u);
        const auto silent = pack_tree(one, work / "progress-one-quiet.sarc", whole);
        Seen packing;
        whole.on_progress = packing.callback(ProgressPhase::encoding);
        const auto packed = pack_tree(one, work / "progress-one.sarc", whole);
        check(silent && packed && packed->frames == 1, "one frame packed");
        check(read_all(work / "progress-one-quiet.sarc") == read_all(work / "progress-one.sarc"),
              "reports from inside a frame do not change it");
        const auto end = last_of(packing.calls, ProgressPhase::encoding);
        check(well_formed(packing.calls, {ProgressPhase::preparing, ProgressPhase::encoding,
                                          ProgressPhase::checking}) &&
                  packing.inside >= 4 && packing.sane && packing.names == two,
              "pack: reports from inside the only frame, with its files");
        check(end.total == (18u << 20) && end.done == end.total && end.files_total == 3 &&
                  end.files_done == 3,
              "pack: every file counted, the repeated one included");

        Seen unpacking;
        ExtractOptions wo;
        wo.on_progress = unpacking.callback(ProgressPhase::decoding);
        const auto unpacked =
            extract_archive(work / "progress-one.sarc", work / "progress-one-out", {}, wo);
        const auto decoded_one = last_of(unpacking.calls, ProgressPhase::decoding);
        check(
            unpacked &&
                well_formed(unpacking.calls, {ProgressPhase::decoding, ProgressPhase::checking}) &&
                unpacking.inside >= 4 && unpacking.sane && decoded_one.files_done == 3 &&
                last_of(unpacking.calls, ProgressPhase::checking).files_done == 3,
            "extract: reports from inside the only frame");
        Seen picking;
        wo.on_progress = picking.callback(ProgressPhase::decoding);
        const std::vector<std::string> just_a{"a.bin"};
        check(extract_archive(work / "progress-one.sarc", work / "progress-one-a", just_a, wo) &&
                  picking.names == std::set<std::string>{"a.bin"} &&
                  last_of(picking.calls, ProgressPhase::decoding).files_total == 1 &&
                  last_of(picking.calls, ProgressPhase::decoding).done == (9u << 20),
              "partial extract: only the files asked for are named and counted");

        std::stop_source inside;
        std::uint64_t reached = 0;
        whole.on_progress = [&](const Progress &p) {
            if (p.phase == ProgressPhase::encoding && p.done != 0) {
                reached = p.done;
                inside.request_stop();
            }
        };
        check_code(pack_tree(one, work / "progress-one-stop.sarc", whole, inside.get_token()),
                   ErrorCode::cancelled, "cancelled inside a frame");
        check(reached != 0 && reached < (12u << 20) && !leftovers(work),
              "and not only at its end, with nothing left");
        for (const auto *name : {"progress-one", "progress-one-out", "progress-one-a"}) {
            fs::remove_all(work / name);
        }
        fs::remove(work / "progress-one.sarc");
        fs::remove(work / "progress-one-quiet.sarc");
    }

    // A file over several frames, encoded by several threads: one file, its bytes added up.
    {
        const auto split = work / "progress-split";
        fs::create_directories(split);
        write_all(split / "big.bin", blocks(40u << 20, 13));
        PackOptions po2 = pack_options("solid/lzma2-5-sdk/g1-r0/frame-16MiB/dedup", 3u);
        std::uint64_t furthest = 0;
        bool alone = true;
        Recorded calls;
        po2.on_progress = [&](const Progress &p) {
            calls.calls.push_back(p);
            calls.calls.back().files = {};
            alone = alone && p.files.size() <= 1;
            for (const auto &f : p.files) {
                alone = alone && f.path == "big.bin" && f.size == (40u << 20);
                furthest = std::max(furthest, f.done);
            }
        };
        check(pack_tree(split, work / "progress-split.sarc", po2).has_value() && alone &&
                  furthest > (16u << 20) &&
                  last_of(calls.calls, ProgressPhase::encoding).files_done == 1,
              "a split file is one file in hand");
        check(well_formed(calls.calls, {ProgressPhase::preparing, ProgressPhase::encoding,
                                        ProgressPhase::checking}),
              "a split file: done never falls");
        ExtractOptions so;
        so.decode_jobs = 3;
        Recorded back;
        so.on_progress = back.callback();
        check(extract_archive(work / "progress-split.sarc", work / "progress-split-out", {}, so) &&
                  well_formed(back.calls, {ProgressPhase::decoding, ProgressPhase::checking}) &&
                  last_of(back.calls, ProgressPhase::decoding).files_done == 1,
              "a split file extracted by several threads");
        fs::remove_all(split);
        fs::remove_all(work / "progress-split-out");
        fs::remove(work / "progress-split.sarc");
    }

    // One thread, one file over three frames: the total never runs ahead of the file itself.
    {
        const auto split = work / "progress-honest";
        fs::create_directories(split);
        write_all(split / "big.bin", blocks(40u << 20, 14));
        PackOptions one = pack_options("solid/lzma2-5-sdk/g1-r0/frame-16MiB/dedup", 1u);
        bool honest = true;
        std::size_t compared = 0;
        const auto watch = [&](ProgressPhase phase) {
            return [&, phase](const Progress &p) {
                if (p.phase == phase && p.files.size() == 1) {
                    ++compared;
                    honest = honest && p.done <= p.files[0].done;
                }
            };
        };
        one.on_progress = watch(ProgressPhase::encoding);
        check(pack_tree(split, work / "progress-honest.sarc", one).has_value() && honest &&
                  compared > 5,
              "pack: no frame counts twice");
        compared = 0;
        ExtractOptions back;
        back.on_progress = watch(ProgressPhase::decoding);
        check(extract_archive(work / "progress-honest.sarc", work / "progress-honest-out", {},
                              back) &&
                  honest && compared > 5,
              "extract: no frame counts twice");
        fs::remove_all(split);
        fs::remove_all(work / "progress-honest-out");
        fs::remove(work / "progress-honest.sarc");
    }

    // Only the selected files count.
    Recorded part;
    ExtractOptions po;
    po.on_progress = part.callback();
    const std::vector<std::string> just_c{"sub/c.txt"};
    const auto partial =
        extract_archive(work / "progress.sarc", work / "progress-part", just_c, po);
    const auto c_bytes = fs::file_size(tree / "sub" / "c.txt");
    check(partial && last_of(part.calls, ProgressPhase::checking).total == c_bytes &&
              last_of(part.calls, ProgressPhase::decoding).done == c_bytes,
          "partial extract: totals are the selected bytes");

    // A callback that throws: the operation goes on and reports nothing more.
    std::size_t thrown = 0;
    PackOptions throwing = plain;
    throwing.on_progress = [&thrown](const Progress &) {
        ++thrown;
        throw std::runtime_error("callback failure");
    };
    const auto despite = pack_tree(tree, work / "progress-throw.sarc", throwing);
    check(despite && thrown == 1 &&
              read_all(work / "progress-throw.sarc") == read_all(work / "progress-quiet.sarc"),
          "a throwing callback is called once and changes nothing");
    VerifyOptions tv;
    tv.on_progress = throwing.on_progress;
    thrown = 0;
    check(verify_archive(work / "progress.sarc", tv).has_value() && thrown == 1,
          "verify goes on past a throwing callback");

    // Cancelling from the callback goes through the stop_token: cleanup as for any cancel.
    std::stop_source source;
    PackOptions cancelling = plain;
    cancelling.on_progress = [&source](const Progress &p) {
        if (p.phase == ProgressPhase::encoding && p.done != 0) {
            source.request_stop();
        }
    };
    const auto cancelled =
        pack_tree(tree, work / "progress-cancel.sarc", cancelling, source.get_token());
    check_code(cancelled, ErrorCode::cancelled, "cancel from a progress callback");
    check(!fs::exists(work / "progress-cancel.sarc") && !leftovers(work),
          "a cancel from the callback leaves nothing");

    std::error_code ignored;
    for (const auto *name : {"progress-tree", "progress-out", "progress-part", "progress.sarc",
                             "progress-quiet.sarc", "progress-throw.sarc"}) {
        fs::remove_all(work / name, ignored);
    }
}
} // namespace solid_test
#endif