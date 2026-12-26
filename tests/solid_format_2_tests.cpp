// SPDX-License-Identifier: GPL-3.0-or-later
// Format version 2 (ADR-0030): the container, content fingerprints, front tables, empty archives,
// additions, small blocks (ADR-0032) and refusals.
#include "codec/lzma_sdk.hpp"
#include "codec/sha256.hpp"
#include "codec/solid.hpp"
#include "solid/container_v2.hpp"
#include "solid_test_support.hpp"

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
using Bytes = std::vector<std::byte>;
constexpr const char *zstd_recipe = "solid/zstd-3/g1-r0/frame-16MiB";

Bytes bytes_of(const fs::path &path) {
    const auto chars = read_all(path);
    const auto view = std::as_bytes(std::span{chars});
    return {view.begin(), view.end()};
}

PackOptions options_2(std::string recipe, std::optional<bool> tables = std::nullopt) {
    auto o = pack_options(std::move(recipe), 1);
    o.format = 2;
    o.front_tables = tables;
    return o;
}

// The whole check `verify` makes, in memory.
std::expected<void, seedarc::Error> verify_bytes(std::span<const std::byte> bytes) {
    auto a = solid::open_archive_bytes(bytes);
    if (!a) {
        return std::unexpected(a.error());
    }
    return solid::visit_archive(*a,
                                [](const solid::Entry &, std::span<const std::byte>, solid::Piece)
                                    -> std::expected<void, seedarc::Error> { return {}; },
                                {});
}

std::string print_of(const fs::path &archive, std::size_t generation) {
    const auto d = describe_archive(archive);
    return d && generation < d->generations.size() ? d->generations[generation].content_fingerprint
                                                   : "none";
}

// Two spellings of "nothing" must not compare equal in a test.
bool same_print(const std::string &a, const std::string &b) { return a.size() == 64 && a == b; }

void replace_le(Bytes &bytes, std::size_t at, std::uint64_t value, int width) {
    Bytes v;
    solid::put(v, value, width);
    std::ranges::copy(v, bytes.begin() + static_cast<std::ptrdiff_t>(at));
}

void hash_tests() {
    const auto hex = [](const seedarc::experimental::codec::Sha256Digest &d) {
        std::string out;
        for (const auto b : d) {
            constexpr std::string_view digits = "0123456789abcdef";
            out += digits[std::to_integer<std::size_t>(b >> 4)];
            out += digits[std::to_integer<std::size_t>(b & std::byte{15})];
        }
        return out;
    };
    const std::string_view a = "a", bc = "bc";
    check(hex(codec::sha256({})) ==
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "SHA-256 of nothing");
    check(hex(codec::sha256({std::as_bytes(std::span{a}), std::as_bytes(std::span{bc})})) ==
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "SHA-256 of abc in two parts");
}

// Every codec setting's frame decodes with the dictionary recorded for it, also where that is
// smaller than the frame.
void dictionary_tests() {
    const auto big = blocks(std::size_t{5} << 19, 11); // 2.5 MiB: above the lowest presets'
    const auto input = std::as_bytes(std::span{big});
    std::size_t tried = 0, smaller = 0;
    // One recipe per codec setting: the step between settings is 6 frame codes x 2 x 29 plans.
    constexpr std::uint32_t step = solid::recipe_count_r4 / solid::codec_setting_count;
    for (std::uint32_t s = 0; s < solid::codec_setting_count; ++s) {
        const auto f = solid::decode_seed(s * step).fields;
        // Dictionary codes above 0 are at least 128 MiB, so all alike here: only the first.
        if (f.dict_code > 1 || (f.dict_code == 1 && f.level != 5)) {
            continue;
        }
        const auto facts = solid::frame_facts(f, 0, big.size());
        const auto frame =
            f.encoder == solid::encoder_sdk
                ? codec::compress_lzma2_sdk(f.level, f.extreme, solid::dict_size(f), input)
                : codec::compress_solid_codec(f.codec, f.level, input, f.extreme,
                                              solid::dict_size(f));
        Bytes out(big.size());
        const bool ok =
            frame &&
            codec::decompress_solid_codec(f.codec, *frame, out, {}, facts.dictionary).has_value();
        check(ok && std::ranges::equal(out, input),
              "decodes with the recorded dictionary: setting " + std::to_string(s));
        ++tried;
        smaller += facts.dictionary < big.size() ? 1 : 0;
    }
    check(tried > 50 && smaller >= 5, "dictionaries tried, some smaller than the frame");
    // One that looks back further than recorded is refused.
    const auto once = noise(std::size_t{1} << 20, 5);
    std::vector<char> twice = once;
    twice.insert(twice.end(), once.begin(), once.end());
    for (const std::uint32_t c : {codec::solid_zstd, codec::solid_lzma2}) {
        const auto frame = codec::compress_solid_codec(c, 6, std::as_bytes(std::span{twice}));
        Bytes out(twice.size());
        check(frame && !codec::decompress_solid_codec(c, *frame, out, {}, 1U << 19),
              "a frame that needs more than its recorded dictionary is refused");
    }
}

void round_trip_tests(const fs::path &work) {
    const auto tree = work / "v2-tree";
    make_tree(tree);
    write_all(tree / "bin" / "tool.exe", x86_image(Head::pe_x64, 200'000, 3));
    fs::create_directories(tree / "empty" / "inner");
    const auto want = snapshot(tree);
    int n = 0;
    for (const std::string &recipe :
         {std::string{zstd_recipe}, std::string{"solid/lzma2-1/g4-r2/frame-16MiB/dedup"},
          std::string{"solid/lzma2-1-sdk/g1-r0/frame-16MiB/dedup/x86"},
          std::string{"solid/zstd-3/g2-r0/frame-16MiB/dedup/store"},
          std::string{find_tier("fastest")->recipe}}) {
        const auto name = "v2-" + std::to_string(n++);
        const auto off = work / (name + "-off.sarc"), on = work / (name + "-on.sarc"),
                   noted = work / (name + "-noted.sarc"), jobs = work / (name + "-jobs.sarc");
        const auto r = pack_tree(tree, off, options_2(recipe, false));
        check(r.has_value(), "v2 packs: " + recipe + (r ? "" : ": " + r.error().message));
        check(pack_tree(tree, on, options_2(recipe, true)).has_value(), "v2 packs with tables");
        auto with_note = options_2(recipe, true);
        with_note.added_time = -5;
        with_note.note = "说明";
        with_note.jobs = 4;
        check(pack_tree(tree, noted, with_note).has_value(), "v2 packs with a note");
        auto more_jobs = options_2(recipe, true);
        more_jobs.jobs = 4;
        check(pack_tree(tree, jobs, more_jobs).has_value() && read_all(jobs) == read_all(on),
              "v2 bytes do not depend on the worker count: " + recipe);
        for (const auto &archive : {off, on, noted}) {
            const auto v = verify_archive(archive);
            check(v.has_value(), "v2 verifies: " + recipe + (v ? "" : ": " + v.error().message));
            const auto out = work / (name + "-out");
            check(extract_archive(archive, out).has_value(), "v2 extracts: " + recipe);
            check_same_tree(snapshot(out), want, "v2 round trip: " + recipe);
            fs::remove_all(out);
        }
        check(same_print(print_of(off, 0), print_of(on, 0)) &&
                  print_of(on, 0) == print_of(noted, 0),
              "tables, time and note keep the fingerprint: " + recipe);
        const auto d = describe_archive(noted);
        check(d && d->format_version == 2 && d->experimental && d->generations.size() == 1 &&
                  d->generations[0].front_tables && d->generations[0].added_time == -5 &&
                  d->generations[0].note == "说明",
              "v2 describe");
        // The same Seed gives version 1's frames.
        const auto one = work / (name + "-one.sarc");
        check(pack_tree(tree, one, pack_options(recipe, 1)).has_value(), "v1 packs");
        const auto a = bytes_of(off), b = bytes_of(one);
        const auto v2 = solid::open_archive_bytes(a), v1 = solid::open_archive_bytes(b);
        bool same = v1 && v2 && v1->index.frames.size() == v2->index.frames.size() &&
                    v1->index.entries == v2->index.entries;
        for (std::size_t f = 0; same && f < v1->index.frames.size(); ++f) {
            const auto &x = v1->index.frames[f];
            const auto &y = v2->index.frames[f];
            same = x.stored == y.stored &&
                   std::ranges::equal(std::span{b}.subspan(x.offset, x.stored),
                                      std::span{a}.subspan(y.offset, y.stored));
        }
        check(same, "v2 frames are v1's: " + recipe);
    }
    // The default for the tables: from an average of 32 KiB on.
    for (const std::size_t size : {std::size_t{32767}, std::size_t{32768}}) {
        const auto dir = work / ("v2-average-" + std::to_string(size));
        write_all(dir / "a", noise(size, 1));
        write_all(dir / "b", noise(size, 2));
        const auto archive = work / ("v2-average-" + std::to_string(size) + ".sarc");
        const auto packed = pack_tree(dir, archive, options_2(zstd_recipe));
        const auto d = describe_archive(archive);
        check(packed && d && d->generations[0].front_tables == (size == 32768),
              "default front tables at an average of " + std::to_string(size));
    }
    // Time and path are content.
    const auto base = work / "v2-times", other = work / "v2-times-2.sarc";
    write_all(base / "f", text("x", 10));
    const auto first = work / "v2-times-1.sarc";
    check(pack_tree(base, first, options_2(zstd_recipe)).has_value(), "v2 times 1");
    fs::last_write_time(base / "f", fs::last_write_time(base / "f") - std::chrono::hours{1});
    check(pack_tree(base, other, options_2(zstd_recipe)).has_value(), "v2 times 2");
    check(print_of(first, 0) != print_of(other, 0), "a modification time is in the fingerprint");
}

void split_file_tests(const fs::path &work) {
    const auto tree = work / "v2-split";
    const auto big = blocks((std::size_t{33} << 20) + 5, 21);
    write_all(tree / "a.bin", big);
    write_all(tree / "copy.bin", big);
    write_all(tree / "small.txt", text("small ", 50));
    const auto archive = work / "v2-split.sarc";
    const auto r =
        pack_tree(tree, archive, options_2("solid/zstd-1/g1-r0/frame-16MiB/dedup", true));
    check(r && r->split_files == 2, "v2 splits a large file");
    check(verify_archive(archive).has_value(), "v2 split verifies, tables included");
    const auto image = bytes_of(archive);
    auto a = solid::open_archive_bytes(image);
    check(a && a->index.additions[0].table_bytes.size() == a->index.frames.size() &&
              a->index.entries[1].frame == a->index.entries[0].frame,
          "v2 split: a table per frame, the copy an alias");
    // The tables must agree with the pieces really there.
    if (a) {
        const std::vector<std::uint32_t> wrong(a->index.frames.size(), 1);
        check_code(solid::check_front_tables(solid::reader_of(*a), a->index, wrong, {}),
                   ErrorCode::integrity_error, "v2 tables hold each piece's CRC32C");
    }
    const auto out = work / "v2-split-out";
    check(extract_archive(archive, out).has_value(), "v2 split extracts");
    check_same_tree(snapshot(out), snapshot(tree), "v2 split round trip");
}

void addition_tests(const fs::path &work) {
    const auto nothing = work / "v2-nothing", one = work / "v2-one", two = work / "v2-two",
               dirs = work / "v2-dirs";
    fs::create_directories(nothing);
    write_all(one / "a" / "1.txt", text("one ", 100));
    fs::create_directories(one / "later");
    write_all(two / "later" / "2.bin", noise(80'000, 9));
    fs::create_directories(dirs / "a"); // holds a file already
    fs::create_directories(dirs / "new" / "x");
    const auto p0 = work / "v2-p0.sarc", p1 = work / "v2-p1.sarc", p2 = work / "v2-p2.sarc",
               p3 = work / "v2-p3.sarc", bad = work / "v2-bad.sarc";
    check_code(pack_tree(nothing, bad, options_2(zstd_recipe)), ErrorCode::invalid_argument,
               "an empty input is refused by default");
    auto empty = options_2(zstd_recipe);
    empty.allow_empty = true;
    empty.front_tables = true; // no frames: no tables either
    check(pack_tree(nothing, p0, empty).has_value(), "an empty archive");
    check(verify_archive(p0).has_value() && fs::file_size(p0) < 400, "the empty archive verifies");
    const auto out0 = work / "v2-out0";
    check(extract_archive(p0, out0) && snapshot(out0).empty(), "the empty archive extracts");
    auto more = pack_options("", 1);
    more.front_tables = true;
    check(append_tree(p0, one, p1, more).has_value(), "append to an empty archive");
    more.front_tables = false;
    more.note = "second";
    const auto r2 = append_tree(p1, two, p2, more);
    check(r2 && r2->generation == 2, "append again");
    more.front_tables.reset();
    more.note.clear();
    check(append_tree(p2, dirs, p3, more).has_value(), "append only empty directories");
    check_code(append_tree(p3, dirs, bad, more), ErrorCode::invalid_argument, "nothing new");
    check_code(append_tree(p3, one, bad, more), ErrorCode::output_conflict, "a path twice");
    check(verify_archive(p3).has_value(), "four additions verify");
    // Older bytes and fingerprints stay; cutting an addition off gives the archive before it.
    const auto b0 = bytes_of(p0), b1 = bytes_of(p1), b2 = bytes_of(p2), b3 = bytes_of(p3);
    const auto starts = [](const Bytes &whole, const Bytes &part) {
        return whole.size() > part.size() &&
               std::ranges::equal(std::span{whole}.first(part.size()), part);
    };
    check(starts(b1, b0) && starts(b2, b1) && starts(b3, b2), "append keeps every old byte");
    check(same_print(print_of(p3, 1), print_of(p1, 1)) && print_of(p3, 0) == print_of(p0, 0) &&
              print_of(p3, 3) != print_of(p3, 2),
          "append keeps the older fingerprints");
    const auto listing = list_archive(p3);
    check(listing && listing->files.size() == 2 &&
              listing->empty_directories == std::vector<std::string>{"new/x"},
          "a directory something came into is no longer listed");
    const auto out = work / "v2-out3";
    check(extract_archive(p3, out).has_value(), "additions extract");
    const auto got = snapshot(out);
    check(got.contains("a/1.txt") && got.contains("later/2.bin") && got.contains("new/x/") &&
              got.size() == 6,
          "additions round trip");
    // Any torn append is refused, at every length.
    bool refused = true;
    for (auto n = b2.size() + 1; n < b3.size(); ++n) {
        refused = refused && !solid::open_archive_bytes(std::span{b3}.first(n));
    }
    check(refused, "a torn append never opens");
    // Rebuilt as one addition.
    const auto c = work / "v2-consolidated.sarc";
    check(consolidate_archive(p3, c, pack_options("", 1)).has_value(), "v2 consolidates");
    const auto d = describe_archive(c);
    check(d && d->format_version == 2 && d->generations.size() == 1 && d->files == 2,
          "consolidating keeps the version");
    // Version 2's options need version 2.
    auto wrong = pack_options(zstd_recipe, 1);
    wrong.front_tables = true;
    check_code(pack_tree(one, bad, wrong), ErrorCode::invalid_argument, "tables need version 2");
    auto note = options_2(zstd_recipe);
    note.note = "\xff";
    check_code(pack_tree(one, bad, note), ErrorCode::invalid_argument, "a note must be UTF-8");
    check(!fs::exists(bad) && !leftovers(work), "refusals leave nothing");
}

// ADR-0032: files share a frame up to 1 or 4 MiB, or not at all; larger ones have their own.
void small_block_tests(const fs::path &work) {
    constexpr std::size_t mib = std::size_t{1} << 20;
    const auto tree = work / "v2-blocks";
    write_all(tree / "a1.bin", blocks(600'000, 1));
    write_all(tree / "a2.bin", blocks(mib - 600'000, 2)); // fills 1 MiB exactly
    write_all(tree / "a3.txt", text("one more ", 10));
    write_all(tree / "b-empty", {});
    write_all(tree / "b-full.bin", blocks(mib, 3));
    write_all(tree / "b-over.bin", blocks(mib + 1, 4)); // one frame of its own
    write_all(tree / "b-over2.bin", blocks(mib + 1, 4));
    write_all(tree / "c-copy.txt", text("one more ", 10));
    write_all(tree / "d-empty", {});
    write_all(tree / "d-empty2", {});
    write_all(tree / "e-limit.bin", blocks(16 * mib, 5));     // the frame limit: one frame
    write_all(tree / "e-split.bin", blocks(16 * mib + 1, 6)); // two
    write_all(tree / "f.png", noise(3 * mib / 2, 7));
    write_all(tree / "g.exe", x86_image(Head::pe_x64, 200'000, 3));
    const auto want = snapshot(tree);
    const auto pack = [&](const std::string &name, const std::string &recipe, unsigned jobs) {
        auto o = options_2(recipe, true);
        o.jobs = jobs;
        const auto r = pack_tree(tree, work / name, o);
        check(r.has_value(), "blocks: packs " + recipe + (r ? "" : ": " + r.error().message));
        check(r && r->front_table_bytes > 0, "blocks: the tables' size is reported");
    };
    const auto frame_of = [](const solid::Index &m, std::string_view path) {
        const auto e = std::ranges::find(m.entries, path, &solid::Entry::path);
        return e == m.entries.end() ? UINT32_MAX : e->frame;
    };
    for (const std::string &block :
         {std::string{"4MiB"}, std::string{"1MiB"}, std::string{"file"}}) {
        for (const auto &[head, tail] :
             {std::pair{"solid/zstd-1/g1-r0/frame-16MiB/block-", "/dedup/x86/store"},
              std::pair{"solid/zstd-1/g4-r2/frame-16MiB/block-", ""},
              std::pair{"solid/lzma2-1-sdk/g1-r0/frame-16MiB/block-", "/dedup"}}) {
            const auto recipe = head + block + tail;
            pack("v2-bl.sarc", recipe, 1);
            pack("v2-bl4.sarc", recipe, 4);
            check(read_all(work / "v2-bl.sarc") == read_all(work / "v2-bl4.sarc"),
                  "blocks: the same with 4 jobs: " + recipe);
            const auto v = verify_archive(work / "v2-bl.sarc");
            check(v.has_value(), "blocks: verifies, tables included: " + recipe +
                                     (v ? "" : ": " + v.error().message));
            const auto out = work / "v2-bl-out";
            check(extract_archive(work / "v2-bl.sarc", out).has_value(), "blocks: extracts");
            check_same_tree(snapshot(out), want, "blocks: round trip " + recipe);
            fs::remove_all(out);
            const auto image = bytes_of(work / "v2-bl.sarc");
            const auto a = solid::open_archive_bytes(image);
            check(a.has_value(), "blocks: opens");
            if (a) {
                const auto &m = a->index;
                const auto shared = solid::shared_limit(m.generations[0].recipe.fields);
                std::vector<std::uint64_t> held(m.frames.size(), 0);
                for (const auto &e : m.entries) {
                    ++held[e.frame];
                }
                bool within = true;
                for (std::size_t f = 0; f < held.size(); ++f) {
                    const auto &frame = m.frames[f];
                    within = within && (frame.raw <= std::max<std::uint64_t>(shared, 1) ||
                                        held[f] <= 2); // a large file, perhaps with its copy
                }
                check(within, "blocks: only one large file per frame: " + recipe);
                check(frame_of(m, "e-split.bin") != frame_of(m, "e-limit.bin"),
                      "blocks: large files do not share");
                for (const auto &e : m.entries) {
                    check(e.frames == (e.path == "e-split.bin" ? 2U : 1U),
                          "blocks: only a file above the frame limit is split: " + e.path);
                }
            }
            fs::remove(work / "v2-bl.sarc");
            fs::remove(work / "v2-bl4.sarc");
        }
    }
    // Where frames begin, with one group and dedup.
    const auto frames = [&](const std::string &recipe) {
        pack("v2-bl.sarc", recipe, 2);
        const auto image = bytes_of(work / "v2-bl.sarc");
        fs::remove(work / "v2-bl.sarc");
        return solid::open_archive_bytes(image);
    };
    if (const auto a = frames("solid/zstd-1/g1-r0/frame-16MiB/block-1MiB/dedup"); a) {
        const auto &m = a->index;
        check(frame_of(m, "a1.bin") == frame_of(m, "a2.bin") &&
                  frame_of(m, "a3.txt") == frame_of(m, "a2.bin") + 1 &&
                  frame_of(m, "b-empty") == frame_of(m, "a3.txt") &&
                  frame_of(m, "b-full.bin") == frame_of(m, "a3.txt") + 1 &&
                  frame_of(m, "b-over.bin") == frame_of(m, "b-full.bin") + 1 &&
                  frame_of(m, "b-over2.bin") == frame_of(m, "b-over.bin") &&
                  frame_of(m, "c-copy.txt") == frame_of(m, "a3.txt"),
              "blocks: 1 MiB is filled exactly, one byte more has its own frame");
    }
    if (const auto a = frames("solid/zstd-1/g1-r0/frame-16MiB/block-file/dedup"); a) {
        const auto &m = a->index;
        std::set<std::uint32_t> own;
        for (const auto &e : m.entries) {
            if (e.size > 0) {
                own.insert(e.frame);
            }
        }
        check(own.size() == 9 && // 11 files with data, two of them copies
                  !own.contains(frame_of(m, "b-empty")) && !own.contains(frame_of(m, "d-empty")) &&
                  frame_of(m, "d-empty") == frame_of(m, "d-empty2") &&
                  m.frames[frame_of(m, "d-empty")].raw == 1,
              "blocks: every file with data by itself, empty ones in a row together");
    }

    // The option, version 1, and what append and consolidate take over.
    const auto first = work / "v2-bl-small", more = work / "v2-bl-more";
    write_all(first / "1.txt", text("one ", 50));
    write_all(first / "2.txt", text("two ", 50));
    write_all(more / "3.txt", text("three ", 50));
    write_all(more / "4.txt", text("four ", 50));
    const auto base = work / "v2-bl-base.sarc", next = work / "v2-bl-next.sarc",
               bad = work / "v2-bl-bad.sarc";
    const std::string plain = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
    const std::string filed = "solid/zstd-1/g1-r0/frame-16MiB/block-file/dedup";
    auto o = options_2(plain, false);
    o.small_blocks = SmallBlocks::file;
    const auto packed = pack_tree(first, base, o);
    check(packed && packed->recipe == filed && packed->frames == 2 &&
              packed->front_table_bytes == 0,
          "blocks: the option changes the recipe");
    o.format = 1;
    check_code(pack_tree(first, bad, o), ErrorCode::invalid_argument, "blocks: not in version 1");
    check_code(pack_tree(first, bad, pack_options(filed, 1)), ErrorCode::invalid_argument,
               "blocks: a recipe with them neither");
    o.format = 2;
    // A 0x value of revision 7: small blocks in version 2, its frozen meaning in version 1.
    const auto number = solid::seed_text(solid::encode_seed(*solid::parse_recipe(filed)));
    const auto as_1 = work / "v2-bl-seed1.sarc", as_2 = work / "v2-bl-seed2.sarc";
    const auto r1 = pack_tree(first, as_1, pack_options(number, 1));
    const auto r2 = pack_tree(first, as_2, options_2(number, false));
    check(r1 && r1->recipe == plain && r2 && r2->recipe == filed &&
              read_all(as_2) == read_all(base),
          "blocks: a Seed value means what it does in the archive's version");
    o.small_blocks = static_cast<SmallBlocks>(4);
    check_code(pack_tree(first, bad, o), ErrorCode::invalid_argument, "blocks: an unknown setting");
    check(!fs::exists(bad) && !leftovers(work), "blocks: refusals leave nothing");
    auto more_options = pack_options("", 1);
    auto r = append_tree(base, more, next, more_options);
    check(r && r->recipe_from_last && r->added.recipe == filed && r->added.frames == 2,
          "blocks: append keeps the last generation's recipe");
    fs::remove(next);
    r = append_tree(base, more, next, pack_options(plain, 1));
    check(r && !r->recipe_from_last && r->added.recipe == plain && r->added.frames == 1,
          "blocks: append with a recipe without them");
    check(verify_archive(next).has_value(), "blocks: additions with and without verify");
    const auto whole = work / "v2-bl-whole.sarc";
    const auto joined = consolidate_archive(base, whole, more_options);
    check(joined && joined->recipe_from_last && joined->packed.recipe == filed,
          "blocks: consolidate keeps the last generation's recipe");
    fs::remove(next);
    more_options.small_blocks = SmallBlocks::mib1;
    r = append_tree(base, more, next, more_options);
    check(r && !r->recipe_from_last &&
              r->added.recipe == "solid/zstd-1/g1-r0/frame-16MiB/block-1MiB/dedup",
          "blocks: append with them");
    const auto one = work / "v2-bl-one.sarc";
    check(pack_tree(first, one, pack_options(plain, 1)).has_value(), "blocks: a version 1 archive");
    check_code(append_tree(one, more, bad, more_options), ErrorCode::invalid_argument,
               "blocks: not appended to version 1");
    check_code(consolidate_archive(one, bad, more_options), ErrorCode::invalid_argument,
               "blocks: nor by consolidating it");
    const auto removed = work / "v2-bl-removed.sarc";
    const std::string gone = "1.txt";
    check(remove_from_archive(next, std::span{&gone, 1}, removed).has_value() &&
              verify_archive(removed).has_value(),
          "blocks: remove");

    // Frames that do not follow the recipe: a record claiming another block setting.
    const auto image = bytes_of(base);
    auto opened = solid::open_archive_bytes(image);
    check(opened.has_value(), "blocks: opens");
    if (opened) {
        auto m = opened->index;
        for (const auto block : {solid::block_none, solid::block_1mib, solid::block_4mib}) {
            m.generations[0].recipe.fields.block = block;
            const auto tail = solid::addition_tail(m);
            check(tail.has_value(), "blocks: crafted");
            if (tail) {
                Bytes changed(image.begin(),
                              image.begin() + static_cast<std::ptrdiff_t>(m.trailer_offset));
                changed.insert(changed.end(), tail->begin(), tail->end());
                check_code(verify_bytes(changed), ErrorCode::malformed_archive,
                           "blocks: frames of another setting are refused");
            }
        }
    }

    // Refused before anything is compressed when the index would be too large: 55 bytes a frame.
    if (opened) {
        check(solid::check_content_size(opened->index, 4'000'000).has_value(),
              "blocks: 4 million frames fit");
        const auto full = solid::check_content_size(opened->index, 5'000'000);
        check(!full && full.error().code == ErrorCode::resource_limit &&
                  full.error().message.contains("--block 1M"),
              "blocks: 5 million do not");
    }
}

void damage_tests(const fs::path &work) {
    const auto tree = work / "v2-damage", more = work / "v2-damage-2";
    write_all(tree / "a.txt", text("alpha ", 20));
    write_all(tree / "ab.txt", text("beta ", 20));
    write_all(more / "z", text("gamma ", 20));
    const auto first = work / "v2-d1.sarc", archive = work / "v2-d2.sarc";
    check(pack_tree(tree, first, options_2(zstd_recipe, true)).has_value(), "v2 damage: pack");
    auto options = pack_options("", 1);
    options.note = "n";
    options.front_tables = true;
    check(append_tree(first, more, archive, options).has_value(), "v2 damage: append");
    const auto image = bytes_of(archive);
    check(verify_bytes(image).has_value(), "v2 damage: the original verifies");
    std::size_t missed = 0;
    auto broken = image;
    for (std::size_t i = 0; i < image.size(); ++i) { // every byte of the archive
        broken[i] ^= std::byte{1} << (i % 8);
        missed += verify_bytes(broken) ? 1 : 0;
        broken[i] = image[i];
    }
    check(missed == 0, "v2: every changed byte is found, missed " + std::to_string(missed));
    // Footer fields with the checksum made right again.
    const auto at = image.size() - solid::footer_v2_bytes;
    const auto with_footer = [&](std::size_t field, std::uint64_t value, int width) {
        auto b = image;
        replace_le(b, at + field, value, width);
        replace_le(b, at + 32, crc32c(std::span{b}.subspan(at, 32)), 4);
        return b;
    };
    check_code(verify_bytes(with_footer(24, 4, 8)), ErrorCode::unsupported_feature,
               "an unknown feature is refused");
    check_code(verify_bytes(with_footer(20, 3, 4)), ErrorCode::unsupported_feature,
               "an unknown flag is refused");
    check_code(verify_bytes(with_footer(16, 0xffffffff, 4)), ErrorCode::malformed_archive,
               "an additional record of the wrong size is refused");
    check_code(verify_bytes(with_footer(8, 0, 8)), ErrorCode::malformed_archive,
               "an additional record in the header is refused");
    auto trailing = image;
    trailing.push_back(std::byte{0});
    check_code(verify_bytes(trailing), ErrorCode::malformed_archive, "bytes behind are refused");
}

// Archives whose records are whole but say something no writer says: made with the writer's own
// functions from an index changed on purpose.
void crafted_tests(const fs::path &work) {
    const auto tree = work / "v2-crafted";
    write_all(tree / "a", text("a ", 20));
    write_all(tree / "b", text("b ", 20));
    fs::create_directories(tree / "d");
    const auto archive = work / "v2-crafted.sarc";
    check(pack_tree(tree, archive, options_2(zstd_recipe, false)).has_value(), "v2 crafted: pack");
    const auto image = bytes_of(archive);
    const auto opened = solid::open_archive_bytes(image);
    if (!opened) {
        check(false, "v2 crafted: open");
        return;
    }
    const auto rebuilt = [&](const std::function<void(solid::Index &)> &change) {
        auto index = opened->index;
        change(index);
        const auto tail = solid::addition_tail(index);
        Bytes out(image.begin(),
                  image.begin() + static_cast<std::ptrdiff_t>(opened->index.trailer_offset));
        if (tail) {
            out.insert(out.end(), tail->begin(), tail->end());
        }
        return out;
    };
    check(rebuilt([](solid::Index &) {}) == image, "v2 crafted: unchanged is the same archive");
    const auto refused = [&](ErrorCode code, const std::string &what,
                             const std::function<void(solid::Index &)> &change) {
        check_code(verify_bytes(rebuilt(change)), code, "v2 refuses " + what);
    };
    using I = solid::Index;
    const auto bad = ErrorCode::malformed_archive;
    refused(bad, "another codec", [](I &m) { m.facts[0].codec = 2; });
    refused(bad, "another filter", [](I &m) { m.facts[0].filter = 1; });
    refused(bad, "a smaller dictionary", [](I &m) { m.facts[0].dictionary /= 2; });
    refused(bad, "a larger dictionary", [](I &m) { m.facts[0].dictionary = 1U << 30; });
    refused(ErrorCode::integrity_error, "another hash",
            [](I &m) { m.facts[0].sha256[3] ^= std::byte{1}; });
    refused(bad, "another group", [](I &m) { m.frames[0].group = 1; });
    refused(bad, "a longer frame", [](I &m) { ++m.frames[0].stored; });
    refused(bad, "an entry outside its frame", [](I &m) { m.entries[1].frame_offset = 9999; });
    refused(bad, "a frame number out of range", [](I &m) { m.entries[1].frame = 7; });
    refused(bad, "no frames for a file", [](I &m) { m.entries[1].frames = 0; });
    refused(bad, "sizes above 2^64", [](I &m) { m.entries[1].size = UINT64_MAX; });
    refused(ErrorCode::unsafe_path, "a path upwards", [](I &m) { m.entries[1].path = "../b"; });
    refused(bad, "a directory that is a file's", [](I &m) { m.additions[0].directories = {"a"}; });
    refused(bad, "directories out of order", [](I &m) { m.additions[0].directories = {"d", "c"}; });
    refused(bad, "nested empty directories",
            [](I &m) { m.additions[0].directories = {"d", "d/e"}; });
    refused(bad, "an addition that starts elsewhere",
            [](I &m) { ++m.generations[0].record_offset; });
    refused(bad, "a table list without tables", [](I &m) { m.additions[0].table_bytes = {40}; });
    refused(bad, "a note that is not UTF-8", [](I &m) { m.additions[0].note = "\xc0"; });
    // Prefixes make about 290 MB of paths fit in a small index: refused before they are built.
    refused(ErrorCode::resource_limit, "paths of more than 256 MiB together", [](I &m) {
        const std::string prefix(4000, 'p');
        auto e = m.entries[1];
        m.entries.clear();
        for (int i = 0; i < 72'000; ++i) {
            e.path = prefix + std::to_string(100'000 + i);
            m.entries.push_back(e);
        }
        m.generations[0].end_file = 72'000;
    });
}
} // namespace

void format_2_tests(const fs::path &work) {
    hash_tests();
    dictionary_tests();
    round_trip_tests(work);
    split_file_tests(work);
    addition_tests(work);
    small_block_tests(work);
    damage_tests(work);
    crafted_tests(work);
}
#endif
} // namespace solid_test
