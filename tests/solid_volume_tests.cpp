// SPDX-License-Identifier: GPL-3.0-or-later
// Archives in volumes (ADR-0031): the same bytes as in one file, wherever they are cut; whatever is
// missing, mixed up or damaged is refused by name; salvage saves what does not need it; an append
// never changes a volume, and recovery never removes anything but an append's own volumes.
#include "codec/sha256.hpp"
#include "filesystem/append_file.hpp"
#include "filesystem/safe_output_internal.hpp"
#include "solid/append_marker.hpp"
#include "solid/container_v2.hpp"
#include "solid/pack.hpp"
#include "solid/salvage.hpp"
#include "solid/volumes.hpp"
#include "solid_test_support.hpp"

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
using seedarc::experimental::internal::AppendFile;
using seedarc::experimental::internal::ScopedWriteFaults;
using seedarc::experimental::internal::WriteFaults;
using Files = std::map<std::string, std::vector<char>>;
using Action = RecoverSummary::Action;
constexpr const char *zstd = "solid/zstd-3/g1-r0/frame-16MiB";
constexpr const char *lzma = "solid/lzma2-1/g1-r0/frame-16MiB";
constexpr std::uint64_t least = min_volume_bytes;
constexpr std::uint64_t room = least - solid::volume_head_bytes;

PackOptions options_2(std::optional<std::uint64_t> volume_size = std::nullopt,
                      const char *recipe = zstd) {
    auto o = pack_options(recipe, 1);
    o.format = 2;
    o.front_tables = true;
    o.volume_size = volume_size;
    return o;
}

fs::path part(const fs::path &archive, std::uint32_t n) { return volume_path(archive, n); }

// Virus scanners on Windows keep a file of their own for a moment beside one just written: its name
// in capitals, with ".tmp". The library's own temporaries (".seedarc-<hex>.tmp") are never that.
bool of_a_scanner(const std::string &name) {
    return name.ends_with(".tmp") &&
           std::ranges::none_of(std::string_view{name}.substr(0, name.size() - 4),
                                [](char c) { return c >= 'a' && c <= 'z'; });
}

// The files of the directory by name.
Files contents(const fs::path &dir) {
    Files out;
    for (const auto &e : fs::directory_iterator{dir}) {
        if (e.is_regular_file() && !of_a_scanner(e.path().filename().string())) {
            out[e.path().filename().string()] = read_all(e.path());
        }
    }
    return out;
}
// All the files below it by relative path.
Files tree(const fs::path &dir) {
    Files out;
    for (const auto &e : fs::recursive_directory_iterator{dir}) {
        if (e.is_regular_file()) {
            out[e.path().lexically_relative(dir).generic_string()] = read_all(e.path());
        }
    }
    return out;
}
void put(const fs::path &dir, const Files &files) {
    for (const auto &[name, bytes] : files) {
        write_all(dir / name, bytes);
    }
}
// `dir` holds exactly `files`.
void restore(const fs::path &dir, const Files &files) {
    fs::remove_all(dir);
    put(dir, files);
}

template <class T> std::string message(const std::expected<T, seedarc::Error> &r) {
    return r ? "success" : r.error().message;
}
template <class T>
void check_says(const std::expected<T, seedarc::Error> &r, std::string_view what,
                const std::string &description) {
    check(!r && r.error().message.contains(what), description + " (got " + message(r) + ")");
}

void name_tests() {
    using solid::parse_volume_name;
    const auto n = parse_volume_name("a.b.part012.sarc");
    check(n && n->number == 12 && n->of(7) == "a.b.part007.sarc" &&
              n->of(999) == "a.b.part999.sarc",
          "volume names: read and written");
    const auto upper = parse_volume_name("A.PART001.SARC");
    check(upper && upper->of(2) == "A.PART002.SARC", "volume names: the case found");
    for (const auto *bad :
         {"a.sarc", "a.part1.sarc", "a.part000.sarc", "a.part0012.sarc", ".part001.sarc",
          "a.part001.zip", "a.part01x.sarc", "part001.sarc", ""}) {
        check(!parse_volume_name(bad), std::string{"volume names: not one: "} + bad);
    }
    for (const auto *same : {"x.sarc", "x", "x.part001.sarc", "x.part007.sarc"}) {
        check(volume_path(same, 3) == fs::path{"x.part003.sarc"},
              std::string{"volume names: of "} + same);
    }
}

void head_tests() {
    solid::VolumeHead h;
    h.set[0] = h.sha256[31] = std::byte{7};
    h.number = 2;
    h.start = room;
    h.length = 10;
    h.ends_addition = true;
    h.volume_bytes = least;
    const auto bytes = solid::volume_head(h);
    const auto back = solid::read_volume_head(bytes);
    check(back && *back == h && solid::is_volume(std::span{bytes}.first(solid::header_bytes)),
          "volume head: reads back");
    bool refused = true;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        for (int bit = 0; bit < 8; ++bit) {
            auto b = bytes;
            b[i] ^= static_cast<std::byte>(1 << bit);
            refused = refused && !solid::read_volume_head(b);
        }
    }
    check(refused, "volume head: every changed bit is refused");
    const auto bad = [&](const char *what, auto change) {
        auto x = h;
        change(x);
        check(!solid::read_volume_head(solid::volume_head(x)), std::string{"volume head: "} + what);
    };
    using H = solid::VolumeHead;
    bad("number 0", [](H &x) { x.number = 0; });
    bad("number 1000", [](H &x) { x.number = 1000; });
    bad("first not at 0", [](H &x) { x.number = 1; });
    bad("a later one at 0", [](H &x) { x.start = 0; });
    bad("empty", [](H &x) { x.length = 0; });
    bad("longer than its size", [](H &x) { x.length = room + 1; });
    bad("not full, not the end", [](H &x) { x.ends_addition = false; });
    bad("too small a size", [](H &x) { x.volume_bytes = least - 1; });
    bad("size 0", [](H &x) { x.volume_bytes = 0; });
    bad("a size beyond i64", [](H &x) { x.volume_bytes = std::uint64_t{1} << 63; });
    bad("start + length overflows",
        [](H &x) { x.start = std::numeric_limits<std::uint64_t>::max() - 3; });
    bad("start beyond i64", [](H &x) { x.start = std::uint64_t{1} << 63; });
    // Old readers refuse a volume rather than read it as something else.
    check(!solid::check_header(std::span{bytes}.first(solid::header_bytes)),
          "volume head: no version 1 header");
}

// Every place an archive can be cut, in memory: volumes of any size down to one byte cannot be
// made by the program, so the heads are made here with `volume_bytes` as large as allowed.
std::vector<std::vector<std::byte>> cut(const std::vector<char> &archive, const solid::Index &index,
                                        std::uint64_t at) {
    // Two volumes need the first to be full: the size follows from the cut, which works for cuts
    // from `room` on. The archive below is long enough for all of those.
    const auto bytes = std::as_bytes(std::span{archive});
    const solid::ReadAt read =
        [&](std::uint64_t o,
            std::uint64_t n) -> std::expected<std::vector<std::byte>, seedarc::Error> {
        const auto s = bytes.subspan(static_cast<std::size_t>(o), static_cast<std::size_t>(n));
        return std::vector<std::byte>{s.begin(), s.end()};
    };
    const auto aux = solid::additional_record(read, index.additions.front());
    const auto size = at + solid::volume_head_bytes;
    std::vector<std::vector<std::byte>> out;
    for (std::uint64_t start = 0; start < bytes.size(); start += at) {
        solid::VolumeHead h;
        h.set = solid::volume_set_id(size, *aux);
        h.number = static_cast<std::uint32_t>(out.size() + 1);
        h.start = start;
        h.length = std::min<std::uint64_t>(at, bytes.size() - start);
        h.volume_bytes = size;
        h.ends_addition =
            std::ranges::contains(index.additions, start + h.length, solid::addition_end);
        const auto piece =
            bytes.subspan(static_cast<std::size_t>(start), static_cast<std::size_t>(h.length));
        h.sha256 = seedarc::experimental::codec::sha256({piece});
        const auto head = solid::volume_head(h);
        std::vector<std::byte> v{head.begin(), head.end()};
        v.insert(v.end(), piece.begin(), piece.end());
        out.push_back(std::move(v));
    }
    return out;
}
std::expected<solid::ArchiveFile, seedarc::Error>
open_cut(const std::vector<std::vector<std::byte>> &volumes) {
    const std::vector<std::span<const std::byte>> spans{volumes.begin(), volumes.end()};
    return solid::open_volume_bytes(spans);
}

void cut_tests(const fs::path &dir) {
    // The records and the footer of two additions lie behind `room`, so every cut from there on
    // goes through each of their bytes once.
    write_all(dir / "in" / "first.bin", noise(static_cast<std::size_t>(room) - 200, 5));
    write_all(dir / "more" / "second.txt", text("second ", 40));
    const auto one = dir / "one.sarc", two = dir / "two.sarc";
    check(pack_tree(dir / "in", one, options_2()).has_value() &&
              append_tree(one, dir / "more", two, options_2()).has_value(),
          "volumes cut: sample");
    const auto bytes = read_all(two);
    const auto whole = solid::open_archive_bytes(std::as_bytes(std::span{bytes}));
    if (!whole) {
        check(false, "volumes cut: sample reads");
        return;
    }
    bool good = true, refused = true;
    for (std::uint64_t at = room; at < bytes.size(); ++at) {
        auto volumes = cut(bytes, whole->index, at);
        auto a = open_cut(volumes);
        if (!a || !solid::same_contents(a->index, whole->index)) {
            check(false, "volumes: cut at " + std::to_string(at) + ": " + message(a));
            good = false;
            break;
        }
        if (at % 16 == 0) { // decoding is the slow part
            good =
                good && a->volumes->check_contents({}).has_value() &&
                solid::visit_files(
                    *a,
                    [](const solid::Entry &, std::span<const std::byte>,
                       const solid::Piece &) -> std::expected<void, seedarc::Error> { return {}; },
                    {})
                    .has_value();
        }
        // The first alone is the archive before the append when cut there, and nothing otherwise.
        volumes.resize(1);
        const bool ends = at == fs::file_size(one);
        refused = refused && open_cut(volumes).has_value() == ends;
    }
    check(good, "volumes: cut anywhere they read as the archive");
    check(refused, "volumes: the first alone reads only where an addition ends");

    // Cut right, labelled wrong: the index tells.
    auto volumes = cut(bytes, whole->index, room + 7);
    const auto relabel = [&](std::size_t i, auto change) {
        auto v = volumes;
        auto h = *solid::read_volume_head(v[i]);
        change(h);
        std::ranges::copy(solid::volume_head(h), v[i].begin());
        return open_cut(v);
    };
    check(!relabel(0, [](solid::VolumeHead &h) { h.ends_addition = true; }),
          "volumes: a flag where no addition ends");
    check_says(relabel(1, [](solid::VolumeHead &h) { h.set[3] ^= std::byte{1}; }),
               "another archive", "volumes: another set's volume");
    check(!relabel(1, [](solid::VolumeHead &h) { h.start += 1; }), "volumes: a hole");
    check(!relabel(1, [](solid::VolumeHead &h) { h.start -= 1; }), "volumes: an overlap");
    auto wrong = volumes;
    for (auto &v : wrong) {
        auto h = *solid::read_volume_head(v);
        h.set[0] ^= std::byte{1};
        std::ranges::copy(solid::volume_head(h), v.begin());
    }
    check_says(open_cut(wrong), "do not belong", "volumes: a set that is not this archive's");
}

struct Sample {
    fs::path dir;     // holds nothing but the volumes
    fs::path archive; // the name given
    Files volumes;    // by file name
    std::vector<char> single;
    Files files; // what is packed
};

Sample make_sample(const fs::path &work, const char *recipe = zstd) {
    Sample s{work / "set", work / "set" / "a.sarc", {}, {}, {}};
    s.files = {{"a/one.txt", text("one ", 900)},
               {"a/two.bin", noise(90'000, 3)},
               {"b/three.bin", noise(70'000, 4)},
               {"b/empty", {}},
               {"b/four.txt", text("four ", 700)}};
    put(work / "in", s.files);
    fs::create_directories(s.dir);
    const auto r = pack_tree(work / "in", s.archive, options_2(least, recipe));
    check(r && r->volumes == 3 && r->max_frame_volumes == 3 &&
              pack_tree(work / "in", work / "one.sarc", options_2({}, recipe)),
          "volumes: packs into three (" + message(r) + ")");
    s.volumes = contents(s.dir);
    s.single = read_all(work / "one.sarc");
    check(r && r->archive_bytes == s.single.size() && s.volumes.size() == 3,
          "volumes: nothing else is left behind");
    return s;
}

void write_tests(const fs::path &work) {
    const auto s = make_sample(work);
    std::vector<char> joined;
    std::uint32_t n = 0;
    for (const auto &[name, bytes] : s.volumes) {
        ++n;
        check(name == part("a.sarc", n).string() && bytes.size() <= least &&
                  (n == 3 || bytes.size() == least),
              "volumes: names and sizes");
        joined.insert(joined.end(), bytes.begin() + solid::volume_head_bytes, bytes.end());
    }
    check(joined == s.single, "volumes: together they are the archive in one file");

    for (std::uint32_t i = 1; i <= 3; ++i) {
        const auto d = describe_archive(part(s.archive, i));
        check(d && d->volumes == 3 && d->volume_size == least &&
                  d->archive_bytes == s.single.size(),
              "volumes: any one stands for all");
    }
    const auto v = verify_archive(part(s.archive, 2));
    check(v && v->volumes == 3, "volumes: verify");
    check(extract_archive(part(s.archive, 1), work / "out").has_value() &&
              tree(work / "out") == s.files,
          "volumes: extract");

    // join and slice, both ways, and slicing volumes again.
    check(join_archive(part(s.archive, 3), work / "joined.sarc").has_value() &&
              read_all(work / "joined.sarc") == s.single,
          "join gives the file");
    fs::create_directories(work / "sliced");
    const auto sliced = slice_archive(work / "one.sarc", work / "sliced" / "a.sarc", least);
    check(sliced && sliced->volumes == 3 && contents(work / "sliced") == s.volumes,
          "slice gives the volumes packing gives");
    fs::create_directories(work / "again");
    const auto again = slice_archive(part(s.archive, 1), work / "again" / "a.sarc", least * 2);
    check(again && again->volumes == 2 && describe_archive(work / "again" / "a.part002.sarc"),
          "slice takes volumes too");
    check_code(join_archive(work / "one.sarc", work / "no.sarc"), ErrorCode::invalid_argument,
               "join wants volumes");
    check_code(slice_archive(work / "one.sarc", work / "no.sarc", least - 1),
               ErrorCode::invalid_argument, "slice: too small volumes");
    auto v1 = pack_options(zstd, 1);
    check(pack_tree(work / "in", work / "v1.sarc", v1).has_value(), "volumes: version 1 sample");
    check_code(slice_archive(work / "v1.sarc", work / "no.sarc", least),
               ErrorCode::invalid_argument, "slice: version 1");
    v1.volume_size = least;
    check_code(pack_tree(work / "in", work / "no.sarc", v1), ErrorCode::invalid_argument,
               "volumes: version 1");
    auto damaged = s.single;
    damaged[5000] ^= 1;
    write_all(work / "damaged.sarc", damaged);
    check_code(slice_archive(work / "damaged.sarc", work / "no.sarc", least),
               ErrorCode::integrity_error, "slice checks the frames");
    std::stop_source stopped;
    stopped.request_stop();
    check_code(slice_archive(work / "one.sarc", work / "no.sarc", least, {}, stopped.get_token()),
               ErrorCode::cancelled, "slice stops");
    check(!fs::exists(work / "no.sarc") && !fs::exists(part(work / "no.sarc", 1)),
          "a refused slice or join writes nothing");

    // Any of the 999 names in the way.
    fs::create_directories(work / "taken");
    write_all(work / "taken" / "a.part999.sarc", {'x'});
    check_code(pack_tree(work / "in", work / "taken" / "a.sarc", options_2(least)),
               ErrorCode::output_conflict, "volumes: a name in the way");
    check(contents(work / "taken").size() == 1, "volumes: nothing beside it");

    // Every other command that writes an archive.
    GenerationsOptions g;
    g.volume_size = least;
    put(work / "in3", {{"z.txt", text("z ", 50)}});
    check(pack_tree(work / "in3", work / "z.sarc", options_2()).has_value(), "volumes: one more");
    const std::array two{part(s.archive, 2), work / "z.sarc"};
    fs::create_directories(work / "made");
    const auto spliced = splice_archives(two, work / "made" / "p.sarc", g);
    check(spliced && spliced->volumes == 3 && verify_archive(work / "made" / "p.part003.sarc"),
          "splice from and into volumes (" + message(spliced) + ")");
    const std::array<std::uint32_t, 1> zero{0};
    const auto split = split_archive(part(s.archive, 1), zero, work / "made" / "s.sarc", g);
    check(split && split->volumes == 3, "split from and into volumes");
    RemoveOptions ro;
    ro.volume_size = least;
    const std::array<std::string, 1> gone{"a"};
    const auto removed =
        remove_from_archive(part(s.archive, 1), gone, work / "made" / "r.sarc", ro);
    check(removed && removed->volumes == 2 && verify_archive(work / "made" / "r.part001.sarc"),
          "remove from and into volumes");
    const auto packed =
        consolidate_archive(part(s.archive, 1), work / "made" / "c.sarc", options_2(least));
    check(packed && packed->packed.volumes == 3,
          "consolidate into volumes (" + message(packed) + ")");

    // More than 999 would be needed: refused, and nothing is left.
    write_all(work / "big" / "b.bin", noise(static_cast<std::size_t>(least) * 1001, 11));
    fs::create_directories(work / "bigout");
    check_code(pack_tree(work / "big", work / "bigout" / "b.sarc", options_2(least)),
               ErrorCode::resource_limit, "volumes: more than 999");
    check(contents(work / "bigout").empty(), "volumes: a refused pack leaves nothing");
    // 999 are fine, though a process may not have that many files open by default.
    write_all(work / "big" / "b.bin", noise(static_cast<std::size_t>(room) * 998 + 1000, 12));
    const auto many = pack_tree(work / "big", work / "bigout" / "b.sarc", options_2(least));
    check(many && many->volumes == 999, "volumes: 999 are written (" + message(many) + ")");
    const auto read = verify_archive(work / "bigout" / "b.part500.sarc");
    check(read && read->volumes == 999, "volumes: 999 are read (" + message(read) + ")");
}

void failure_tests(const fs::path &work) {
    const auto s = make_sample(work);
    const auto out = work / "out";
    fs::create_directories(out);
    // Each write, flush and rename in turn.
    std::size_t failed = 0;
    for (std::uint64_t at = 0; at < s.single.size(); at += 9'973) {
        WriteFaults f;
        f.fail_write_at = at;
        const ScopedWriteFaults scoped{f};
        const auto r = pack_tree(work / "in", out / "a.sarc", options_2(least));
        failed += r ? 0 : 1;
        if (r) {
            fs::remove_all(out);
            fs::create_directories(out);
        }
        check(contents(out).empty(), "volumes: a failed write leaves nothing");
    }
    check(failed > 0, "volumes: writes fail");
    for (int kind = 0; kind < 3; ++kind) {
        WriteFaults f;
        f.fail_flush = kind == 0;
        f.fail_commit = kind == 1;
        f.corrupt_read_back = kind == 2;
        const ScopedWriteFaults scoped{f};
        check(!pack_tree(work / "in", out / "a.sarc", options_2(least)) && contents(out).empty(),
              "volumes: a failed publication leaves nothing");
    }
    // A name taken while packing: found at the rename, after later volumes got theirs.
    bool taken = false;
    WriteFaults f;
    f.after_write = [&](std::uint64_t) {
        if (!taken) {
            taken = true;
            write_all(part(out / "a.sarc", 1), {'m', 'i', 'n', 'e'});
        }
    };
    std::expected<PackSummary, seedarc::Error> r;
    {
        const ScopedWriteFaults scoped{f};
        r = pack_tree(work / "in", out / "a.sarc", options_2(least));
    }
    check_code(r, ErrorCode::output_conflict, "volumes: a name taken meanwhile");
    check(contents(out) == Files{{"a.part001.sarc", {'m', 'i', 'n', 'e'}}},
          "volumes: the other file stays, the published volumes go");
}

void refusal_tests(const fs::path &work) {
    const auto s = make_sample(work);
    const auto first = part(s.archive, 1), second = part(s.archive, 2), third = part(s.archive, 3);
    const auto again = [&] { restore(s.dir, s.volumes); };

    fs::remove(second);
    check_says(describe_archive(first), "volume 2 of 3 is missing (a.part002.sarc)",
               "volumes: one missing in the middle");
    again();
    fs::remove(third);
    check_says(describe_archive(first), "after 2 are missing", "volumes: the last missing");
    again();
    fs::remove(first);
    check_says(describe_archive(third), "volume 1 of 3 is missing", "volumes: the first missing");
    again();
    fs::rename(second, s.dir / "renamed.sarc");
    check_says(describe_archive(s.dir / "renamed.sarc"), ".part002.sarc",
               "volumes: renamed, says what it is");
    again();
    write_all(second, s.volumes.at("a.part003.sarc"));
    write_all(third, s.volumes.at("a.part002.sarc"));
    check_says(describe_archive(first), "is volume 3", "volumes: two exchanged");
    again();
    write_all(second, std::vector<char>(100, 'x'));
    check(!describe_archive(first), "volumes: something else under the name");
    write_all(second, {});
    check(!describe_archive(first), "volumes: an empty file under the name");
    again();
    fs::resize_file(second, least - 1);
    check_says(describe_archive(first), "volume 2", "volumes: one cut short");
    again();
    fs::resize_file(third, s.volumes.at("a.part003.sarc").size() + 1);
    check_says(describe_archive(first), "volume 3", "volumes: one too long");
    again();

    // One of another archive with the same sizes.
    const auto other = work / "other";
    put(work / "in2", {{"x.bin", noise(170'000, 99)}});
    fs::create_directories(other);
    check(pack_tree(work / "in2", other / "a.sarc", options_2(least)).has_value(),
          "volumes: another archive");
    fs::copy_file(part(other / "a.sarc", 2), second, fs::copy_options::overwrite_existing);
    check_says(describe_archive(first), "another archive", "volumes: one of another archive");
    again();

    // Damage: a head is found at once, a piece by verify, by number.
    for (std::size_t at = 0; at < solid::volume_head_bytes; at += 5) {
        auto bytes = s.volumes.at("a.part002.sarc");
        bytes[at] ^= 0x10;
        write_all(second, bytes);
        check(!describe_archive(first), "volumes: a damaged head");
    }
    again();
    for (const auto &path : {second, third}) {
        auto bytes = read_all(path);
        bytes[3000] ^= 0x10;
        write_all(path, bytes);
    }
    check_says(verify_archive(first), "volumes 2 and 3 are damaged", "volumes: verify names them");
    check_code(join_archive(first, work / "j.sarc"), ErrorCode::integrity_error,
               "join refuses damaged volumes");
    check(!fs::exists(work / "j.sarc"), "a refused join writes nothing");
    again();
    // The same name in one file is no volume.
    write_all(s.dir / "z.part002.sarc", s.single);
    check(describe_archive(s.dir / "z.part002.sarc").has_value(),
          "a whole archive with a volume's name reads");
}

// What salvage_archive writes and says.
struct Saved {
    std::expected<SalvageSummary, seedarc::Error> r;
    Files files;
};
Saved salvage(const fs::path &volume, const fs::path &out) {
    fs::remove_all(out);
    Saved s{salvage_archive(volume, out, {}), {}};
    if (s.r) {
        s.files = tree(out);
    }
    return s;
}
bool among(const Files &some, const Files &all) {
    return std::ranges::all_of(some, [&](const auto &f) {
        const auto it = all.find(f.first);
        return it != all.end() && it->second == f.second;
    });
}

void salvage_tests(const fs::path &work, const char *recipe) {
    const std::string name = std::string{"volumes salvage ("} + recipe + "): ";
    const auto s = make_sample(work, recipe);
    const auto out = work / "out";
    const auto first = part(s.archive, 1), second = part(s.archive, 2), third = part(s.archive, 3);
    const auto again = [&] { restore(s.dir, s.volumes); };
    const auto all = salvage(second, out);
    check(all.r && all.r->complete() && all.files == s.files, name + "nothing missing, all saved");

    // The one frame begins in volume 1. Without 3 the index is gone, the front table is not.
    fs::remove(third);
    auto got = salvage(first, out);
    check(got.r && got.r->end_missing && !got.r->complete() && among(got.files, s.files) &&
              !got.files.empty() && got.files.size() < s.files.size() &&
              got.files.size() + got.r->lost.size() == s.files.size(),
          name + "the end missing: the files before the cut (" + message(got.r) + ", " +
              std::to_string(got.files.size()) + ")");
    const auto without_end = got.files;
    again();
    fs::remove(second);
    got = salvage(third, out);
    check(got.r && got.r->missing_volumes == std::vector<std::uint32_t>{2} &&
              among(got.files, s.files) && !got.files.empty() &&
              got.files.size() + got.r->lost.size() == s.files.size() &&
              got.files.size() <= without_end.size(),
          name + "the middle missing: the files before the hole");
    again();
    // The frame's start is gone: its files are, but their names are known.
    fs::remove(first);
    got = salvage(second, out);
    check_says(got.r, "nothing in the archive", name + "the start missing: nothing to save");
    again();

    // A damaged head does no harm when the neighbours say where the volume belongs.
    auto bytes = s.volumes.at("a.part002.sarc");
    bytes[40] ^= 1;
    write_all(second, bytes);
    got = salvage(first, out);
    check(got.r && got.files == s.files, name + "a damaged head");
    check(!describe_archive(first), name + "a damaged head is still refused elsewhere");
    // A volume of another set is not used.
    again();
    const auto other = work / "other";
    put(work / "in2", {{"x.bin", noise(170'000, 99)}});
    fs::create_directories(other);
    check(pack_tree(work / "in2", other / "a.sarc", options_2(least)).has_value(), name + "other");
    fs::copy_file(part(other / "a.sarc", 2), second, fs::copy_options::overwrite_existing);
    got = salvage(first, out);
    check(got.r && got.r->unusable_volumes == std::vector<std::uint32_t>{2} &&
              among(got.files, s.files),
          name + "another set's volume");
    again();

    // Damage in the piece, everywhere: never a wrong file, never fewer than lie before it.
    for (std::size_t at = 200; at < least; at += 4'999) {
        bytes = s.volumes.at("a.part002.sarc");
        bytes[at] ^= 0x41;
        write_all(second, bytes);
        got = salvage(first, out);
        check(got.r && among(got.files, s.files) && got.files.size() >= 1,
              name + "damage at " + std::to_string(at));
    }
}

// Heads that claim volumes missing by the exabyte cost neither time nor memory.
void huge_hole_tests(const fs::path &work) {
    const auto s = make_sample(work);
    std::vector<std::vector<std::byte>> volumes;
    for (const auto n : {1U, 3U}) {
        const auto bytes = s.volumes.at(part("a.sarc", n).string());
        const auto view = std::as_bytes(std::span{bytes});
        volumes.emplace_back(view.begin(), view.end());
    }
    auto h = *solid::read_volume_head(volumes[1]);
    h.number = 999;
    h.start = std::uint64_t{1} << 62;
    std::ranges::copy(solid::volume_head(h), volumes[1].begin());
    const std::vector<std::span<const std::byte>> spans{volumes.begin(), volumes.end()};
    auto a = solid::volume_bytes_without_index(spans);
    check(a && a->size > h.start, "volumes: a huge hole opens for salvage");
    if (a) {
        const auto began = std::chrono::steady_clock::now();
        const auto plan = solid::plan_salvage(*a, {});
        check(plan && !a->index.entries.empty(), "volumes: what is before the hole is saved");
        check(std::chrono::steady_clock::now() - began < std::chrono::minutes{1},
              "volumes: the hole itself is not read");
    }
}

// Two additions; volumes of either missing.
void salvage_additions_tests(const fs::path &work) {
    const auto s = make_sample(work);
    const Files added{{"c/five.txt", text("five ", 500)}, {"c/six.bin", noise(80'000, 6)}};
    put(work / "more", added);
    const auto more = work / "more";
    check(append_in_place(part(s.archive, 1), std::span{&more, 1}, options_2()).has_value(),
          "volumes salvage: appended");
    const auto grown = contents(s.dir);
    check(grown.size() == 5, "volumes salvage: five volumes");
    for (std::uint32_t gone = 1; gone <= 5; ++gone) {
        restore(s.dir, grown);
        fs::remove(part(s.archive, gone));
        const auto got = salvage(part(s.archive, gone == 5 ? 1 : 5), work / "out");
        Files all = s.files;
        all.insert(added.begin(), added.end());
        check(got.r && !got.r->complete() && among(got.files, all),
              "volumes salvage: only right files");
        check(got.r && among(gone <= 3 ? added : s.files, got.files),
              "volumes salvage: the other addition is whole without volume " +
                  std::to_string(gone));
    }
    // All of the last append missing: that cannot be seen.
    restore(s.dir, s.volumes);
    check(describe_archive(part(s.archive, 1)).has_value(), "volumes: the archive before it");
}

void append_tests(const fs::path &work) {
    const auto s = make_sample(work);
    const auto more = work / "more";
    put(more, {{"c/five.txt", text("five ", 500)}, {"c/six.bin", noise(80'000, 6)}});
    const auto first = part(s.archive, 1);
    const auto marker = solid::volume_marker_path(first);
    check(marker == s.dir / "a.seedarc-append" &&
              marker == solid::volume_marker_path(part(s.archive, 3)),
          "volumes append: the marker's name");
    const auto grow = [&](PackOptions o = options_2()) {
        return append_in_place(part(s.archive, 2), std::span{&more, 1}, o);
    };
    const auto same_before = [&] { return contents(s.dir) == s.volumes; };

    // As it runs: the marker is there and readers see the old archive.
    bool guarded = true;
    std::size_t writes = 0;
    WriteFaults watch;
    watch.after_write = [&](std::uint64_t) {
        if (!fs::exists(marker)) {
            return; // the marker itself being written
        }
        ++writes;
        const auto d = describe_archive(first);
        guarded =
            guarded && d && d->volumes == 3 && !AppendFile::open(first) && !recover_append(first);
    };
    std::expected<AppendSummary, seedarc::Error> r;
    {
        const ScopedWriteFaults scoped{watch};
        r = grow();
    }
    check(r && r->added.volumes == 2 && r->added.max_frame_volumes == 2 && r->leftover.empty() &&
              r->undo && r->undo->old_volumes == 3,
          "volumes append: two new ones (" + message(r) + ")");
    check(guarded && writes > 1, "volumes append: the old archive reads meanwhile");
    const auto grown = contents(s.dir);
    check(grown.size() == 5 && among(s.volumes, grown),
          "volumes append: no old volume changed, no marker left");
    check(verify_archive(first).has_value(), "volumes append: verifies");
    // Joined it is what appending to the one file gives.
    const auto single = work / "one.sarc";
    check(append_in_place(single, std::span{&more, 1}, options_2()).has_value() &&
              join_archive(first, work / "joined.sarc").has_value() &&
              read_all(work / "joined.sarc") == read_all(single),
          "volumes append: the archive's bytes");
    // Once more, with the volumes themselves among the inputs.
    put(s.dir, {{"note.txt", {'n'}}});
    const auto self = append_in_place(first, std::span{&s.dir, 1}, options_2());
    check(self && self->added.files == 1, "volumes append: leaves its own volumes out");
    restore(s.dir, grown);

    // Undo needs the very state the append left.
    if (r && r->undo) {
        // The files were written again above: volume 1 may have a new identity or, on Linux, the
        // old one again.
        auto u = *r->undo;
        u.archive = *AppendFile::identity_of(first);
        auto other = u;
        other.archive.file[0] ^= std::byte{1};
        check_code(undo_append(first, other), ErrorCode::output_conflict,
                   "volumes undo: another file");
        other = u;
        other.new_fingerprint[0] ^= std::byte{1};
        check_code(undo_append(first, other), ErrorCode::output_conflict,
                   "volumes undo: other contents");
        check(contents(s.dir) == grown, "volumes undo: refused, nothing changed");
        check(undo_append(first, u).has_value() && same_before(), "volumes undo: as before");
        check_code(undo_append(first, u), ErrorCode::output_conflict, "volumes undo: only once");
    }

    // Every failure puts everything back.
    std::size_t failed = 0;
    for (std::uint64_t at = 0; at < 90'000; at += 4'001) {
        restore(s.dir, s.volumes);
        WriteFaults f;
        f.fail_write_at = at;
        const ScopedWriteFaults scoped{f};
        if (const auto grew = grow(); !grew) {
            ++failed;
            std::string held;
            for (const auto &[name, bytes] : contents(s.dir)) {
                held += " " + name;
            }
            check(same_before(), "volumes append: a write failing at " + std::to_string(at) +
                                     " leaves the old volumes only, not" + held + " (" +
                                     message(grew) + ")");
        }
    }
    check(failed > 10, "volumes append: writes fail");
    for (int kind = 0; kind < 3; ++kind) {
        restore(s.dir, s.volumes);
        WriteFaults f;
        f.fail_flush = kind == 0;
        f.fail_commit = kind == 1;
        f.corrupt_read_back = kind == 2;
        const ScopedWriteFaults scoped{f};
        check(!grow() && same_before(), "volumes append: a failed publication too");
    }
    auto resized = options_2(least * 2);
    check_code(grow(resized), ErrorCode::invalid_argument, "volumes append: keeps the size");
    fs::remove(part(s.archive, 2));
    check(!append_in_place(first, std::span{&more, 1}, options_2()),
          "volumes append: all of them are needed");

    // Interrupted at every point: any of the new volumes there, with the marker.
    restore(s.dir, s.volumes);
    const auto before = solid::open_volumes(first);
    check(before.has_value(), "volumes recover: sample");
    if (!before) {
        return;
    }
    const auto put_marker = [&](auto change) {
        solid::AppendMarker m{*AppendFile::identity_of(first), before->size,
                              before->index.additions.back().fingerprint, 3};
        change(m);
        fs::remove(marker);
        const auto bytes = solid::marker_bytes(m);
        std::vector<char> chars(bytes.size());
        std::memcpy(chars.data(), bytes.data(), bytes.size());
        write_all(marker, chars);
    };
    const auto unchanged = [](solid::AppendMarker &) {};
    const auto only = [&](bool four, bool five) {
        for (const auto &[n, there] : {std::pair{4U, four}, std::pair{5U, five}}) {
            fs::remove(part(s.archive, n));
            if (there) {
                write_all(part(s.archive, n), grown.at(part("a.sarc", n).string()));
            }
        }
    };
    only(false, true); // the usual one: the last has its name already
    put_marker(unchanged);
    auto d = describe_archive(part(s.archive, 3));
    check(d && d->volumes == 3 && d->unfinished_bytes > 0,
          "volumes recover: reads as before (" + message(d) + ")");
    check_says(grow(), "recover it first", "volumes recover: no append before it");
    auto rec = recover_append(first);
    check(rec && rec->action == Action::cut_back && rec->removed_bytes > 0 && same_before(),
          "volumes recover: the new volume goes (" + message(rec) + ")");
    only(true, false);
    put_marker(unchanged);
    rec = recover_append(part(s.archive, 4)); // asked for by the unfinished one
    check(rec && rec->action == Action::cut_back && same_before(),
          "volumes recover: without the last (" + message(rec) + ")");
    only(true, true);
    put_marker(unchanged);
    rec = recover_append(first);
    check(rec && rec->action == Action::marker_removed && contents(s.dir) == grown,
          "volumes recover: complete but for the marker");
    only(false, false);
    put_marker(unchanged);
    rec = recover_append(first);
    check(rec && rec->action == Action::marker_removed && same_before(),
          "volumes recover: nothing had its name yet");
    rec = recover_append(first);
    check(rec && rec->action == Action::nothing, "volumes recover: nothing to do");

    // Never what is not the append's.
    const auto refuses = [&](const std::string &what) {
        const auto held = contents(s.dir);
        check(!recover_append(first), "volumes recover: refuses " + what);
        check(contents(s.dir) == held, "volumes recover: changes nothing: " + what);
    };
    only(false, false);
    write_all(part(s.archive, 5), {'m', 'i', 'n', 'e'});
    put_marker(unchanged);
    refuses("a foreign file");
    write_all(part(s.archive, 5), s.volumes.at("a.part002.sarc"));
    refuses("a volume of another number");
    write_all(part(s.archive, 5), grown.at("a.part005.sarc"));
    write_all(part(s.archive, 9), {'m', 'i', 'n', 'e'});
    refuses("one foreign file among its own");
    fs::remove(part(s.archive, 9));
    { // another archive's volume of the same number: another set
        const auto other = work / "other";
        fs::create_directories(other);
        put(work / "in2", {{"x.bin", noise(300'000, 99)}});
        check(pack_tree(work / "in2", other / "a.sarc", options_2(least)).has_value(), "other");
        fs::copy_file(part(other / "a.sarc", 5), part(s.archive, 5),
                      fs::copy_options::overwrite_existing);
        refuses("another archive's volume");
    }
    write_all(part(s.archive, 5), grown.at("a.part005.sarc"));
    put_marker([](solid::AppendMarker &m) { m.archive.file[2] ^= std::byte{1}; });
    refuses("another archive's marker");
    check(!describe_archive(first), "volumes recover: nor is it read by that marker");
    put_marker([](solid::AppendMarker &m) { m.fingerprint[2] ^= std::byte{1}; });
    refuses("a marker of other contents");
    put_marker([](solid::AppendMarker &m) { m.volumes = 2; });
    refuses("a marker with the wrong number of volumes");
    write_all(marker, {'x'});
    refuses("a marker that is none");
    fs::remove(marker);
    refuses("a damaged set without a marker");
}
} // namespace

void volume_tests(const fs::path &work) {
    name_tests();
    head_tests();
    cut_tests(work / "cut");
    write_tests(work / "write");
    failure_tests(work / "fail");
    refusal_tests(work / "refuse");
    salvage_tests(work / "salvage-zstd", zstd);
    salvage_tests(work / "salvage-lzma", lzma);
    huge_hole_tests(work / "huge");
    salvage_additions_tests(work / "salvage-two");
    append_tests(work / "append");
}
#else
void volume_tests(const fs::path &) {}
#endif
} // namespace solid_test
