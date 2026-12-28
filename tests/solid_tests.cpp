// SPDX-License-Identifier: GPL-3.0-or-later
// Solid recipe archives (port plan P2 / P3), the in-memory part and main(): recipe text and Seed,
// tiers, constraints, grouping, the worker choice and header checks. The tests on real directories
// are in solid_archive_tests.cpp (P2 / P3 / P5) and solid_format_tests.cpp (P6 / P7); the shared
// helpers in solid_test_support.hpp (REF-002). Frame identity with the research tool is
// research.core_identity (research/tools).
#include "solid/inspect.hpp"
#include "solid_test_support.hpp"

namespace solid_test {
namespace {
void recipe_tests() {
    using namespace seedarc::experimental::solid;
    for (const auto *t :
         {"solid/zstd-9/g1-r0/frame-whole", "solid/zstd-19/g8-r3/frame-256MiB/dedup",
          "solid/lzma2-0/g2-r2/frame-16MiB", "solid/lzma2-0e-sdk/g1-r0/frame-whole",
          "solid/lzma2-9e-dict1024MiB-sdk/g4-r1/frame-64MiB/dedup",
          "solid/lzma2-6-dict128MiB/g1-r0/frame-32MiB", "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86",
          "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86",
          "solid/zstd-9/g1-r0/frame-whole/x86", "solid/zstd-9/g1-r0/frame-whole/store",
          "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86/store",
          "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store"}) {
        const auto r = parse_recipe(t);
        check(r && recipe_text(*r) == t, std::string{"recipe round trip: "} + t);
        check(r && decode_seed(encode_seed(*r)) == r, std::string{"Seed round trip: "} + t);
        check(r && parse_recipe(seed_text(encode_seed(*r))) == r &&
                  parse_recipe(seed_text(encode_seed(*r)), 2) == r,
              std::string{"0x form: "} + t);
    }
    // Seed mapping revision 4 (ADR-0015): fixed vectors, worked out by hand from the order.
    // zstd-9: codec setting 8; ((8 x 6 + 0) x 2 + 0) x 29 + 0.
    const auto zstd9 = parse_recipe("solid/zstd-9/g1-r0/frame-whole");
    check(zstd9 && encode_seed(*zstd9) == 2784, "Seed of zstd-9 whole");
    // lzma2-9e-sdk: codec setting 19 + 100 + 90 = 209; frame 32 MiB is code 2; dedup.
    const auto medium = parse_recipe("solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup");
    check(medium && encode_seed(*medium) == ((209 * 6 + 2) * 2 + 1) * 29,
          "Seed of the medium tier");
    // The last plan: k = 8, rule 3 is 1 + 6 x 4 + 3 = 28.
    const auto g8 = parse_recipe("solid/zstd-1/g8-r3/frame-whole");
    check(g8 && encode_seed(*g8) == 28, "Seed of zstd-1 g8-r3 whole");
    check(seed_text(0) == "0x0" && seed_text(0xae0) == "0xae0", "Seed text");
    // Seed mapping revision 5 (ADR-0019) and revision 6 (ADR-0022).
    static_assert(recipe_count_r4 == 74'472 && recipe_count_r5 == 2 * recipe_count_r4 &&
                      recipe_count_r6 == 2 * recipe_count_r5 &&
                      recipe_count_r7 == 4 * recipe_count_r6 && recipe_count == 2 * recipe_count_r7,
                  "revision 6, 7 and 9 counts");
    const auto medium_x86 = parse_recipe("solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86");
    const auto medium_store = parse_recipe("solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store");
    check(medium && medium_x86 && medium_store && medium_x86->fields.filter == filter_x86 &&
              medium_x86->fields.store == store_none && medium_store->fields.filter == filter_x86 &&
              medium_store->fields.store == store_kindprobe_r2 &&
              encode_seed(*medium_x86) == encode_seed(*medium) + recipe_count_r4 &&
              encode_seed(*medium_store) == encode_seed(*medium_x86) + recipe_count_r5 &&
              mapping_revision(*medium) == 4 && mapping_revision(*medium_x86) == 5 &&
              mapping_revision(*medium_store) == 6,
          "Seed of the medium tier with x86 filter and store routing");
    const auto zstd9_x86 = parse_recipe("solid/zstd-9/g1-r0/frame-whole/x86");
    check(zstd9_x86 && encode_seed(*zstd9_x86) == 2784 + 74'472 &&
              decode_seed(2784 + 74'472) == zstd9_x86,
          "Seed of zstd-9 whole with the x86 filter");
    const auto zstd9_store = parse_recipe("solid/zstd-9/g1-r0/frame-whole/store");
    check(zstd9_store && zstd9_store->fields.filter == filter_none &&
              zstd9_store->fields.store == store_kindprobe_r2 &&
              encode_seed(*zstd9_store) == 2784 + recipe_count_r5 &&
              decode_seed(2784 + recipe_count_r5) == zstd9_store &&
              mapping_revision(*zstd9_store) == 6,
          "Seed of zstd-9 whole with store routing only");
    static_assert(
        canonical_record(4, 0) && canonical_record(4, recipe_count_r4 - 1) &&
            !canonical_record(4, recipe_count_r4) && canonical_record(5, recipe_count_r4) &&
            canonical_record(5, recipe_count_r5 - 1) && !canonical_record(5, recipe_count_r4 - 1) &&
            !canonical_record(5, recipe_count_r5) && canonical_record(6, recipe_count_r5) &&
            canonical_record(6, recipe_count_r6 - 1) && !canonical_record(6, recipe_count_r5 - 1) &&
            !canonical_record(6, recipe_count_r6) && !canonical_record(3, 0) &&
            canonical_record(7, recipe_count_r6) && canonical_record(7, recipe_count_r7 - 1) &&
            !canonical_record(7, recipe_count_r6 - 1) && !canonical_record(7, recipe_count_r7) &&
            !canonical_record(8, recipe_count_r6) && !canonical_record(8, recipe_count_r7) &&
            canonical_record(9, recipe_count_r7) && canonical_record(9, recipe_count - 1) &&
            !canonical_record(9, recipe_count_r7 - 1) && !canonical_record(9, recipe_count),
        "a record holds its revision's canonical numbers only");
    // Seed mapping revision 7 (ADR-0032): fixed vectors.
    for (const auto &[text, block, shared] : {std::tuple{"/block-4MiB", block_4mib, 4ULL << 20},
                                              std::tuple{"/block-1MiB", block_1mib, 1ULL << 20},
                                              std::tuple{"/block-file", block_file, 0ULL}}) {
        const auto t = std::string{"solid/zstd-9/g1-r0/frame-whole"} + text;
        const auto r = parse_recipe(t);
        check(r && recipe_text(*r) == t && encode_seed(*r) == 2784 + block * 297'888U &&
                  mapping_revision(*r) == 7 && shared_limit(r->fields) == shared &&
                  frame_limit(r->fields) == 1ULL << 30,
              "Seed of zstd-9 whole with small blocks: " + t);
        const auto full = std::string{"solid/lzma2-9e-sdk/g1-r0/frame-32MiB"} + text;
        const auto all = parse_recipe(full + "/dedup/x86/store");
        check(all && medium_store && trailer_level(*all) == trailer_level(*medium_store) &&
                  encode_seed(*all) == encode_seed(*medium_store) + block * 297'888U,
              "small blocks with every other field: " + full);
        check(!parse_recipe(full + "/dedup" + text), "small blocks twice are refused");
    }
    // Seed mapping revision 9 (ADR-0038): fixed vectors.
    for (const auto *t :
         {"solid/zstd-9/g1-r0/frame-whole", "solid/zstd-9/g1-r0/frame-whole/block-file",
          "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store"}) {
        const auto without = parse_recipe(t), with = parse_recipe(std::string{t} + "/jpeg");
        check(without && with && with->fields.jpeg && !without->fields.jpeg &&
                  recipe_text(*with) == std::string{t} + "/jpeg" &&
                  encode_seed(*with) == encode_seed(*without) + 1'191'552U &&
                  mapping_revision(*with) == 9 && trailer_level(*with) == trailer_level(*without),
              "Seed with photo frames: " + std::string{t});
    }
    check(!parse_recipe("solid/zstd-9/g1-r0/frame-whole/jpeg/store") &&
              !parse_recipe("solid/zstd-9/g1-r0/frame-whole/jpeg/jpeg"),
          "photo frames in another place are refused");
    check(zstd9 && shared_limit(zstd9->fields) == frame_limit(zstd9->fields) &&
              !parse_recipe("solid/zstd-9/g1-r0/frame-whole/block-16MiB") &&
              !parse_recipe("solid/zstd-9/g1-r0/frame-whole/dedup/block-4MiB"),
          "without small blocks; other spellings");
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
                        auto bad_filter = r; // only filter_none and filter_x86 exist
                        bad_filter.fields.filter = 2;
                        valid += valid_recipe(bad_filter) ? 1000U : 0U;
                        auto bad_store = r; // only store_none and store_kindprobe_r2 exist
                        bad_store.fields.store = 2;
                        valid += valid_recipe(bad_store) ? 1000U : 0U;
                        auto bad_block = r; // block_none to block_file
                        bad_block.fields.block = 4;
                        valid += valid_recipe(bad_block) ? 1000U : 0U;
                    }
                }
            }
        }
    }
    check(valid == codec_setting_count, "the codec settings are exactly the valid ones");
    // Any 32-bit value names the recipe of its value mod recipe_count.
    for (const std::uint32_t v :
         {recipe_count, recipe_count + 2784, 0xffffffffU, 0x80000000U, 0x400000U}) {
        check(valid_recipe(decode_seed(v)) && decode_seed(v) == decode_seed(v % recipe_count) &&
                  !canonical_seed(v) && encode_seed(decode_seed(v)) == v % recipe_count,
              "Seed " + seed_text(v) + " means its value mod recipe_count");
    }
    static_assert(canonical_seed(recipe_count - 1) && !canonical_seed(recipe_count),
                  "canonical bound");
    // Version 1 keeps revision 6's numbers, version 2 has revision 9's.
    check(parse_recipe("0xffffffff") == decode_seed(0xffffffffU % 297'888U) &&
              parse_recipe("0xffffffff", 2) == decode_seed(0xffffffffU) &&
              parse_recipe(seed_text(recipe_count_r6 + 2784)) == zstd9 &&
              parse_recipe(seed_text(recipe_count_r6 + 2784), 2) ==
                  parse_recipe("solid/zstd-9/g1-r0/frame-whole/block-4MiB") &&
              parse_recipe("0x0000ae0") == zstd9 && parse_seed_text("0x400000") == 0x400000U,
          "every 0x value parses");
    for (const auto *bad : {"solid/lzma2-9-SDK/g1-r0/frame-whole",
                            "solid/lzma2-9-sdk-sdk/g1-r0/frame-whole",
                            "solid/lzma2-9sdk/g1-r0/frame-whole",
                            "solid/lzma2-9-sdk-dict128MiB/g1-r0/frame-whole",
                            "solid/lzma2-9-sdke/g1-r0/frame-whole",
                            "solid/lzma2-9/g1-r0/frame-whole-sdk",
                            "solid/lzma2-9/g1-r0/frame-whole/sdk",
                            "solid/zstd-9-sdk/g1-r0/frame-whole",
                            "solid/lzma2-0-sdk/g1-r0/frame-whole",
                            "solid/lzma2-sdk/g1-r0/frame-whole",
                            "solid/zstd-09/g1-r0/frame-whole",
                            "solid/zstd-9/g1-r1/frame-whole",
                            "solid/zstd-9/g9-r0/frame-whole",
                            "solid/zstd-20/g1-r0/frame-whole",
                            "solid/zstd-9e/g1-r0/frame-whole",
                            "solid/zstd-9-dict128MiB/g1-r0/frame-whole",
                            "solid/zstd-9/g1-r0/frame-1GiB",
                            "solid/zstd-9/g1-r0/frame-1024MiB",
                            "solid/zstd-9/g1-r0/frame-32MiB/dedup/dedup",
                            "solid/zstd-9/g2-r4/frame-whole",
                            " solid/zstd-9/g1-r0/frame-whole",
                            "",
                            "0x",
                            "0X2400",
                            "0xA400",
                            "0x123456789",
                            "0x-1",
                            "0x 1",
                            "x2400",
                            "2400",
                            "solid/zstd-9/g1-r0/frame-whole/X86",
                            "solid/zstd-9/g1-r0/frame-whole/x86/dedup",
                            "solid/zstd-9/g1-r0/frame-whole/x86/x86",
                            "solid/zstd-9/g1-r0/frame-whole/x64",
                            "solid/zstd-9/g1-r0/frame-whole/dedupx86",
                            "solid/zstd-9/g1-r0/frame-whole//x86",
                            "solid/zstd-9/g1-r0/frame-whole/STORE",
                            "solid/zstd-9/g1-r0/frame-whole/store/x86",
                            "solid/zstd-9/g1-r0/frame-whole/store/dedup",
                            "solid/zstd-9/g1-r0/frame-whole/store/store",
                            "solid/zstd-9/g1-r0/frame-whole//store"}) {
        check(!parse_recipe(bad), std::string{"recipe refused: "} + bad);
    }
}

void tier_tests() {
    const std::vector<std::pair<std::string_view, std::string_view>> want{
        {"smallest", "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86"},
        {"smaller", "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86/store"},
        {"medium", "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store"},
        {"faster", "solid/zstd-15/g1-r0/frame-32MiB/dedup/x86/store"},
        {"fastest", "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86/store"}};
    const auto table = tiers();
    check(table.size() == want.size(), "five tiers");
    for (std::size_t i = 0; i < std::min(table.size(), want.size()); ++i) {
        check(table[i].name == want[i].first && table[i].recipe == want[i].second,
              "tier " + std::string{want[i].first} + " recipe");
        check(solid::parse_recipe(table[i].recipe).has_value(), "tier recipe parses");
        const auto found = find_tier(want[i].first);
        check(found && found->recipe == want[i].second,
              "find_tier finds " + std::string{want[i].first});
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
        const auto by_seed =
            r ? solid::parse_recipe(solid::seed_text(solid::encode_seed(*r))) : std::nullopt;
        check(r && by_seed && solid::trailer_level(*r) == levels[i] &&
                  solid::trailer_level(*by_seed) == levels[i],
              "tier " + std::string{table[i].name} + " trailer level");
    }
    const auto other = solid::parse_recipe("solid/zstd-9/g1-r0/frame-32MiB");
    check(other && solid::trailer_level(*other) == solid::default_trailer_level,
          "other recipes get the default trailer level");
    check(find_tier(default_tier).has_value(), "the default tier exists");
    for (const auto &[old_name, new_name] : std::vector<std::pair<std::string, std::string>>{
             {"small", "smallest"}, {"middle", "smaller"}, {"fast", "medium"}}) {
        const auto r = find_tier(old_name);
        check(!r && r.error().code == ErrorCode::invalid_argument &&
                  r.error().message.find("`" + new_name + "`") != std::string::npos,
              "old tier name " + old_name + " points to " + new_name);
    }
    for (const auto *bad : {"Medium", "", "medium ", "faste"}) {
        check_code(find_tier(bad), ErrorCode::invalid_argument,
                   std::string{"unknown tier: "} + bad);
    }
}

// resolve_recipe: what packing would record, for the GUI's tier / Seed fields.
void resolve_tests() {
    constexpr std::uint32_t medium_seed =
        0x48565; // ((209 x 6 + 2) x 2 + 1) x 29 + 74 472 + 148 944
    const auto medium = find_tier("medium");
    check(medium.has_value(), "the medium tier exists");
    if (!medium) {
        return;
    }
    const auto by_tier = resolve_recipe(medium->recipe);
    check(by_tier && by_tier->recipe == medium->recipe && by_tier->recipe_seed == medium_seed &&
              !by_tier->given_seed,
          "resolve a tier's recipe");
    const auto by_seed = resolve_recipe("0x48565");
    check(by_seed && by_seed->recipe == medium->recipe && by_seed->recipe_seed == medium_seed &&
              by_seed->given_seed == medium_seed,
          "resolve its canonical Seed");
    const auto other = resolve_recipe(solid::seed_text(medium_seed + solid::recipe_count));
    check(other && other->recipe == medium->recipe && other->recipe_seed == medium_seed &&
              other->given_seed == medium_seed + solid::recipe_count,
          "a non-canonical Seed resolves to the canonical one");
    const auto top = resolve_recipe("0xffffffff");
    check(top && top->recipe_seed == 0xffffffffU % solid::recipe_count_r6 &&
              resolve_recipe("0xffffffff", 2)->recipe_seed == 0xffffffffU % solid::recipe_count &&
              top->given_seed == 0xffffffffU && resolve_recipe(top->recipe) &&
              resolve_recipe(top->recipe)->recipe_seed == top->recipe_seed,
          "every Seed value names a recipe");
    for (const auto &t : tiers()) {
        const auto r = resolve_recipe(t.recipe);
        check(r && resolve_recipe(solid::seed_text(r->recipe_seed)) &&
                  resolve_recipe(solid::seed_text(r->recipe_seed))->recipe == t.recipe,
              "tier " + std::string{t.name} + " Seed round trip");
    }
    Constraints fast;
    fast.fast_decode = true;
    const auto constrained = constrain_tier(*medium, fast);
    const auto fast_r = resolve_recipe(constrained ? std::string_view{constrained->recipe} : "");
    check(constrained && fast_r && fast_r->recipe == constrained->recipe &&
              fast_r->recipe_seed != medium_seed,
          "resolve a constrained tier's recipe");
    for (const auto *bad : {"", "0x", "0X1", "0xAB", "0x123456789", " 0x1", "medium",
                            "solid/zstd-9", "solid/zstd-9/g1-r0/frame-32MiB/x86/dedup"}) {
        check_code(resolve_recipe(bad), ErrorCode::invalid_argument,
                   std::string{"resolve refuses: "} + bad);
    }
}

// ADR-0013 amendment 2: the constraint rules (revision 2 since tier-fix-r1).
void constraint_tests() {
    check(constraint_rules_revision == 2, "constraint rules revision 2");
    // Revision 2's pack estimate covers the peak measured on India for a 1 GiB SDK frame
    // (holdout-r1: 4 305 158 144 bytes, revision 1 said 3 928 117 867), and one worker's
    // estimate covers the decoder of the check phase as well as the encoder.
    if (const auto whole = recipe_pack_memory("solid/lzma2-9e-sdk/g1-r0/frame-whole/dedup");
        whole) {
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
    const auto run = [&](std::string_view name, const Constraints &c) {
        return constrain_tier(tier(name), c);
    };
    const auto mib = [](std::uint64_t n) { return n << 20; };
    Constraints none;
    for (const auto &t : tiers()) {
        const auto r = constrain_tier(t, none);
        check(r && r->recipe == t.recipe && r->changes.empty(),
              "no constraint keeps " + std::string{t.name});
    }

    Constraints fast;
    fast.fast_decode = true;
    const auto medium = run("medium", fast);
    check(medium && medium->recipe == "solid/zstd-19/g1-r0/frame-128MiB/dedup/x86/store" &&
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
    check(smallest64 && smallest64->recipe == "solid/lzma2-9e-sdk/g1-r0/frame-64MiB/dedup/x86" &&
              smallest64->changes.size() == 2 && smallest64->changes[0].field == "frame" &&
              smallest64->changes[0].from == "whole" && smallest64->changes[0].to == "64MiB" &&
              smallest64->changes[1].field == "dictionary" &&
              smallest64->changes[1].from == "256MiB" && smallest64->changes[1].to == "preset",
          "max-extract 64 MiB: smallest gets 64 MiB frames and its dictionary within them");
    extract.max_extract_bytes = mib(200);
    const auto smaller200 = run("smaller", extract);
    check(smaller200 &&
              smaller200->recipe ==
                  "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-128MiB/dedup/x86/store" &&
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
    check(!tiny && tiny.error().code == ErrorCode::invalid_argument &&
              tiny.error().message.starts_with("max-extract:"),
          "max-extract below 16 MiB fails");

    Constraints both = fast;
    both.max_extract_bytes = mib(64);
    const auto medium64 = run("medium", both);
    check(medium64 && medium64->recipe == "solid/zstd-19/g1-r0/frame-64MiB/dedup/x86/store" &&
              medium64->changes.size() == 2,
          "fast-decode then max-extract");

    // Decode memory: the frame comes down until the estimate fits; one frame larger would not.
    const auto at256 =
        recipe_decode_memory("solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-256MiB/dedup");
    const auto whole = recipe_decode_memory(tier("smallest").recipe);
    check(at256 && whole && *at256 < *whole, "decode memory grows with the frame");
    if (at256) {
        Constraints decode;
        decode.max_decode_memory = *at256;
        const auto r = run("smallest", decode);
        check(r && r->recipe == "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-256MiB/dedup/x86" &&
                  r->changes.size() == 1 && r->changes[0].constraint == "max-decode-memory",
              "max-decode-memory lowers smallest to 256 MiB frames");
        decode.max_decode_memory = *at256 - 1;
        const auto r2 = run("smallest", decode);
        const auto m = r2 ? recipe_decode_memory(r2->recipe) : std::unexpected(r2.error());
        check(r2 && r2->recipe == "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-128MiB/dedup/x86" &&
                  m && *m <= *at256 - 1,
              "one byte less: 128 MiB frames and the dictionary within them");
    }
    Constraints decode_tiny;
    decode_tiny.max_decode_memory = mib(1);
    const auto dt = run("fastest", decode_tiny);
    check(!dt && dt.error().code == ErrorCode::invalid_argument &&
              dt.error().message.starts_with("max-decode-memory:"),
          "max-decode-memory too small fails");

    // Pack memory: the dictionary first, then the frame.
    const auto dict128 =
        recipe_pack_memory("solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-whole/dedup");
    const auto dict256 = recipe_pack_memory(tier("smallest").recipe);
    check(dict128 && dict256 && *dict128 < *dict256, "pack memory grows with the dictionary");
    if (dict128) {
        Constraints pack;
        pack.max_pack_memory = *dict128;
        const auto r = run("smallest", pack);
        check(r && r->recipe == "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-whole/dedup/x86" &&
                  r->changes.size() == 1 && r->changes[0].field == "dictionary",
              "max-pack-memory lowers the dictionary before the frame");
    }
    const auto preset_whole = recipe_pack_memory("solid/lzma2-9e-sdk/g1-r0/frame-whole/dedup");
    if (preset_whole) {
        Constraints pack;
        pack.max_pack_memory = *preset_whole - 1;
        const auto r = run("smallest", pack);
        const auto m = r ? recipe_pack_memory(r->recipe) : std::unexpected(r.error());
        check(r && r->recipe == "solid/lzma2-9e-sdk/g1-r0/frame-256MiB/dedup/x86" && m &&
                  *m <= *preset_whole - 1,
              "max-pack-memory lowers the frame once the dictionary is the preset's");
    }
    Constraints pack_tiny;
    pack_tiny.max_pack_memory = mib(1);
    const auto pt = run("fastest", pack_tiny);
    check(!pt && pt.error().code == ErrorCode::invalid_argument &&
              pt.error().message.starts_with("max-pack-memory:"),
          "max-pack-memory too small fails");

    for (const auto *bad : {"0x", "solid/none"}) {
        check_code(recipe_decode_memory(bad), ErrorCode::invalid_argument,
                   std::string{"decode memory of "} + bad);
        check_code(recipe_pack_memory(bad), ErrorCode::invalid_argument,
                   std::string{"pack memory of "} + bad);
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
    check(choose_jobs(0, 10, 4, 8).jobs == 1 &&
              choose_jobs(0, 10, 4, 8).limited_by == "memory_over_budget",
          "no budget: one worker");
    check(choose_jobs(25, 10, 4, 8).jobs == 2 && choose_jobs(25, 10, 4, 8).limited_by == "memory",
          "memory bound");
    check(choose_jobs(1000, 10, 4, 3).jobs == 3 &&
              choose_jobs(1000, 10, 4, 3).limited_by == "frames",
          "frame bound");
    check(choose_jobs(1000, 10, 4, 8).jobs == 4 &&
              choose_jobs(1000, 10, 4, 8).limited_by == "cores",
          "core bound");
    check(choose_jobs(1000, 10, 64, 64).jobs == 16 &&
              choose_jobs(1000, 10, 64, 64).limited_by == "cap",
          "cap of 16");
}

// The extraction warning rule (expansion-limits.md, the user's choice C: warn, do not refuse).
void expansion_tests() {
    constexpr std::uint64_t gib = std::uint64_t{1} << 30;
    check(!expansion_is_suspicious(gib - 1, 1), "below 1 GiB never warns");
    check(expansion_is_suspicious(gib, 1000) && !expansion_is_suspicious(gib, gib / 1000),
          "1 GiB warns only above 1000 times the archive");
    check(!expansion_is_suspicious(std::uint64_t{20} * gib, 2 * gib),
          "a normal ratio of 10 does not warn");
    check(expansion_is_suspicious(std::numeric_limits<std::uint64_t>::max(), 1) &&
              expansion_is_suspicious(gib, 0),
          "the largest total and an empty archive warn without overflow");
}

void header_tests() {
    // Frozen format version 1 (ADR-0014, ADR-0017): magic, version 1, flags 0, trailer level 19.
    const auto h = solid::header(19);
    const std::vector<unsigned char> want{'S', 'E', 'E', 'D', 'A', 'R', 'C', '1', 1, 0, 0,
                                          0,   0,   0,   0,   0,   19,  0,   0,   0, 0, 0,
                                          0,   0,   0,   0,   0,   0,   0,   0,   0, 0};
    check(std::ranges::equal(
              h, want,
              [](std::byte a, unsigned char b) { return std::to_integer<unsigned char>(a) == b; }),
          "header bytes");
    check(solid::check_header(h) == 19U, "the header gives its trailer level");
    auto bad = h;
    bad[12] = std::byte{1}; // the pre-freeze experimental flag
    const auto experimental = solid::check_header(bad);
    check_code(experimental, ErrorCode::unsupported_feature, "a pre-freeze experimental header");
    check(!experimental &&
              experimental.error().message.find("experimental archive") != std::string::npos,
          "the pre-freeze archive is named, not called corrupt");
    bad = h;
    bad[12] = std::byte{2}; // a flag no version defines
    check_code(solid::check_header(bad), ErrorCode::unsupported_feature, "an unknown header flag");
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

// Against the plain reading of its rule: one path after the other over the whole index.
void pick_tests() {
    solid::Index index;
    index.frames.resize(9);
    std::uint32_t frame = 0;
    for (const char *path :
         {"a", "a b/x", "a.txt", "b/c", "b/c.d/e", "b/cc/e", "b/d/e/f", "文/件"}) {
        solid::Entry entry;
        entry.path = path;
        entry.frame = frame++;
        entry.frames = frame == 8 ? 2 : 1;
        index.entries.push_back(std::move(entry));
    }
    index.directories = {"b/empty", "e/m/p", "z"};
    const std::vector<std::vector<std::string>> selections{{"a"},
                                                           {"a b"},
                                                           {"b"},
                                                           {"b/c"},
                                                           {"b/c/"},
                                                           {"b/d/e//"},
                                                           {"b", "b/c"},
                                                           {"a", "a"},
                                                           {"a", "a/"},
                                                           {"e"},
                                                           {"e/m", "z"},
                                                           {"文", "a.txt"},
                                                           {"b/d/e/f"},
                                                           {"b/c."},
                                                           {"c"},
                                                           {""},
                                                           {"/"},
                                                           {"/a"},
                                                           {"a", "", "q"},
                                                           {"a", "q", ""},
                                                           {"q", "b", "r"},
                                                           {"b//c"},
                                                           {"a/a"},
                                                           {"文/"},
                                                           {"b/c.d", "b/d", "e/m/p"}};
    for (const auto &paths : selections) {
        std::vector<char> files(index.entries.size()), directories(index.directories.size());
        std::string problem;
        for (const auto &given : paths) {
            auto want = given;
            while (want.ends_with('/')) {
                want.pop_back();
            }
            const auto mark = [&want](const std::string &path, char &flag) {
                const bool hit = path == want || path.starts_with(want + '/');
                flag = hit ? 1 : flag;
                return hit;
            };
            bool found = false;
            for (std::size_t i = 0; i < files.size(); ++i) {
                found = mark(index.entries[i].path, files[i]) || found;
            }
            for (std::size_t i = 0; i < directories.size(); ++i) {
                found = mark(index.directories[i], directories[i]) || found;
            }
            if (want.empty()) {
                problem = "an empty path selects nothing: '" + given + "'";
                break;
            }
            if (!found) {
                problem = "not in the archive: " + given;
                break;
            }
        }
        const auto picked = solid::pick(index, paths);
        const auto name =
            "selection of " + paths.front() + " and " + std::to_string(paths.size() - 1) + " more";
        if (!problem.empty()) {
            check(!picked && picked.error().code == ErrorCode::invalid_argument &&
                      picked.error().message == problem,
                  name + " is refused");
            continue;
        }
        std::vector<char> frames(index.frames.size());
        for (std::size_t i = 0; i < files.size(); ++i) {
            for (std::uint32_t f = 0; files[i] != 0 && f < index.entries[i].frames; ++f) {
                frames[index.entries[i].frame + f] = 1;
            }
        }
        check(picked && picked->files == files && picked->directories == directories &&
                  picked->frames == frames,
              name);
    }
    const auto all = solid::pick(index, {});
    check(all && std::ranges::count(all->files, 1) == 8 &&
              std::ranges::count(all->directories, 1) == 3 &&
              std::ranges::count(all->frames, 1) == 9,
          "no path selects everything");
}
} // namespace
} // namespace solid_test

int main(int argc, char **argv) {
    using namespace solid_test;
    try {
        recipe_tests();
        tier_tests();
        resolve_tests();
        constraint_tests();
        grouping_tests();
        job_tests();
        header_tests();
        expansion_tests();
        filter_tests(nullptr);
        remove_plan_tests();
        pick_tests();
#if defined(_WIN32) || defined(__linux__)
        const bool many = argc == 3 && std::string_view{argv[2]} == "many";
        const bool in_place = argc == 3 && std::string_view{argv[2]} == "in_place";
        const bool salvage = argc == 3 && std::string_view{argv[2]} == "salvage";
        const bool volumes = argc == 3 && std::string_view{argv[2]} == "volumes";
        const bool recovery = argc == 3 && std::string_view{argv[2]} == "recovery";
        const bool encryption = argc == 3 && std::string_view{argv[2]} == "encryption";
        const bool photos = argc == 3 && std::string_view{argv[2]} == "photos";
        const bool seeds = argc == 3 && std::string_view{argv[2]} == "encryption_seeds";
        if (seeds) { // for fuzz/corpus/encrypted; not a test
            write_encryption_seeds(fs::absolute(fs::path{argv[1]}));
            return failures == 0 ? 0 : 1;
        }
        if (argc != 2 && !many && !in_place && !salvage && !volumes && !recovery && !encryption &&
            !photos) {
            std::cerr
                << "usage: seedarc_solid_tests WORK_DIR "
                   "[many|in_place|salvage|volumes|recovery|photos|encryption|encryption_seeds]\n";
            return 2;
        }
        const auto work =
            fs::absolute(fs::path{argv[1]}) / ("solid-" + test_fixture::unique_suffix());
        fs::create_directories(work);
        // An exception in one group is a failure, but the work tree is still removed (REV-002 3.3).
        try {
            if (many) {
                many_files_tests(work);
            } else if (in_place) {
                append_in_place_tests(work);
            } else if (salvage) {
                salvage_tests(work);
            } else if (volumes) {
                volume_tests(work);
            } else if (recovery) {
                recovery_tests(work);
            } else if (photos) {
                photo_tests(work);
            } else if (encryption) {
                encryption_tests(work);
                encryption_write_tests(work);
                encryption_outer_tests(work);
            } else {
                archive_tests(work);
                filter_tests(&work);
                store_tests(work);
                dedup_tests(work);
                deep_tests(work);
                split_tests(work);
                parallel_decode_tests(work);
                generation_tests(work);
                splice_tests(work);
                remove_tests(work);
                format_2_tests(work);
                move_2_tests(work);
                name_taken_tests(work);
                input_file_tests(work);
                input_names_tests(work);
                progress_tests(work);
            }
        } catch (const std::exception &e) {
            std::cerr << "FAIL: exception: " << e.what() << '\n';
            ++failures;
        }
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
