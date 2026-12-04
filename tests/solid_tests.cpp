// SPDX-License-Identifier: GPL-3.0-or-later
// Solid recipe archives (port plan P2 / P3): recipe text and Seed, tiers, grouping, the worker
// choice, and pack / describe / verify / extract on real directories with round trips, refusals
// and damage; dedup with copies, size-only and CRC32C-only matches (P5); the in-memory reader of
// the fuzz target. Byte identity with the research tool is
// research.core_identity (research/tools).
#include "seedarc/archive.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/decode.hpp"
#include "solid/encode.hpp"
#include "solid/recipe.hpp"
#include "test_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

using seedarc::ErrorCode;
using namespace seedarc::experimental;
namespace fs = std::filesystem;

namespace {
int failures = 0;

void check(bool condition, const std::string &description) {
    if (!condition) {
        std::cerr << "FAIL: " << description << '\n';
        ++failures;
    }
}

template <class T>
void check_code(const std::expected<T, seedarc::Error> &result, ErrorCode code,
                const std::string &description) {
    if (result || result.error().code != code) {
        std::cerr << "FAIL: " << description << " (got "
                  << (result ? std::string{"success"} : result.error().message) << ")\n";
        ++failures;
    }
}

fs::path u8path(std::string_view utf8) { return fs::path{std::u8string{utf8.begin(), utf8.end()}}; }

std::vector<char> read_all(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

void write_all(const fs::path &path, const std::vector<char> &bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::vector<char> text(std::string_view line, std::size_t times) {
    std::vector<char> out;
    for (std::size_t i = 0; i < times; ++i) {
        const auto n = std::to_string(i);
        out.insert(out.end(), line.begin(), line.end());
        out.insert(out.end(), n.begin(), n.end());
        out.push_back('\n');
    }
    return out;
}

std::vector<char> noise(std::size_t size, std::uint64_t seed) {
    std::vector<char> out(size);
    for (auto &c : out) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        c = static_cast<char>(seed >> 56);
    }
    return out;
}

void recipe_tests() {
    using namespace seedarc::experimental::solid;
    for (const auto *t : {"solid/zstd-9/g1-r0/frame-whole", "solid/zstd-19/g8-r3/frame-256MiB/dedup",
                          "solid/lzma2-0/g2-r2/frame-16MiB", "solid/lzma2-0e-sdk/g1-r0/frame-whole",
                          "solid/lzma2-9e-dict1024MiB-sdk/g4-r1/frame-64MiB/dedup",
                          "solid/lzma2-6-dict128MiB/g1-r0/frame-32MiB"}) {
        const auto r = parse_recipe(t);
        check(r && recipe_text(*r) == t, std::string{"recipe round trip: "} + t);
        check(r && decode_seed(encode_seed(*r)) == r, std::string{"Seed round trip: "} + t);
        check(r && parse_recipe(seed_text(encode_seed(*r))) == r, std::string{"0x form: "} + t);
    }
    const auto zstd9 = parse_recipe("solid/zstd-9/g1-r0/frame-whole");
    check(zstd9 && encode_seed(*zstd9) == 0x2400, "Seed of zstd-9 whole is 9 << 10");
    check(seed_text(0) == "0x0" && seed_text(0x2400) == "0x2400", "Seed text");
    const auto sdk = parse_recipe("solid/lzma2-1-dict128MiB-sdk/g1-r0/frame-whole");
    check(sdk && ((encode_seed(*sdk) >> 20) & 3) == 1, "-sdk sets encoder code 1");
    for (const auto *bad :
         {"solid/lzma2-9-SDK/g1-r0/frame-whole", "solid/lzma2-9-sdk-sdk/g1-r0/frame-whole",
          "solid/lzma2-9sdk/g1-r0/frame-whole", "solid/lzma2-9-sdk-dict128MiB/g1-r0/frame-whole",
          "solid/lzma2-9-sdke/g1-r0/frame-whole", "solid/lzma2-9/g1-r0/frame-whole-sdk",
          "solid/lzma2-9/g1-r0/frame-whole/sdk", "solid/zstd-9-sdk/g1-r0/frame-whole",
          "solid/lzma2-0-sdk/g1-r0/frame-whole", "solid/lzma2-sdk/g1-r0/frame-whole",
          "solid/zstd-09/g1-r0/frame-whole", "solid/zstd-9/g1-r1/frame-whole",
          "solid/zstd-9/g9-r0/frame-whole", "solid/zstd-20/g1-r0/frame-whole",
          "solid/zstd-9e/g1-r0/frame-whole", "solid/zstd-9-dict128MiB/g1-r0/frame-whole",
          "solid/zstd-9/g1-r0/frame-1GiB", "solid/zstd-9/g1-r0/frame-1024MiB",
          "solid/zstd-9/g1-r0/frame-32MiB/dedup/dedup", "solid/zstd-9/g2-r4/frame-whole",
          " solid/zstd-9/g1-r0/frame-whole", "", "0x", "0X2400", "0xA400", "0x123456789",
          "0x400000"}) {
        check(!parse_recipe(bad), std::string{"recipe refused: "} + bad);
    }
    check(!decode_seed(0x2400 | (1U << 22)), "Seed bit 22 refused");
    check(!decode_seed(0x2400 | (2U << 20)), "encoder code 2 refused");
}

void tier_tests() {
    const std::vector<std::pair<std::string_view, std::string_view>> want{
        {"smallest", "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup"},
        {"smaller", "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup"},
        {"medium", "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup"},
        {"faster", "solid/zstd-17/g1-r0/frame-32MiB/dedup"},
        {"fastest", "solid/zstd-3/g1-r0/frame-32MiB/dedup"}};
    const auto table = tiers();
    check(table.size() == want.size(), "five tiers");
    for (std::size_t i = 0; i < std::min(table.size(), want.size()); ++i) {
        check(table[i].name == want[i].first && table[i].recipe == want[i].second,
              "tier " + std::string{want[i].first} + " recipe");
        check(solid::parse_recipe(table[i].recipe).has_value(), "tier recipe parses");
        const auto found = find_tier(want[i].first);
        check(found && found->recipe == want[i].second, "find_tier finds " + std::string{want[i].first});
    }
    check(find_tier("smaller") && find_tier("smaller")->memory_budget_percent == 75,
          "smaller uses a 75% budget");
    check(find_tier(default_tier).has_value(), "the default tier exists");
    for (const auto &[old_name, new_name] :
         std::vector<std::pair<std::string, std::string>>{{"small", "smallest"}, {"middle", "smaller"}, {"fast", "medium"}}) {
        const auto r = find_tier(old_name);
        check(!r && r.error().code == ErrorCode::invalid_argument &&
                  r.error().message.find("`" + new_name + "`") != std::string::npos,
              "old tier name " + old_name + " points to " + new_name);
    }
    for (const auto *bad : {"Medium", "", "medium ", "faste"}) {
        check_code(find_tier(bad), ErrorCode::invalid_argument, std::string{"unknown tier: "} + bad);
    }
}

void grouping_tests() {
    using solid::group_key;
    check(group_key(0, "a/b/c", 1) == "a" && group_key(0, "top", 1).empty(), "rule dir1");
    check(group_key(1, "a/b/c", 1) == "a/b" && group_key(1, "a/c", 1) == "a" &&
              group_key(1, "top", 1).empty(),
          "rule dir2");
    check(group_key(2, "a/B.TXT", 1) == "txt" && group_key(2, "a/.hidden", 1).empty() &&
              group_key(2, "x.tar.GZ", 1) == "gz" && group_key(2, "dir.d/name", 1).empty(),
          "rule ext");
    check(group_key(3, "x", 1024) == "s" && group_key(3, "x", 1025) == "m" &&
              group_key(3, "x", 16384) == "m" && group_key(3, "x", 16385) == "l",
          "rule size");
    const auto g = solid::grouping_by_bytes({2, 3}, {{"a", 5}, {"b", 9}, {"c", 9}, {"d", 1}});
    check(g.keys.size() == 2 && g.keys.at("b") == 0 && g.keys.at("c") == 1 && g.other == 2,
          "the k - 1 largest keys, ties by key");
    check(g.of(2, "x.d", 1) == 2 && g.of(2, "y.b", 1) == 0, "other keys go to the last group");
    const auto one = solid::grouping_by_bytes({0, 1}, {{"a", 5}});
    check(one.keys.empty() && one.groups() == 1, "k = 1 names no key");
}

void job_tests() {
    using solid::choose_jobs;
    check(choose_jobs(0, 10, 4, 8).jobs == 1 && choose_jobs(0, 10, 4, 8).limited_by == "memory_over_budget",
          "no budget: one worker");
    check(choose_jobs(25, 10, 4, 8).jobs == 2 && choose_jobs(25, 10, 4, 8).limited_by == "memory",
          "memory bound");
    check(choose_jobs(1000, 10, 4, 3).jobs == 3 && choose_jobs(1000, 10, 4, 3).limited_by == "frames",
          "frame bound");
    check(choose_jobs(1000, 10, 4, 8).jobs == 4 && choose_jobs(1000, 10, 4, 8).limited_by == "cores",
          "core bound");
    check(choose_jobs(1000, 10, 64, 64).jobs == 16 && choose_jobs(1000, 10, 64, 64).limited_by == "cap",
          "cap of 16");
}

void header_tests() {
    const auto h = solid::header();
    const std::vector<unsigned char> want{'S', 'A', 'D', 'X', 'R', '0', '0', '4', 5, 0, 0, 0, 0, 0, 1, 0,
                                          9,   0,   0,   0,   7,   0,   0,   0,   0, 0, 0, 0, 0, 0, 0, 0};
    check(std::ranges::equal(h, want, [](std::byte a, unsigned char b) { return std::to_integer<unsigned char>(a) == b; }),
          "header bytes");
}

// A small tree: duplicates, an empty file, non-ASCII names, incompressible data, three groups.
void make_tree(const fs::path &root) {
    const auto line = text("alpha beta gamma ", 400);
    write_all(root / "a" / "x.txt", line);
    write_all(root / "a" / "dup.txt", line);
    write_all(root / u8path("b/空.bin"), {});
    write_all(root / u8path("b/中文/深.txt"), text("中文 数据 ", 300));
    write_all(root / "c.dat", noise(100 * 1024, 7));
}

#if defined(_WIN32) || defined(__linux__)
// Relative path -> contents of every regular file below root; directories listed with a '/'.
std::map<std::string, std::vector<char>> snapshot(const fs::path &root) {
    std::map<std::string, std::vector<char>> out;
    for (const auto &e : fs::recursive_directory_iterator(root)) {
        const auto u = fs::relative(e.path(), root).generic_u8string();
        std::string name{reinterpret_cast<const char *>(u.data()), u.size()};
        if (e.is_directory()) {
            out[name + "/"];
        } else {
            out[name] = read_all(e.path());
        }
    }
    return out;
}

bool leftovers(const fs::path &dir) {
    for (const auto &e : fs::directory_iterator(dir)) {
        if (e.path().filename().string().starts_with(".seedarc-")) {
            return true;
        }
    }
    return false;
}

void extract_tests(const fs::path &work, const fs::path &tree, const fs::path &archive,
                   const fs::path &frame_hit) {
    const auto out = work / "out";
    const auto got = extract_archive(archive, out);
    check(got.has_value(), "extract" + (got ? "" : ": " + got.error().message));
    if (!got) {
        return;
    }
    // Five files in a, b, b/中文 (the empty directory-free tree of make_tree).
    check(got->files == 5 && got->directories == 3 && got->frames == describe_archive(archive)->frames,
          "extract summary");
    check(snapshot(out) == snapshot(tree), "the extracted tree equals the input");
    check_code(extract_archive(archive, out), ErrorCode::output_conflict, "existing target refused");

    // Failures publish nothing and leave no staging directory.
    check_code(extract_archive(frame_hit, work / "damaged-out"), ErrorCode::integrity_error,
               "a damaged frame stops the extraction");
    std::stop_source stop;
    stop.request_stop();
    check_code(extract_archive(archive, work / "stopped-out", stop.get_token()), ErrorCode::cancelled,
               "cancelled extraction");
    check_code(extract_archive(work / "missing.sarc", work / "missing-out"), ErrorCode::io_error,
               "missing archive");
    fs::create_directories(work / "file-parent");
    write_all(work / "file-parent" / "plain", text("x", 1));
    check(!extract_archive(archive, work / "file-parent" / "plain" / "out").has_value(),
          "a file as the parent is refused");
    for (const auto *name : {"damaged-out", "stopped-out", "missing-out"}) {
        check(!fs::exists(work / name), std::string{"no output: "} + name);
    }
    check(!leftovers(work), "no staging directory left behind");
}

void archive_tests(const fs::path &work) {
    const auto tree = work / "tree";
    make_tree(tree);
    const std::string recipe = "solid/zstd-3/g3-r0/frame-16MiB/dedup";
    PackOptions one{recipe, 1u, std::nullopt, 50};
    const auto a1 = work / "j1.sarc";
    const auto packed = pack_tree(tree, a1, one);
    check(packed.has_value(), "pack with one worker" + (packed ? "" : ": " + packed.error().message));
    if (!packed) {
        return;
    }
    check(packed->files == 5 && packed->recipe == recipe && packed->jobs.workers == 1,
          "pack summary");
    check(packed->archive_bytes == fs::file_size(a1), "summary size is the file size");
    PackOptions two = one;
    two.jobs = 2u;
    PackOptions automatic{recipe, std::nullopt, std::nullopt, 50};
    check(pack_tree(tree, work / "j2.sarc", two).has_value() &&
              pack_tree(tree, work / "ja.sarc", automatic).has_value(),
          "pack with two and automatic workers");
    check(read_all(a1) == read_all(work / "j2.sarc") && read_all(a1) == read_all(work / "ja.sarc"),
          "worker count does not change the bytes");
    const auto seed = solid::parse_recipe(recipe);
    PackOptions by_seed{solid::seed_text(solid::encode_seed(*seed)), 1u, std::nullopt, 50};
    check(pack_tree(tree, work / "seed.sarc", by_seed).has_value() &&
              read_all(a1) == read_all(work / "seed.sarc"),
          "the 0x Seed form writes the same bytes");

    const auto described = describe_archive(a1);
    check(described && described->files == 5 && described->recipe == recipe &&
              described->alias_files == 1 && described->alias_bytes == fs::file_size(tree / "a" / "x.txt") &&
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
    check_code(pack_tree(tree, work / "bad.sarc", bad), ErrorCode::invalid_argument, "bad recipe refused");
    check(!fs::exists(work / "bad.sarc"), "bad recipe leaves no output");
    PackOptions zero = one;
    zero.jobs = 0u;
    check_code(pack_tree(tree, work / "zero.sarc", zero), ErrorCode::invalid_argument, "zero jobs refused");
    fs::create_directories(work / "empty-tree" / "sub");
    check_code(pack_tree(work / "empty-tree", work / "empty.sarc", one), ErrorCode::invalid_argument,
               "a tree without files is refused");
    check_code(pack_tree(tree / "c.dat", work / "file.sarc", one), ErrorCode::invalid_argument,
               "a single file as input is refused");
    std::stop_source stop;
    stop.request_stop();
    check_code(pack_tree(tree, work / "stopped.sarc", one, stop.get_token()), ErrorCode::cancelled,
               "cancelled before it starts");
    for (const auto *name : {"empty.sarc", "file.sarc", "stopped.sarc", "zero.sarc"}) {
        check(!fs::exists(work / name), std::string{"no output: "} + name);
    }

    // Frame limit: a file of exactly the limit fits, one byte more is refused.
    const auto limit_tree = work / "limit";
    write_all(limit_tree / "exact", std::vector<char>(16u << 20, 'z'));
    PackOptions fast{"solid/zstd-1/g1-r0/frame-16MiB", 1u, std::nullopt, 50};
    check(pack_tree(limit_tree, work / "exact.sarc", fast).has_value() &&
              verify_archive(work / "exact.sarc").has_value(),
          "a file of exactly the frame limit");
    write_all(limit_tree / "over", std::vector<char>((16u << 20) + 1, 'z'));
    check_code(pack_tree(limit_tree, work / "over.sarc", fast), ErrorCode::resource_limit,
               "a file above the frame limit is refused");
    check(!fs::exists(work / "over.sarc"), "the refused pack leaves no output");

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
    check_code(verify_archive(frame_hit), ErrorCode::integrity_error, "frame damage found by verify");
    const auto trailer_hit = damaged("trailer.sarc", [](std::vector<char> &b) { b[b.size() - 30] ^= 1; });
    check_code(describe_archive(trailer_hit), ErrorCode::integrity_error, "trailer damage refused");
    const auto cut = damaged("cut.sarc", [](std::vector<char> &b) { b.pop_back(); });
    check_code(describe_archive(cut), ErrorCode::malformed_archive, "truncation refused");
    const auto revision = damaged("rev.sarc", [](std::vector<char> &b) { b[8] = 4; });
    check_code(verify_archive(revision), ErrorCode::unsupported_feature, "another revision refused");
    const auto raw_trailer = damaged("raw.sarc", [](std::vector<char> &b) { b[20] = 3; });
    check_code(verify_archive(raw_trailer), ErrorCode::unsupported_feature, "raw trailer form refused");
    const auto not_ours = damaged("magic.sarc", [](std::vector<char> &b) { b[0] = 'X'; });
    check_code(verify_archive(not_ours), ErrorCode::malformed_archive, "other magic refused");
    check_code(verify_archive(work / "missing.sarc"), ErrorCode::io_error, "missing archive");

    // The in-memory reader (fuzz target) sees what the file reader sees.
    const std::vector<std::byte> image(reinterpret_cast<const std::byte *>(before.data()),
                                       reinterpret_cast<const std::byte *>(before.data()) + before.size());
    auto in_memory = solid::open_archive_bytes(image);
    check(in_memory && in_memory->index.entries.size() == 5 &&
              solid::visit_files(*in_memory, [](const solid::Entry &, std::span<const std::byte>) {
                  return std::expected<void, seedarc::Error>{};
              }, {}).has_value(),
          "in-memory reader");
    check_code(solid::open_archive_bytes(std::span{image}.first(image.size() - 1)),
               ErrorCode::malformed_archive, "in-memory truncation refused");

    extract_tests(work, tree, a1, frame_hit);
}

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
    check(pack_tree(tree, a1, {recipe, 1u, std::nullopt, 50}).has_value(), "dedup pack, one thread");
    check(pack_tree(tree, work / "dedup-j4.sarc", {recipe, 4u, std::nullopt, 50}).has_value() &&
              pack_tree(tree, work / "dedup-ja.sarc", {recipe, std::nullopt, std::nullopt, 50})
                  .has_value(),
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

    const auto plain = work / "dedup-off.sarc";
    const bool off = pack_tree(tree, plain, {"solid/zstd-3/g1-r0/frame-16MiB", 2u, std::nullopt, 50})
                         .has_value();
    const auto off_described = describe_archive(plain);
    check(off && off_described && off_described->alias_files == 0 && verify_archive(plain).has_value(),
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
    const auto packed = pack_tree(tree, a1, {recipe, 1u, std::nullopt, 50});
    check(packed && packed->files == 40, "a tree 21 directories deep (40 files) packs");
    check(pack_tree(tree, work / "deep-j4.sarc", {recipe, 4u, std::nullopt, 50}).has_value() &&
              read_all(a1) == read_all(work / "deep-j4.sarc"),
          "deep tree bytes do not depend on the thread count");
    const auto out = work / "deep-out";
    check(verify_archive(a1).has_value() && extract_archive(a1, out).has_value() &&
              snapshot(out) == snapshot(tree),
          "deep tree round trip");
}
#endif
} // namespace

int main(int argc, char **argv) {
    try {
        recipe_tests();
        tier_tests();
        grouping_tests();
        job_tests();
        header_tests();
#if defined(_WIN32) || defined(__linux__)
        if (argc != 2) {
            std::cerr << "usage: seedarc_solid_tests WORK_DIR\n";
            return 2;
        }
        const auto work = fs::absolute(fs::path{argv[1]}) / ("solid-" + test_fixture::unique_suffix());
        fs::create_directories(work);
        archive_tests(work);
        dedup_tests(work);
        deep_tests(work);
        if (test_fixture::reparse_free(work)) {
            if (const auto ec = test_fixture::remove_tree(work)) {
                std::cerr << "FAIL: cleanup: " << ec.message() << '\n';
                ++failures;
            }
        }
#else
        (void)argc, (void)argv;
#endif
    } catch (const std::exception &e) {
        std::cerr << "FAIL: exception: " << e.what() << '\n';
        return 1;
    }
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "solid archive tests passed\n";
    return 0;
}
