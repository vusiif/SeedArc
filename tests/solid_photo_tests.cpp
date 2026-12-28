// SPDX-License-Identifier: GPL-3.0-or-later
// ADR-0038 (seed mapping revision 9): photo frames in archives of format version 2: which files
// they hold, the layout, round trips through everything that moves or rebuilds frames, and archives
// that break the rules. The codec by itself is in jpeg_tests.cpp.
#include "codec/jpeg.hpp"
#include "solid/container_v2.hpp"
#include "solid_test_support.hpp"

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
using Bytes = std::vector<std::byte>;
constexpr const char *photo_recipe = "solid/zstd-3/g1-r0/frame-16MiB/dedup/x86/store/jpeg";
const std::string secret = "photo";

std::vector<char> fixture(const std::string &name) {
    return read_all(fs::path{SEEDARC_JPEG_FIXTURES} / name);
}

PackOptions options_2(std::string recipe, std::optional<unsigned> jobs = 1) {
    auto o = pack_options(std::move(recipe), jobs);
    o.format = 2;
    return o;
}

template <class T> bool ok(const std::expected<T, seedarc::Error> &r, const std::string &what) {
    check(r.has_value(), "photos: " + what + (r ? "" : ": " + r.error().message));
    return r.has_value();
}

solid::Index index_of(const fs::path &archive, const std::optional<std::string> &password = {}) {
    ListOptions o;
    o.password = password;
    check(list_archive(archive, o).has_value(), "photos: lists");
    auto a = solid::open_archive(archive);
    return a ? a->index : solid::Index{};
}

void make_photos(const fs::path &root) {
    for (const auto &e : fs::directory_iterator(fs::path{SEEDARC_JPEG_FIXTURES})) {
        write_all(root / "photos" / e.path().filename(), read_all(e.path()));
    }
    write_all(root / "copy" / "again.jpg", fixture("baseline-420.jpg"));
    write_all(root / "a.txt", text("words before the photos ", 300));
    write_all(root / "z.txt", text("and behind them ", 300));
    write_all(root / "tool.exe", x86_image(Head::pe_x64, 60'000, 3));
    write_all(root / "empty.jpg", {});
    write_all(root / "not.jpg", text("only the name says so ", 100));
    auto png = noise(9000, 5);
    constexpr std::array<unsigned char, 16> head{0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
                                                 0,    0,    0,    0x0d, 0x49, 0x48, 0x44, 0x52};
    std::memcpy(png.data(), head.data(), head.size());
    write_all(root / "p.png", png);
}

void round_trip(const fs::path &archive, const fs::path &out,
                const std::map<std::string, std::vector<char>> &want, const std::string &what,
                const std::optional<std::string> &password = {}) {
    VerifyOptions v;
    v.password = password;
    v.jobs = 3;
    ok(verify_archive(archive, v), what + " verifies");
    ExtractOptions x;
    x.password = password;
    x.decode_jobs = 3;
    ok(extract_archive(archive, out, {}, x), what + " extracts");
    check_same_tree(snapshot(out), want, "photos: " + what + " round trip");
    fs::remove_all(out);
}

// Frames: ordinary groups, one frame per photo, then the stored files.
void check_layout(const solid::Index &m, const std::string &what) {
    std::map<std::uint32_t, std::vector<const solid::Entry *>> photos;
    std::size_t recompressed = 0, as_it_is = 0;
    for (const auto &e : m.entries) {
        if (e.group == solid::jpeg_group) {
            photos[e.frame].push_back(&e);
        }
    }
    int last = 0;
    for (std::size_t f = 0; f < m.frames.size(); ++f) {
        const auto &frame = m.frames[f];
        const int kind = frame.group == solid::jpeg_group    ? 1
                         : frame.group == solid::store_group ? 2
                                                             : 0;
        check(kind >= last, "photos: order of the groups: " + what);
        last = kind;
        if (kind != 1) {
            continue;
        }
        const bool codec_3 = m.facts[f].codec == codec::frame_codec_jpeg;
        (codec_3 ? recompressed : as_it_is) += 1;
        check(codec_3 ? frame.stored < frame.raw && m.facts[f].dictionary > 0
                      : frame.stored == frame.raw && m.facts[f].codec == 0 &&
                            m.facts[f].dictionary == 0,
              "photos: the facts of a frame: " + what);
        for (const auto *e : photos[static_cast<std::uint32_t>(f)]) {
            check(e->frame_offset == 0 && e->frames == 1 && e->size == frame.raw,
                  "photos: alone in its frame: " + e->path + ": " + what);
        }
    }
    check(recompressed >= 11 && as_it_is >= 1, "photos: both kinds of frame: " + what);
}

void layout_tests(const fs::path &work, const fs::path &tree) {
    const auto want = snapshot(tree);
    for (const std::string recipe :
         {photo_recipe, "solid/zstd-3/g1-r0/frame-16MiB/jpeg",
          "solid/zstd-3/g1-r0/frame-16MiB/block-file/dedup/jpeg",
          "solid/lzma2-1-sdk/g4-r2/frame-16MiB/block-1MiB/dedup/store/jpeg"}) {
        const auto archive = work / "p.sarc";
        auto first = options_2(recipe);
        std::uint64_t photo_bytes = 0, all_bytes = 0;
        int told = 0;
        first.on_probed = [&](std::uint64_t photos, std::uint64_t all) {
            photo_bytes = photos, all_bytes = all, ++told;
        };
        const auto packed = pack_tree(tree, archive, first);
        if (!ok(packed, "packs " + recipe)) {
            continue;
        }
        check(packed->recipe == recipe, "photos: the recipe is recorded");
        round_trip(archive, work / "p-out", want, recipe);
        const auto m = index_of(archive);
        check_layout(m, recipe);
        std::uint64_t in_photos = 0;
        for (const auto &e : m.entries) {
            in_photos += e.group == solid::jpeg_group ? e.size : 0;
        }
        check(told == 1 && photo_bytes == in_photos && all_bytes == packed->input_bytes,
              "photos: their bytes are told: " + recipe);
        const auto at = [&](std::string_view path) {
            const auto e = std::ranges::find(m.entries, path, &solid::Entry::path);
            return e == m.entries.end() ? solid::Entry{} : *e;
        };
        const bool stores = recipe.find("/store") != std::string::npos;
        check(at("photos/gray.jpg").group == solid::jpeg_group &&
                  at("not.jpg").group < solid::max_groups &&
                  at("empty.jpg").group < solid::max_groups &&
                  (at("p.png").group == solid::store_group) == stores,
              "photos: only JPEG files are photos: " + recipe);
        check((at("copy/again.jpg").frame == at("photos/baseline-420.jpg").frame) ==
                  (recipe.find("/dedup") != std::string::npos),
              "photos: a copy shares its frame with dedup only: " + recipe);
        // The same bytes whatever the number of threads and the memory.
        const auto bytes = read_all(archive);
        for (const int way : {0, 1, 2, 3}) {
            auto o = options_2(recipe, way == 0   ? std::optional{4U}
                                       : way == 1 ? std::optional<unsigned>{}
                                                  : std::optional{3U});
            if (way == 1 || way == 2) {
                o.memory_budget = way == 1 ? std::uint64_t{3} << 30 : 1;
            }
            const auto other = work / "p-other.sarc";
            check(pack_tree(tree, other, o).has_value() && read_all(other) == bytes,
                  "photos: the same bytes, way " + std::to_string(way) + ": " + recipe);
            fs::remove(other);
        }
        fs::remove(archive);
    }
}

// Without a photo among the files the field changes nothing but the recorded recipe; with photos
// only there is no other frame.
void edge_tests(const fs::path &work) {
    const auto none = work / "p-none", only = work / "p-only";
    write_all(none / "a.txt", text("no photo ", 100));
    write_all(only / "1.jpg", fixture("progressive.jpg"));
    write_all(only / "2.jpg", fixture("tiny.jpg"));
    const auto a = work / "p-none.sarc", b = work / "p-only.sarc";
    if (ok(pack_tree(none, a, options_2(photo_recipe)), "packs without photos")) {
        round_trip(a, work / "p-out", snapshot(none), "no photos");
    }
    if (ok(pack_tree(only, b, options_2(photo_recipe)), "packs photos only")) {
        round_trip(b, work / "p-out", snapshot(only), "photos only");
        check(index_of(b).frames.size() == 2, "photos: nothing but their frames");
    }
    // The frame limit: a photo of exactly that size is one, a byte more is not.
    constexpr std::size_t limit = std::size_t{16} << 20;
    const auto large = work / "p-large";
    auto photo = fixture("baseline-420.jpg");
    photo.resize(photo.size() - 2); // its end marker comes last again
    while (photo.size() + 2 + 60'004 < limit) {
        // Comments of 60 000 bytes behind the start marker.
        std::vector<char> comment{'\xff', '\xfe', '\xea', '\x62'};
        comment.resize(60'004, 'c');
        photo.insert(photo.begin() + 2, comment.begin(), comment.end());
    }
    const auto left = limit - photo.size() - 2;
    std::vector<char> comment{'\xff', '\xfe', static_cast<char>((left - 2) >> 8),
                              static_cast<char>((left - 2) & 0xff)};
    comment.resize(left, 'd');
    photo.insert(photo.begin() + 2, comment.begin(), comment.end());
    photo.insert(photo.end(), {'\xff', '\xd9'});
    check(photo.size() == limit, "photos: a photo of the frame limit");
    write_all(large / "at.jpg", photo);
    photo.push_back('\0');
    write_all(large / "over.jpg", photo);
    const auto c = work / "p-large.sarc";
    if (ok(pack_tree(large, c, options_2(photo_recipe)), "packs photos at the limit")) {
        round_trip(c, work / "p-out", snapshot(large), "photos at the limit");
        const auto m = index_of(c);
        check(m.entries.size() == 2 && m.entries[0].group == solid::jpeg_group &&
                  m.entries[1].group == solid::store_group && m.entries[1].frames == 2,
              "photos: only up to the frame limit");
    }
    // Version 1 has no such recipe, and a 0x value keeps its meaning there.
    const auto bad = work / "p-bad.sarc";
    check_code(pack_tree(only, bad, pack_options(photo_recipe, 1)), ErrorCode::invalid_argument,
               "photos: not in version 1");
    const auto number = solid::seed_text(solid::encode_seed(*solid::parse_recipe(photo_recipe)));
    const auto v1 = pack_tree(only, bad, pack_options(number, 1));
    check(v1 && v1->recipe.find("/jpeg") == std::string::npos, "photos: a version 1 Seed value");
    fs::remove(bad);
    const auto v2 = pack_tree(only, bad, options_2(number));
    check(v2 && read_all(bad) == read_all(b), "photos: a version 2 Seed value");
}

// Everything that copies, moves or rebuilds frames.
void operation_tests(const fs::path &work, const fs::path &tree) {
    const auto want = snapshot(tree);
    const auto out = work / "p-out";
    const auto base = work / "op.sarc", next = work / "op-next.sarc";
    if (!ok(pack_tree(tree, base, options_2(photo_recipe)), "packs for the operations")) {
        return;
    }
    const auto more = work / "op-more";
    write_all(more / "new" / "n.jpg", fixture("baseline-444.jpg"));
    write_all(more / "new" / "n.txt", text("added ", 40));
    auto both = want;
    for (const auto &[name, bytes] : snapshot(more)) {
        both[name] = bytes;
    }
    const auto photos_in = [](const fs::path &archive) {
        const auto m = index_of(archive);
        return std::ranges::count(m.facts, codec::frame_codec_jpeg, &solid::FrameFacts::codec);
    };
    if (const auto r = append_tree(base, more, next, pack_options("", 2)); ok(r, "append")) {
        check(r->added.recipe == photo_recipe, "photos: append keeps the recipe");
        round_trip(next, out, both, "append");
        check(photos_in(next) == photos_in(base) + 1, "photos: the added photo");
    }
    const auto whole = work / "op-whole.sarc";
    if (ok(consolidate_archive(next, whole, pack_options("", 2)), "consolidate")) {
        round_trip(whole, out, both, "consolidate");
    }
    const auto removed = work / "op-removed.sarc";
    const std::array<std::string, 2> gone{"photos/baseline-420.jpg", "photos/gray.jpg"};
    if (ok(remove_from_archive(next, gone, removed), "remove")) {
        auto rest = both;
        for (const auto &g : gone) {
            rest.erase(g);
        }
        round_trip(removed, out, rest, "remove"); // copy/again.jpg was the first one's alias
    }
    const auto split = work / "op-split.sarc", spliced = work / "op-spliced.sarc";
    const std::array<std::uint32_t, 1> second{1};
    if (ok(split_archive(next, second, split, {}), "split")) {
        round_trip(split, out, snapshot(more), "split");
        const std::array<fs::path, 2> parts{base, split};
        if (ok(splice_archives(parts, spliced, {}), "splice")) {
            round_trip(spliced, out, both, "splice");
        }
    }
    const auto volumes = work / "op-volumes.sarc";
    if (ok(slice_archive(next, volumes, min_volume_bytes), "volumes")) {
        round_trip(volume_path(volumes, 1), out, both, "volumes");
    }
    const auto locked = work / "op-locked.sarc", opened = work / "op-opened.sarc";
    if (ok(encrypt_archive(next, locked, secret), "encrypt")) {
        round_trip(locked, out, both, "encrypted", secret);
        const auto removed_locked = work / "op-locked-removed.sarc";
        RemoveOptions o;
        o.password = secret; // rebuilt from sealed files
        if (ok(remove_from_archive(locked, gone, removed_locked, o), "remove, encrypted")) {
            auto rest = both;
            for (const auto &g : gone) {
                rest.erase(g);
            }
            round_trip(removed_locked, out, rest, "remove, encrypted", secret);
        }
        check(decrypt_archive(locked, opened, secret).has_value() &&
                  read_all(opened) == read_all(next),
              "photos: decrypted to the same bytes");
    }

    // Damage in a photo's frame: repaired with recovery data; without, only that photo is lost.
    const auto m = index_of(base);
    const auto e = std::ranges::find(m.entries, "photos/cmyk.jpg", &solid::Entry::path);
    if (e == m.entries.end()) {
        check(false, "photos: the photo to damage");
        return;
    }
    auto broken = read_all(base);
    const auto &frame = m.frames[e->frame];
    broken[static_cast<std::size_t>(frame.offset + frame.stored / 2)] ^= 0x55;
    const auto hurt = work / "op-hurt.sarc";
    write_all(hurt, broken);
    check_code(verify_archive(hurt), ErrorCode::integrity_error, "photos: damage is found");
    if (const auto r = salvage_archive(hurt, out, {}); ok(r, "salvage")) {
        auto rest = want;
        rest.erase("photos/cmyk.jpg");
        check(r->lost.size() == 1 && r->lost[0].path == "photos/cmyk.jpg",
              "photos: one photo lost");
        check_same_tree(snapshot(out), rest, "photos: salvage saves the others");
        fs::remove_all(out);
    }
    auto o = options_2(photo_recipe);
    o.recovery = Recovery{Recovery::Kind::percent, 10};
    const auto safe = work / "op-safe.sarc", hurt_safe = work / "op-hurt-safe.sarc",
               repaired = work / "op-repaired.sarc";
    if (ok(pack_tree(tree, safe, o), "packs with recovery data")) {
        broken = read_all(safe);
        broken[static_cast<std::size_t>(frame.offset + frame.stored / 2)] ^= 0x55;
        write_all(hurt_safe, broken);
        check(repair_archive(hurt_safe, repaired).has_value() &&
                  read_all(repaired) == read_all(safe),
              "photos: repaired");
    }
}

void history_tests(const fs::path &work, const fs::path &tree) {
    const auto folder = work / "h-folder", archive = work / "h.sarc", out = work / "p-out";
    fs::copy(tree, folder, fs::copy_options::recursive);
    SnapshotOptions o;
    o.pack = options_2(photo_recipe);
    if (!ok(snapshot_tree(archive, folder, o), "snapshot")) {
        return;
    }
    write_all(folder / "photos" / "added.jpg", fixture("restart.jpg"));
    fs::remove(folder / "photos" / "gray.jpg");
    o.pack = options_2("");
    const auto second = snapshot_tree(archive, folder, o);
    if (ok(second, "a second snapshot")) {
        check(second->added.recipe == photo_recipe, "photos: a snapshot keeps the recipe");
        round_trip(archive, out, snapshot(folder), "history");
    }
    const auto erased = work / "h-erased.sarc", latest = work / "h-latest.sarc";
    const std::string gone = "photos/cmyk.jpg";
    if (ok(erase_from_archive(archive, std::span{&gone, 1}, erased), "erase")) {
        auto rest = snapshot(folder);
        rest.erase(gone);
        round_trip(erased, out, rest, "erase");
    }
    auto keep = pack_options("", 1);
    keep.history_keep = HistoryKeep::latest;
    if (ok(consolidate_archive(archive, latest, keep), "consolidate the history")) {
        round_trip(latest, out, snapshot(folder), "consolidated history");
    }
}

// Archives whose records are whole but break the rules of section 4, as in crafted_tests.
void crafted_photo_tests(const fs::path &work) {
    const auto tree = work / "p-crafted";
    write_all(tree / "a.txt", text("a ", 20));
    write_all(tree / "b.jpg", fixture("baseline-420.jpg"));
    write_all(tree / "c.jpg", fixture("arithmetic.jpg"));
    const auto archive = work / "p-crafted.sarc";
    auto o = options_2(photo_recipe);
    o.front_tables = false;
    if (!ok(pack_tree(tree, archive, o), "packs to craft")) {
        return;
    }
    const auto chars = read_all(archive);
    const auto view = std::as_bytes(std::span{chars});
    const Bytes image{view.begin(), view.end()};
    const auto opened = solid::open_archive_bytes(image);
    if (!opened || opened->index.frames.size() != 3 || opened->index.facts[1].codec != 3 ||
        opened->index.facts[2].codec != 0) {
        check(false, "photos: the frames to craft from");
        return;
    }
    using I = solid::Index;
    const auto rebuilt = [&](const std::function<void(I &)> &change) {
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
    const auto refused = [&](ErrorCode code, const std::string &what,
                             const std::function<void(I &)> &change) {
        const auto bytes = rebuilt(change);
        auto a = solid::open_archive_bytes(bytes);
        std::expected<void, seedarc::Error> r;
        if (!a) {
            r = std::unexpected(a.error());
        } else {
            r = solid::visit_archive(
                *a,
                [](const solid::Entry &, std::span<const std::byte>,
                   solid::Piece) -> std::expected<void, seedarc::Error> { return {}; },
                {});
        }
        check_code(r, code, "photos: refuses " + what);
    };
    check(rebuilt([](I &) {}) == image, "photos: unchanged is the same archive");
    const auto bad = ErrorCode::malformed_archive;
    refused(ErrorCode::integrity_error, "another number of blocks",
            [](I &m) { ++m.facts[1].dictionary; });
    refused(bad, "no blocks", [](I &m) { m.facts[1].dictionary = 0; });
    refused(bad, "blocks past the memory limit", [](I &m) { m.facts[1].dictionary = 4'000'000; });
    refused(bad, "the most blocks", [](I &m) { m.facts[1].dictionary = UINT32_MAX; });
    refused(bad, "another codec", [](I &m) { m.facts[1].codec = 1; });
    refused(bad, "a recompressed photo called stored", [](I &m) { m.facts[1] = m.facts[2]; });
    refused(bad, "a stored photo called recompressed",
            [](I &m) { m.facts[2].codec = 3, m.facts[2].dictionary = 780; });
    refused(bad, "blocks of a stored photo", [](I &m) { m.facts[2].dictionary = 1; });
    refused(bad, "a filter", [](I &m) { m.facts[1].filter = 1; });
    refused(bad, "a photo in an ordinary group", [](I &m) { m.frames[1].group = 0; });
    refused(bad, "a photo among the stored files", [](I &m) { m.frames[1].group = 0xff; });
    refused(bad, "another file as a photo", [](I &m) { m.frames[0].group = solid::jpeg_group; });
    refused(bad, "photos without the field",
            [](I &m) { m.generations[0].recipe.fields.jpeg = false; });
    refused(bad, "a smaller file in the frame", [](I &m) { --m.entries[1].size; });
}

void limit_tests() {
    const Tier tier{"egg", photo_recipe, 50};
    const auto with = [&](const std::function<void(Constraints &)> &set) {
        Constraints c;
        set(c);
        return constrain_tier(tier, c);
    };
    constexpr std::uint64_t mib = std::uint64_t{1} << 20;
    check(with([](Constraints &) {}).has_value(), "photos: no constraint");
    check(with([](Constraints &c) { c.max_decode_memory = 512 * mib; }).has_value() &&
              with([](Constraints &c) { c.max_pack_memory = 1088 * mib; }).has_value(),
          "photos: just enough memory");
    const auto no = ErrorCode::invalid_argument;
    check_code(with([](Constraints &c) { c.fast_decode = true; }), no, "photos: no fast decoding");
    check_code(with([](Constraints &c) { c.max_decode_memory = 512 * mib - 1; }), no,
               "photos: too little memory to extract");
    check_code(with([](Constraints &c) { c.max_pack_memory = 1088 * mib - 1; }), no,
               "photos: too little memory to pack");
    check(recipe_decode_memory(photo_recipe) == 512 * mib &&
              recipe_pack_memory(photo_recipe) == 1088 * mib,
          "photos: the recipe's memory");
}
} // namespace

void photo_tests(const fs::path &work) {
    const auto tree = work / "p-tree";
    make_photos(tree);
    limit_tests();
    layout_tests(work, tree);
    edge_tests(work);
    operation_tests(work, tree);
    history_tests(work, tree);
    crafted_photo_tests(work);
}
#endif
} // namespace solid_test
