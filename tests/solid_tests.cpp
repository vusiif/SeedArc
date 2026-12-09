// SPDX-License-Identifier: GPL-3.0-or-later
// Solid recipe archives (port plan P2 / P3): recipe text and Seed, tiers, grouping, the worker
// choice, and pack / describe / verify / extract on real directories with round trips, refusals
// and damage; dedup with copies, size-only and CRC32C-only matches (P5); format version 1 (P6):
// split large files, empty directories, modification times, the file-count bound and index
// damage past the trailer checksum; appended generations, selective extraction and consolidation
// (P7); the in-memory reader of the fuzz target. Frame identity with
// the research tool is research.core_identity (research/tools).
#include "seedarc/archive.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/decode.hpp"
#include "solid/encode.hpp"
#include "solid/recipe.hpp"
#include "test_fixture.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using seedarc::ErrorCode;
using namespace seedarc::experimental;
namespace fs = std::filesystem;

namespace {
int failures = 0;

// Member by member: GCC's -Wmissing-field-initializers flags aggregate initialisation that leaves
// out members, designated or not, and PackOptions grows.
PackOptions pack_options(std::string recipe, std::optional<unsigned> jobs) {
    PackOptions options;
    options.recipe = std::move(recipe);
    options.jobs = jobs;
    return options;
}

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

// A file that cannot be opened reads as empty, so the comparison that uses it fails; the line
// below says which file and why, instead of leaving a bare content mismatch.
std::vector<char> read_all(const fs::path &path) {
    errno = 0;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        const int code = errno;
        std::cerr << "NOTE: cannot open " << path.filename().string() << " (errno " << code << ": "
                  << std::generic_category().message(code) << ")\n";
    }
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

// `size` bytes of a repeated 4 KiB noise block, with the block index stamped into each block so
// that no two blocks are equal: large but cheap to compress, so tests of files above the 16 MiB
// frame limit stay fast under sanitizers.
std::vector<char> blocks(std::size_t size, std::uint64_t seed) {
    const auto unit = noise(4096, seed);
    std::vector<char> out(size);
    for (std::size_t at = 0; at < size; at += unit.size()) {
        const auto n = std::min(unit.size(), size - at);
        std::copy_n(unit.begin(), n, out.begin() + static_cast<std::ptrdiff_t>(at));
        const auto block = at / unit.size();
        for (std::size_t k = 0; k < 8 && k < n; ++k) {
            out[at + k] = static_cast<char>(block >> (8 * k));
        }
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
    // Seed mapping revision 4 (ADR-0015): fixed vectors, worked out by hand from the order.
    // zstd-9: codec setting 8; ((8 x 6 + 0) x 2 + 0) x 29 + 0.
    const auto zstd9 = parse_recipe("solid/zstd-9/g1-r0/frame-whole");
    check(zstd9 && encode_seed(*zstd9) == 2784, "Seed of zstd-9 whole");
    // lzma2-9e-sdk: codec setting 19 + 100 + 90 = 209; frame 32 MiB is code 2; dedup.
    const auto medium = parse_recipe("solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup");
    check(medium && encode_seed(*medium) == ((209 * 6 + 2) * 2 + 1) * 29, "Seed of the medium tier");
    // The last plan: k = 8, rule 3 is 1 + 6 x 4 + 3 = 28.
    const auto g8 = parse_recipe("solid/zstd-1/g8-r3/frame-whole");
    check(g8 && encode_seed(*g8) == 28, "Seed of zstd-1 g8-r3 whole");
    check(seed_text(0) == "0x0" && seed_text(0xae0) == "0xae0", "Seed text");
    // Every number below recipe_count is a valid recipe and its own canonical Seed.
    bool dense = true;
    std::set<std::string> texts;
    for (std::uint32_t i = 0; i < recipe_count; ++i) {
        const auto r = decode_seed(i);
        dense = dense && valid_recipe(r) && encode_seed(r) == i && trailer_level(r) >= 1;
        texts.insert(recipe_text(r));
    }
    check(dense && texts.size() == recipe_count, "every number is a distinct valid recipe");
    // ...and they are all the valid recipes: count the whole field space (this also checks the
    // fixed SDK preset list against codec::lzma2_sdk_supports, which valid_recipe asks).
    std::uint32_t valid = 0;
    for (std::uint8_t codec = 0; codec < 4; ++codec) {
        for (std::uint8_t level = 0; level < 32; ++level) {
            for (const bool extreme : {false, true}) {
                for (std::uint8_t dict = 0; dict < 8; ++dict) {
                    for (std::uint8_t encoder = 0; encoder < 4; ++encoder) {
                        const Recipe r{{0, 1}, {0, codec, level, extreme, false, dict, encoder}};
                        valid += valid_recipe(r) ? 1U : 0U;
                    }
                }
            }
        }
    }
    check(valid == codec_setting_count, "the codec settings are exactly the valid ones");
    // Any 32-bit value names the recipe of its value mod recipe_count.
    for (const std::uint32_t v : {recipe_count, recipe_count + 2784, 0xffffffffU, 0x80000000U, 0x400000U}) {
        check(valid_recipe(decode_seed(v)) && decode_seed(v) == decode_seed(v % recipe_count) &&
                  !canonical_seed(v) && encode_seed(decode_seed(v)) == v % recipe_count,
              "Seed " + seed_text(v) + " means its value mod recipe_count");
    }
    static_assert(canonical_seed(recipe_count - 1) && !canonical_seed(recipe_count), "canonical bound");
    check(parse_recipe("0xffffffff") == decode_seed(0xffffffffU) &&
              parse_recipe("0x0000ae0") == zstd9 && parse_seed_text("0x400000") == 0x400000U,
          "every 0x value parses");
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
          "0x-1", "0x 1", "x2400", "2400"}) {
        check(!parse_recipe(bad), std::string{"recipe refused: "} + bad);
    }
}

void tier_tests() {
    const std::vector<std::pair<std::string_view, std::string_view>> want{
        {"smallest", "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup"},
        {"smaller", "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup"},
        {"medium", "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup"},
        {"faster", "solid/zstd-15/g1-r0/frame-32MiB/dedup"},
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
    // Trailer levels are part of the recipe (part of the seed mapping, ADR-0006 §7 / ADR-0015):
    // smallest to fastest 19 / 19 / 9 / 19 / 3; every other recipe gets the default. faster is
    // zstd-15 since tier-fix-r1 and has no row in the mapping, so it gets the default 19. The
    // tier's Seed value gives the same level as its text.
    constexpr std::array<std::uint32_t, 5> levels{19, 19, 9, solid::default_trailer_level, 3};
    for (std::size_t i = 0; i < std::min(table.size(), levels.size()); ++i) {
        const auto r = solid::parse_recipe(table[i].recipe);
        const auto by_seed = r ? solid::parse_recipe(solid::seed_text(solid::encode_seed(*r))) : std::nullopt;
        check(r && by_seed && solid::trailer_level(*r) == levels[i] &&
                  solid::trailer_level(*by_seed) == levels[i],
              "tier " + std::string{table[i].name} + " trailer level");
    }
    const auto other = solid::parse_recipe("solid/zstd-9/g1-r0/frame-32MiB");
    check(other && solid::trailer_level(*other) == solid::default_trailer_level,
          "other recipes get the default trailer level");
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

// ADR-0013 amendment 2: the constraint rules (revision 2 since tier-fix-r1).
void constraint_tests() {
    check(constraint_rules_revision == 2, "constraint rules revision 2");
    // Revision 2's pack estimate covers the peak measured on India for a 1 GiB SDK frame
    // (holdout-r1: 4 305 158 144 bytes, revision 1 said 3 928 117 867), and one worker's
    // estimate covers the decoder of the check phase as well as the encoder.
    if (const auto whole = recipe_pack_memory("solid/lzma2-9e-sdk/g1-r0/frame-whole/dedup"); whole) {
        check(*whole >= 4'305'158'144ULL, "pack memory covers the measured 1 GiB frame");
    } else {
        check(false, "pack memory of a whole frame");
    }
    if (const auto fields = solid::parse_recipe("solid/zstd-3/g1-r0/frame-32MiB/dedup"); fields) {
        const auto worker = solid::worker_pack_memory(fields->fields, std::uint64_t{32} << 20);
        const auto decode = recipe_decode_memory("solid/zstd-3/g1-r0/frame-32MiB/dedup");
        check(worker && decode && *worker >= (std::uint64_t{32} << 20) + *decode,
              "one worker: the frame plus at least the check phase");
    }
    const auto limit = solid::memory_limit_bytes();
    check(limit && *limit > 0, "the memory limit is readable");
    const auto tier = [](std::string_view name) { return *find_tier(name); };
    const auto run = [&](std::string_view name, const Constraints &c) { return constrain_tier(tier(name), c); };
    const auto mib = [](std::uint64_t n) { return n << 20; };
    Constraints none;
    for (const auto &t : tiers()) {
        const auto r = constrain_tier(t, none);
        check(r && r->recipe == t.recipe && r->changes.empty(), "no constraint keeps " + std::string{t.name});
    }

    Constraints fast;
    fast.fast_decode = true;
    const auto medium = run("medium", fast);
    check(medium && medium->recipe == "solid/zstd-19/g1-r0/frame-128MiB/dedup" &&
              medium->changes.size() == 1 && medium->changes[0].constraint == "fast-decode" &&
              medium->changes[0].field == "codec",
          "fast-decode turns medium into zstd-19 with 128 MiB frames");
    for (const auto *name : {"smallest", "smaller"}) {
        const auto r = run(name, fast);
        check(!r && r.error().code == ErrorCode::invalid_argument &&
                  r.error().message.starts_with("fast-decode:"),
              std::string{"fast-decode refuses "} + name);
    }
    for (const auto *name : {"faster", "fastest"}) {
        const auto r = run(name, fast);
        check(r && r->recipe == tier(name).recipe && r->changes.empty(),
              std::string{"fast-decode keeps the Zstandard tier "} + name);
    }

    Constraints extract;
    extract.max_extract_bytes = mib(64);
    const auto smallest64 = run("smallest", extract);
    check(smallest64 && smallest64->recipe == "solid/lzma2-9e-sdk/g1-r0/frame-64MiB/dedup" &&
              smallest64->changes.size() == 2 && smallest64->changes[0].field == "frame" &&
              smallest64->changes[0].from == "whole" && smallest64->changes[0].to == "64MiB" &&
              smallest64->changes[1].field == "dictionary" &&
              smallest64->changes[1].from == "256MiB" && smallest64->changes[1].to == "preset",
          "max-extract 64 MiB: smallest gets 64 MiB frames and its dictionary within them");
    extract.max_extract_bytes = mib(200);
    const auto smaller200 = run("smaller", extract);
    check(smaller200 && smaller200->recipe == "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-128MiB/dedup" &&
              smaller200->changes.size() == 1,
          "max-extract 200 MiB: smaller gets 128 MiB frames, the 128 MiB dictionary fits");
    extract.max_extract_bytes = mib(1024);
    check(run("smallest", extract) && run("smallest", extract)->changes.empty(),
          "max-extract 1 GiB keeps whole frames");
    extract.max_extract_bytes = mib(32);
    check(run("medium", extract) && run("medium", extract)->changes.empty(),
          "max-extract at the frame limit keeps it");
    extract.max_extract_bytes = mib(16) - 1;
    const auto tiny = run("fastest", extract);
    check(!tiny && tiny.error().message.starts_with("max-extract:"), "max-extract below 16 MiB fails");

    Constraints both = fast;
    both.max_extract_bytes = mib(64);
    const auto medium64 = run("medium", both);
    check(medium64 && medium64->recipe == "solid/zstd-19/g1-r0/frame-64MiB/dedup" &&
              medium64->changes.size() == 2,
          "fast-decode then max-extract");

    // Decode memory: the frame comes down until the estimate fits; one frame larger would not.
    const auto at256 = recipe_decode_memory("solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-256MiB/dedup");
    const auto whole = recipe_decode_memory(tier("smallest").recipe);
    check(at256 && whole && *at256 < *whole, "decode memory grows with the frame");
    if (at256) {
        Constraints decode;
        decode.max_decode_memory = *at256;
        const auto r = run("smallest", decode);
        check(r && r->recipe == "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-256MiB/dedup" &&
                  r->changes.size() == 1 && r->changes[0].constraint == "max-decode-memory",
              "max-decode-memory lowers smallest to 256 MiB frames");
        decode.max_decode_memory = *at256 - 1;
        const auto r2 = run("smallest", decode);
        const auto m = r2 ? recipe_decode_memory(r2->recipe) : std::unexpected(r2.error());
        check(r2 && r2->recipe == "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-128MiB/dedup" && m &&
                  *m <= *at256 - 1,
              "one byte less: 128 MiB frames and the dictionary within them");
    }
    Constraints decode_tiny;
    decode_tiny.max_decode_memory = mib(1);
    const auto dt = run("fastest", decode_tiny);
    check(!dt && dt.error().message.starts_with("max-decode-memory:"), "max-decode-memory too small fails");

    // Pack memory: the dictionary first, then the frame.
    const auto dict128 = recipe_pack_memory("solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-whole/dedup");
    const auto dict256 = recipe_pack_memory(tier("smallest").recipe);
    check(dict128 && dict256 && *dict128 < *dict256, "pack memory grows with the dictionary");
    if (dict128) {
        Constraints pack;
        pack.max_pack_memory = *dict128;
        const auto r = run("smallest", pack);
        check(r && r->recipe == "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-whole/dedup" &&
                  r->changes.size() == 1 && r->changes[0].field == "dictionary",
              "max-pack-memory lowers the dictionary before the frame");
    }
    const auto preset_whole = recipe_pack_memory("solid/lzma2-9e-sdk/g1-r0/frame-whole/dedup");
    if (preset_whole) {
        Constraints pack;
        pack.max_pack_memory = *preset_whole - 1;
        const auto r = run("smallest", pack);
        const auto m = r ? recipe_pack_memory(r->recipe) : std::unexpected(r.error());
        check(r && r->recipe == "solid/lzma2-9e-sdk/g1-r0/frame-256MiB/dedup" && m &&
                  *m <= *preset_whole - 1,
              "max-pack-memory lowers the frame once the dictionary is the preset's");
    }
    Constraints pack_tiny;
    pack_tiny.max_pack_memory = mib(1);
    const auto pt = run("fastest", pack_tiny);
    check(!pt && pt.error().message.starts_with("max-pack-memory:"), "max-pack-memory too small fails");

    for (const auto *bad : {"0x", "solid/none"}) {
        check_code(recipe_decode_memory(bad), ErrorCode::invalid_argument, std::string{"decode memory of "} + bad);
        check_code(recipe_pack_memory(bad), ErrorCode::invalid_argument, std::string{"pack memory of "} + bad);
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
    // Format version 1 (ADR-0014): magic, version 1, flags 1 (experimental), trailer level 19.
    const auto h = solid::header(19);
    const std::vector<unsigned char> want{'S', 'E', 'E', 'D', 'A', 'R', 'C', '1', 1, 0, 0, 0, 1, 0, 0, 0,
                                          19,  0,   0,   0,   0,   0,   0,   0,   0, 0, 0, 0, 0, 0, 0, 0};
    check(std::ranges::equal(h, want, [](std::byte a, unsigned char b) { return std::to_integer<unsigned char>(a) == b; }),
          "header bytes");
    check(solid::check_header(h) == 19U, "the header gives its trailer level");
    auto bad = h;
    bad[12] = std::byte{0}; // experimental flag cleared
    check_code(solid::check_header(bad), ErrorCode::unsupported_feature, "a header without the flag");
    bad = h;
    bad[16] = std::byte{0}; // trailer level 0
    check_code(solid::check_header(bad), ErrorCode::malformed_archive, "trailer level 0");
    bad = h;
    bad[16] = std::byte{23};
    check_code(solid::check_header(bad), ErrorCode::malformed_archive, "trailer level 23");
    bad = h;
    bad[28] = std::byte{1}; // reserved
    check_code(solid::check_header(bad), ErrorCode::malformed_archive, "reserved bits set");
    bad = h;
    bad[8] = std::byte{2};
    check_code(solid::check_header(bad), ErrorCode::unsupported_feature, "format version 2");
    const std::string research = "SADXR004";
    std::ranges::transform(research, bad.begin(), [](char c) { return static_cast<std::byte>(c); });
    check_code(solid::check_header(bad), ErrorCode::unsupported_feature,
               "a research-tool archive is named, not misread");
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
// A name that is gone when opened is skipped: after a deletion some Windows hosts briefly list a
// foreign "<NAME>.tmp" that can never be opened (test_fixture.hpp, STATUS DEV-011); it was seen
// here as INNER.SARC.tmp after tree/inner.sarc was removed. A real file can always be opened.
std::map<std::string, std::vector<char>> snapshot(const fs::path &root) {
    std::map<std::string, std::vector<char>> out;
    for (const auto &e : fs::recursive_directory_iterator(root)) {
        if (test_fixture::vanished(e.path())) {
            continue;
        }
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

// Like check(got == want), but a mismatch names each differing entry with both sizes.
void check_same_tree(const std::map<std::string, std::vector<char>> &got,
                     const std::map<std::string, std::vector<char>> &want, const std::string &description) {
    if (got == want) {
        return;
    }
    check(false, description);
    std::set<std::string> names;
    for (const auto *side : {&got, &want}) {
        for (const auto &entry : *side) {
            names.insert(entry.first);
        }
    }
    for (const auto &name : names) {
        const auto g = got.find(name);
        const auto w = want.find(name);
        if (g == got.end() || w == want.end() || g->second != w->second) {
            std::cerr << "  differs: " << name << " got "
                      << (g == got.end() ? std::string{"absent"} : std::to_string(g->second.size()) + " B")
                      << ", want "
                      << (w == want.end() ? std::string{"absent"} : std::to_string(w->second.size()) + " B")
                      << '\n';
        }
    }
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
    check_same_tree(snapshot(out), snapshot(tree), "the extracted tree equals the input");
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
    PackOptions one = pack_options(recipe, 1u);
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
    PackOptions automatic = pack_options(recipe, std::nullopt);
    check(pack_tree(tree, work / "j2.sarc", two).has_value() &&
              pack_tree(tree, work / "ja.sarc", automatic).has_value(),
          "pack with two and automatic workers");
    check(read_all(a1) == read_all(work / "j2.sarc") && read_all(a1) == read_all(work / "ja.sarc"),
          "worker count does not change the bytes");
    const auto seed = solid::parse_recipe(recipe);
    PackOptions by_seed = pack_options(solid::seed_text(solid::encode_seed(*seed)), 1u);
    check(pack_tree(tree, work / "seed.sarc", by_seed).has_value() &&
              read_all(a1) == read_all(work / "seed.sarc"),
          "the 0x Seed form writes the same bytes");
    // A non-canonical Seed of the same recipe: same bytes (the canonical Seed is recorded); the
    // summary keeps the value given.
    const auto canonical = solid::encode_seed(*seed);
    const auto given = canonical + 7 * solid::recipe_count;
    const auto by_alias = pack_tree(tree, work / "seed-alias.sarc", pack_options(solid::seed_text(given), 1u));
    check(by_alias && by_alias->recipe_seed == canonical && by_alias->given_seed == given &&
              read_all(a1) == read_all(work / "seed-alias.sarc"),
          "a non-canonical Seed writes the canonical archive");
    const auto by_text = pack_tree(tree, work / "seed-text.sarc", pack_options(recipe, 1u));
    check(by_text && !by_text->given_seed, "no given Seed for a recipe text");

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
    fs::create_directories(work / "empty-tree");
    check_code(pack_tree(work / "empty-tree", work / "empty.sarc", one), ErrorCode::invalid_argument,
               "an empty input is refused");
    check_code(pack_tree(tree / "c.dat", work / "file.sarc", one), ErrorCode::invalid_argument,
               "a single file as input is refused");
    std::stop_source stop;
    stop.request_stop();
    check_code(pack_tree(tree, work / "stopped.sarc", one, stop.get_token()), ErrorCode::cancelled,
               "cancelled before it starts");
    for (const auto *name : {"empty.sarc", "file.sarc", "stopped.sarc", "zero.sarc"}) {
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
    check_code(verify_archive(frame_hit), ErrorCode::integrity_error, "frame damage found by verify");
    const auto trailer_hit = damaged("trailer.sarc", [](std::vector<char> &b) { b[b.size() - 30] ^= 1; });
    check_code(describe_archive(trailer_hit), ErrorCode::integrity_error, "trailer damage refused");
    const auto cut = damaged("cut.sarc", [](std::vector<char> &b) { b.pop_back(); });
    check_code(describe_archive(cut), ErrorCode::malformed_archive, "truncation refused");
    const auto revision = damaged("rev.sarc", [](std::vector<char> &b) { b[8] = 4; });
    check_code(verify_archive(revision), ErrorCode::unsupported_feature, "another version refused");
    const auto flags = damaged("flags.sarc", [](std::vector<char> &b) { b[12] = 3; });
    check_code(verify_archive(flags), ErrorCode::unsupported_feature, "unknown flags refused");
    const auto level = damaged("level.sarc", [](std::vector<char> &b) { b[16] = 3; });
    check_code(verify_archive(level), ErrorCode::malformed_archive,
               "a changed header fails the trailer's header checksum");
    const auto not_ours = damaged("magic.sarc", [](std::vector<char> &b) { b[0] = 'X'; });
    check_code(verify_archive(not_ours), ErrorCode::malformed_archive, "other magic refused");
    check_code(verify_archive(work / "missing.sarc"), ErrorCode::io_error, "missing archive");

    // The in-memory reader (fuzz target) sees what the file reader sees.
    const std::vector<std::byte> image(reinterpret_cast<const std::byte *>(before.data()),
                                       reinterpret_cast<const std::byte *>(before.data()) + before.size());
    auto in_memory = solid::open_archive_bytes(image);
    check(in_memory && in_memory->index.entries.size() == 5 &&
              solid::visit_files(*in_memory, [](const solid::Entry &, std::span<const std::byte>,
                                                solid::Piece) {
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
    check(pack_tree(tree, a1, pack_options(recipe, 1u)).has_value(), "dedup pack, one thread");
    check(pack_tree(tree, work / "dedup-j4.sarc", pack_options(recipe, 4u)).has_value() &&
              pack_tree(tree, work / "dedup-ja.sarc", pack_options(recipe, std::nullopt))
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
    const bool off = pack_tree(tree, plain, pack_options("solid/zstd-3/g1-r0/frame-16MiB", 2u))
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
    const auto packed = pack_tree(tree, a1, pack_options(recipe, 1u));
    check(packed && packed->files == 40, "a tree 21 directories deep (40 files) packs");
    check(pack_tree(tree, work / "deep-j4.sarc", pack_options(recipe, 4u)).has_value() &&
              read_all(a1) == read_all(work / "deep-j4.sarc"),
          "deep tree bytes do not depend on the thread count");
    const auto out = work / "deep-out";
    check(verify_archive(a1).has_value() && extract_archive(a1, out).has_value() &&
              snapshot(out) == snapshot(tree),
          "deep tree round trip");
}

// Relative path -> last-write time of every regular file below root.
std::map<std::string, fs::file_time_type> file_times(const fs::path &root) {
    std::map<std::string, fs::file_time_type> out;
    for (const auto &e : fs::recursive_directory_iterator(root)) {
        if (e.is_regular_file() && !test_fixture::vanished(e.path())) {
            const auto u = fs::relative(e.path(), root).generic_u8string();
            out[std::string{reinterpret_cast<const char *>(u.data()), u.size()}] = e.last_write_time();
        }
    }
    return out;
}

// The archive with its index changed by `change` and the trailer written again (the frames stay):
// shows what the reader's own checks refuse, past the trailer checksum.
std::vector<std::byte> rewritten(const std::vector<char> &archive,
                                 const std::function<void(solid::Index &)> &change) {
    const std::vector<std::byte> image(reinterpret_cast<const std::byte *>(archive.data()),
                                       reinterpret_cast<const std::byte *>(archive.data()) + archive.size());
    auto opened = solid::open_archive_bytes(image);
    if (!opened) {
        return {};
    }
    auto index = opened->index;
    change(index);
    auto tail = solid::tail(index);

    if (!tail) {
        return {};
    }
    std::vector<std::byte> out(image.begin(),
                               image.begin() + static_cast<std::ptrdiff_t>(index.trailer_offset));
    out.insert(out.end(), tail->begin(), tail->end());
    return out;
}

// P6 (ADR-0014): files larger than the frame limit are split over limit-sized frames of their
// own; copies of them are aliases; empty directories and file modification times survive.
void split_tests(const fs::path &work) {
    constexpr std::size_t limit = 16u << 20;
    const auto tree = work / "split";
    // Compressible contents keep the archive small, so the 17 rewrites below stay cheap.
    const auto big = blocks(2 * limit + 777, 21);
    write_all(tree / "a.txt", text("before ", 50));
    write_all(tree / "big", big);
    write_all(tree / "big-copy", big);
    write_all(tree / "exact2", blocks(2 * limit, 22));
    write_all(tree / "z.txt", text("after ", 50));
    fs::create_directories(tree / "e1");
    fs::create_directories(tree / "e2" / "sub");
    // Times: one before 1970, one with a sub-second part, the rest as written.
    const auto now = fs::last_write_time(tree / "a.txt");
    fs::last_write_time(tree / "a.txt", now - std::chrono::hours(24 * 365 * 60));
    fs::last_write_time(tree / "big", now - std::chrono::hours(1000) + std::chrono::microseconds(1234567));

    const std::string recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
    const auto a1 = work / "split-j1.sarc";
    const auto packed = pack_tree(tree, a1, pack_options(recipe, 1u));
    check(packed.has_value(), "split pack" + (packed ? "" : ": " + packed.error().message));
    if (!packed) {
        return;
    }
    // a.txt | big: 3 frames | big-copy: alias | exact2: 2 frames | z.txt
    check(packed->files == 5 && packed->frames == 7 && packed->split_files == 3 &&
              packed->empty_directories == 2 && packed->max_frame_raw_bytes == limit,
          "split summary: 7 frames, 3 split entries, 2 empty directories");
    check(pack_tree(tree, work / "split-j4.sarc", pack_options(recipe, 4u)).has_value() &&
              read_all(a1) == read_all(work / "split-j4.sarc"),
          "split bytes do not depend on the thread count");
    const auto described = describe_archive(a1);
    check(described && described->split_files == 3 && described->empty_directories == 2 &&
              described->alias_files == 1 && described->alias_bytes == big.size() &&
              described->format_version == 1 && described->experimental &&
              described->trailer_level == solid::trailer_zstd_level,
          "split describe");
    const auto verified = verify_archive(a1);
    check(verified && verified->files == 5 && verified->frames == 7 &&
              verified->bytes == 2 * big.size() + 2 * limit + text("before ", 50).size() +
                                     text("after ", 50).size(),
          "split verify");
    const auto out = work / "split-out";
    const auto got = extract_archive(a1, out);
    check(got && got->files == 5 && got->directories == 3 && snapshot(out) == snapshot(tree),
          "split round trip with empty directories");
    check(got && file_times(out) == file_times(tree), "modification times survive the round trip");

    const auto off = pack_tree(tree, work / "split-off.sarc", pack_options("solid/zstd-1/g1-r0/frame-16MiB", 2u));
    check(off && off->frames == 10 && verify_archive(work / "split-off.sarc").has_value(),
          "without dedup the copy takes 3 frames of its own");

    // A tree of empty directories only.
    const auto dirs = work / "only-dirs";
    fs::create_directories(dirs / "x" / "y");
    fs::create_directories(dirs / "w");
    const auto only = pack_tree(dirs, work / "only-dirs.sarc", pack_options(recipe, 1u));
    check(only && only->files == 0 && only->empty_directories == 2 && only->frames == 0,
          "a tree of empty directories packs");
    check(extract_archive(work / "only-dirs.sarc", work / "only-dirs-out").has_value() &&
              snapshot(work / "only-dirs-out") == snapshot(dirs),
          "empty directories round trip");

    // File-count bound, on a small tree (files and empty directories both count): 2 files and
    // the 2 empty directories x/y and w.
    const auto counted = work / "counted";
    fs::create_directories(counted);
    fs::copy(dirs, counted, fs::copy_options::recursive);
    write_all(counted / "a.txt", text("a ", 5));
    write_all(counted / "x" / "b.txt", text("b ", 5));
    PackOptions few = pack_options(recipe, 1u);
    few.max_files = 3;
    check_code(pack_tree(counted, work / "few.sarc", few), ErrorCode::resource_limit, "max_files refused");
    few.max_files = 0;
    check_code(pack_tree(counted, work / "zero-files.sarc", few), ErrorCode::invalid_argument,
               "max_files 0 refused");
    few.max_files = 4;
    const auto four = pack_tree(counted, work / "four.sarc", few);
    check(four && four->files == 2 && four->empty_directories == 2, "max_files at the count");
    check(!fs::exists(work / "few.sarc") && !fs::exists(work / "zero-files.sarc"), "refusals write nothing");

    // Index damage past the trailer checksum: the reader's own checks.
    const auto bytes = read_all(a1);
    const auto refused = [&](const std::string &what, const std::function<void(solid::Index &)> &change,
                             std::optional<ErrorCode> code = ErrorCode::malformed_archive) {
        const auto image = rewritten(bytes, change);
        check(!image.empty(), "rewrite for: " + what);
        const auto opened = solid::open_archive_bytes(image);
        if (code) {
            check_code(opened, *code, what);
        } else {
            check(!opened.has_value(), what);
        }
    };
    const auto entry = [](solid::Index &m, std::string_view path) -> solid::Entry & {
        return *std::ranges::find(m.entries, path, &solid::Entry::path);
    };
    check(solid::open_archive_bytes(rewritten(bytes, [](solid::Index &) {})).has_value(),
          "an unchanged rewrite is accepted");
    refused("split file with one frame too many", [&](auto &m) { ++entry(m, "big").frames; });
    refused("split file with one frame too few", [&](auto &m) { --entry(m, "big").frames; });
    refused("split alias with another frame count", [&](auto &m) { entry(m, "big-copy").frames = 2; });
    refused("split alias with an offset", [&](auto &m) { entry(m, "big-copy").frame_offset = 1; });
    refused("split file at the wrong first frame", [&](auto &m) { ++entry(m, "big").frame; });
    refused("small file claiming two frames", [&](auto &m) { entry(m, "z.txt").frames = 2; });
    refused("frame count zero", [&](auto &m) { entry(m, "a.txt").frames = 0; });
    refused("a split piece of the wrong size", [&](auto &m) { m.frames[1].raw -= 1; });
    refused("a split piece in another group", [&](auto &m) { m.frames[2].group = 1; });
    refused("a listed directory with a file below it", [&](auto &m) { entry(m, "z.txt").path = "e1/z.txt"; });
    refused("a listed directory with a directory below it",
            [&](auto &m) { m.directories = {"e1", "e2", "e2/sub"}; });
    refused("directories out of order", [&](auto &m) { m.directories = {"e2/sub", "e1"}; });
    refused("a repeated directory", [&](auto &m) { m.directories = {"e1", "e1"}; });
    refused("a directory named like a file", [&](auto &m) { m.directories = {"a.txt", "e1"}; }, std::nullopt);
    refused("a bad directory path", [&](auto &m) { m.directories = {"../e1"}; }, std::nullopt);
    // A non-canonical Seed of the same recipe (value + recipe_count) in both copies of the GEN
    // body, every checksum right: refused, so one recipe has one archive (ADR-0015 decision 8).
    {
        const std::vector<std::byte> image(reinterpret_cast<const std::byte *>(bytes.data()),
                                           reinterpret_cast<const std::byte *>(bytes.data()) + bytes.size());
        const auto opened = solid::open_archive_bytes(image);
        auto index = opened ? opened->index : solid::Index{};
        if (index.generations.empty()) {
            index.generations.emplace_back(); // an empty body: not shaped
        }
        auto &body = index.generations[0].body; // the copy in the trailer and in the record
        constexpr std::size_t seed_at = 20; // offset 8, index 4, first file 4, revision 2, length 2
        const bool shaped = body.size() >= seed_at + 4;
        if (shaped) {
            std::uint32_t v = 0;
            for (std::size_t i = 0; i < 4; ++i) {
                v |= std::to_integer<std::uint32_t>(body[seed_at + i]) << (8 * i);
            }
            check(v == solid::encode_seed(index.generations[0].recipe), "the GEN body holds the canonical Seed");
            v += solid::recipe_count;
            for (std::size_t i = 0; i < 4; ++i) {
                body[seed_at + i] = static_cast<std::byte>((v >> (8 * i)) & 0xff);
            }
        }
        check(shaped, "non-canonical rewrite: GEN body");
        const auto record = solid::gen_record(body);
        const auto tail = shaped ? std::optional{solid::tail(index)} : std::nullopt;
        check(tail && tail->has_value(), "non-canonical rewrite: tail");
        if (tail && *tail) {
            std::vector<std::byte> forged(image.begin(),
                                          image.begin() + static_cast<std::ptrdiff_t>(opened->index.trailer_offset));
            std::ranges::copy(record, forged.begin() + static_cast<std::ptrdiff_t>(solid::header_bytes));
            forged.insert(forged.end(), (*tail)->begin(), (*tail)->end());
            check_code(solid::open_archive_bytes(forged), ErrorCode::malformed_archive, "a non-canonical Seed");
        }
    }
    // A wrong CRC32C of a split file (and of its alias, which must match it): the index is fine,
    // the last piece is not.
    const auto crc_bad = rewritten(bytes, [&](solid::Index &m) {
        entry(m, "big").crc ^= 1;
        entry(m, "big-copy").crc ^= 1;
    });
    auto crc_archive = solid::open_archive_bytes(crc_bad);
    std::uint64_t pieces = 0;
    check(crc_archive &&
              !solid::visit_files(*crc_archive,
                                  [&](const solid::Entry &e, std::span<const std::byte>, solid::Piece p)
                                      -> std::expected<void, seedarc::Error> {
                                      pieces += e.path == "big" && !p.last ? 1 : 0;
                                      return {};
                                  },
                                  {})
                   .has_value() &&
              pieces == 2,
          "a split file's checksum is checked at its last piece");
    write_all(work / "crc-bad.sarc", {reinterpret_cast<const char *>(crc_bad.data()),
                                      reinterpret_cast<const char *>(crc_bad.data()) + crc_bad.size()});
    check_code(extract_archive(work / "crc-bad.sarc", work / "crc-bad-out"), ErrorCode::integrity_error,
               "extracting a split file with a bad checksum fails");
    check(!fs::exists(work / "crc-bad-out") && !leftovers(work), "and publishes nothing");
}

// Union of two snapshots (the trees share no file paths).
std::map<std::string, std::vector<char>> merged(std::map<std::string, std::vector<char>> a,
                                                const std::map<std::string, std::vector<char>> &b) {
    a.insert(b.begin(), b.end());
    return a;
}

// P7 (ADR-0016): appended generations, selective extraction and consolidation.
void generation_tests(const fs::path &work) {
    constexpr std::size_t limit = 16u << 20;
    const std::string recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
    const std::string fastest = "solid/zstd-3/g1-r0/frame-32MiB/dedup";
    const auto base = work / "gen-base";
    make_tree(base);
    // The second generation: a split file, a copy of a first-generation file (stored again: dedup
    // stays inside one generation), a copy inside the generation (an alias), an empty directory.
    const auto more = work / "gen-more";
    write_all(more / "new" / "big", blocks(limit + 4321, 31));
    write_all(more / "new" / "x-copy.txt", read_all(base / "a" / "x.txt"));
    write_all(more / "new" / "twin-1", text("twin ", 80));
    write_all(more / "new" / "twin-2", text("twin ", 80));
    write_all(more / "top.txt", text("top ", 10));
    fs::create_directories(more / "hollow");
    const auto third = work / "gen-third";
    write_all(third / "z" / "last.txt", text("third generation ", 40));

    const auto g1 = work / "gen-1.sarc";
    const auto g2 = work / "gen-2.sarc";
    check(pack_tree(base, g1, pack_options(recipe, 2u)).has_value(), "generations: base pack");
    const auto added = append_tree(g1, more, g2, pack_options("", 1u));
    check(added && added->generation == 1 && added->recipe_from_last && added->added.files == 5 &&
              added->added.split_files == 1 && added->added.recipe == recipe &&
              added->added.empty_directories == 1 && added->old_archive_bytes == fs::file_size(g1),
          "append: generation 1 with the last generation's recipe" +
              (added ? "" : ": " + added.error().message));
    if (!added) {
        return;
    }
    check(append_tree(g1, more, work / "gen-2-j4.sarc", pack_options("", 4u)).has_value() &&
              read_all(g2) == read_all(work / "gen-2-j4.sarc"),
          "append bytes do not depend on the thread count");
    // The old archive up to its trailer is copied byte for byte (same recipe: same header).
    {
        const auto old = solid::open_archive(g1);
        const auto a = read_all(g1);
        const auto b = read_all(g2);
        check(old && b.size() > old->index.trailer_offset &&
                  std::equal(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(old->index.trailer_offset),
                             b.begin()),
              "append copies the old generations unchanged");
    }
    const auto d2 = describe_archive(g2);
    check(d2 && d2->generations.size() == 2 && d2->files == 10 && d2->generations[0].files == 5 &&
              d2->generations[1].files == 5 && d2->recipe == recipe && d2->split_files == 1 &&
              d2->alias_files == 2, // a/dup.txt and new/twin-2; new/x-copy.txt is stored again
          "describe lists both generations");
    const auto v2 = verify_archive(g2);
    check(v2 && v2->files == 10, "verify reads every generation");
    const auto out2 = work / "gen-2-out";
    const auto x2 = extract_archive(g2, out2);
    check(x2 && x2->files == 10 && snapshot(out2) == merged(snapshot(base), snapshot(more)),
          "a two-generation archive round-trips");

    // A third generation with its own recipe (and so its own trailer level).
    const auto g3 = work / "gen-3.sarc";
    const auto third_added = append_tree(g2, third, g3, pack_options(fastest, std::nullopt));
    const auto d3 = describe_archive(g3);
    check(third_added && !third_added->recipe_from_last && d3 && d3->generations.size() == 3 &&
              d3->generations[2].recipe == fastest && d3->recipe == fastest &&
              d3->generations[0].recipe == recipe && d3->trailer_level == 3,
          "a generation with its own recipe");
    const auto out3 = work / "gen-3-out";
    check(extract_archive(g3, out3).has_value() &&
              snapshot(out3) == merged(merged(snapshot(base), snapshot(more)), snapshot(third)),
          "a three-generation archive round-trips");

    // Refusals: nothing written, nothing left.
    check_code(append_tree(g1, base, work / "gen-same.sarc", pack_options("", 1u)),
               ErrorCode::output_conflict, "append of paths the archive holds");
    write_all(work / "gen-case" / "A" / "x.txt", text("case ", 3));
    check_code(append_tree(g1, work / "gen-case", work / "gen-case.sarc", pack_options("", 1u)),
               ErrorCode::output_conflict, "append of a path differing only in case");
    write_all(work / "gen-file-dir" / "a", text("file where a directory is ", 3));
    check_code(append_tree(g1, work / "gen-file-dir", work / "gen-file-dir.sarc", pack_options("", 1u)),
               ErrorCode::output_conflict, "append of a file where the archive has a directory");
    fs::create_directories(work / "gen-empty" / "only-a-directory");
    check_code(append_tree(g1, work / "gen-empty", work / "gen-empty.sarc", pack_options("", 1u)),
               ErrorCode::invalid_argument, "append of no files");
    check_code(append_tree(g1, more, work / "gen-bad.sarc", pack_options("solid/zip", 1u)),
               ErrorCode::invalid_argument, "append with a bad recipe");
    check_code(append_tree(g1, more, g2, pack_options("", 1u)), ErrorCode::output_conflict,
               "append never replaces its output");
    for (const auto *name : {"gen-same.sarc", "gen-case.sarc", "gen-file-dir.sarc", "gen-empty.sarc",
                             "gen-bad.sarc"}) {
        check(!fs::exists(work / name), std::string{"refused append wrote "} + name);
    }
    check(!leftovers(work), "refused appends leave no temporaries");

    // Selective extraction: a folder (not the sibling sharing its prefix), a split file; only the
    // frames holding them are decoded.
    {
        const auto some = work / "gen-some";
        const std::vector<std::string> paths{"a", "new/big", "hollow/"};
        const auto got = extract_archive(g2, some, paths);
        auto want = snapshot(out2);
        std::erase_if(want, [](const auto &kv) {
            const auto &p = kv.first;
            return !(p == "a/" || p.starts_with("a/") || p == "new/" || p == "new/big" ||
                     p == "hollow/");
        });
        check(got && got->files == 3 && got->frames < d2->frames && snapshot(some) == want,
              "extract of a folder, a split file and an empty directory");
        const std::vector<std::string> unknown{"a", "a/x"};
        check_code(extract_archive(g2, work / "gen-none", unknown), ErrorCode::invalid_argument,
                   "a path naming nothing is refused");
        const std::vector<std::string> empty_path{"/"};
        check_code(extract_archive(g2, work / "gen-none", empty_path), ErrorCode::invalid_argument,
                   "an empty path is refused");
        check(!fs::exists(work / "gen-none") && !leftovers(work), "refused selections write nothing");
    }

    // Consolidation: the bytes of packing the same tree; one generation stays as it is.
    const auto c2 = consolidate_archive(g2, work / "gen-2-one.sarc", pack_options("", 2u));
    check(c2 && c2->generations_before == 2 && c2->recipe_from_last && c2->leftover.empty() &&
              c2->packed.files == 10,
          "consolidate two generations" + (c2 ? "" : ": " + c2.error().message));
    check(pack_tree(out2, work / "gen-2-packed.sarc", pack_options(recipe, 1u)).has_value() &&
              read_all(work / "gen-2-one.sarc") == read_all(work / "gen-2-packed.sarc"),
          "consolidate equals packing the extracted tree");
    check(consolidate_archive(g1, work / "gen-1-again.sarc", pack_options("", 1u)).has_value() &&
              read_all(work / "gen-1-again.sarc") == read_all(g1),
          "consolidating one generation with its recipe gives the same bytes");
    const auto c3 = consolidate_archive(g3, work / "gen-3-one.sarc", pack_options(recipe, 1u));
    const auto dc3 = describe_archive(work / "gen-3-one.sarc");
    check(c3 && !c3->recipe_from_last && dc3 && dc3->generations.size() == 1 && dc3->recipe == recipe &&
              verify_archive(work / "gen-3-one.sarc").has_value(),
          "consolidate with a chosen recipe");
    check_code(consolidate_archive(g2, work / "gen-2-one.sarc", pack_options("", 1u)),
               ErrorCode::output_conflict, "consolidate never replaces its output");
    check_code(consolidate_archive(g2, work / "gen-bad-c.sarc", pack_options("solid/zip", 1u)),
               ErrorCode::invalid_argument, "consolidate with a bad recipe");
    check(!fs::exists(work / "gen-bad-c.sarc") && !leftovers(work), "consolidate leaves no temporaries");

    // Index damage across generations, past the trailer checksum.
    const auto bytes = read_all(g2);
    const auto refused = [&](const std::string &what, const std::function<void(solid::Index &)> &change) {
        const auto image = rewritten(bytes, change);
        check(!image.empty(), "rewrite for: " + what);
        check(!solid::open_archive_bytes(image).has_value(), what);
    };
    check(solid::open_archive_bytes(rewritten(bytes, [](solid::Index &) {})).has_value(),
          "an unchanged two-generation rewrite is accepted");
    refused("a GEN record at another offset", [](auto &m) { m.generations[1].record_offset += 1; });
    refused("a generation adding no files", [](auto &m) { m.generations[0].end_file = m.generations[1].end_file; });
    refused("generations out of order", [](auto &m) { std::swap(m.generations[0], m.generations[1]); });
    refused("a frame of the wrong generation", [](auto &m) { m.frames.back().generation = 0; });
    refused("a frame of a generation that does not exist", [](auto &m) { m.frames.back().generation = 2; });
    refused("an entry in another generation's frame", [](auto &m) {
        auto &e = m.entries.back();
        e.frame = m.entries.front().frame;
        e.frame_offset = m.entries.front().frame_offset;
    });
    refused("a path in two generations", [](auto &m) { m.entries.back().path = m.entries.front().path; });
    refused("a generation dropped", [](auto &m) {
        m.generations.pop_back();
        m.generations[0].end_file = static_cast<std::uint32_t>(m.entries.size());
    });
}
#endif
} // namespace

int main(int argc, char **argv) {
    try {
        recipe_tests();
        tier_tests();
        constraint_tests();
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
        split_tests(work);
        generation_tests(work);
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
