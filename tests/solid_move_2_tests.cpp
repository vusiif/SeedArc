// SPDX-License-Identifier: GPL-3.0-or-later
// Splice, split and remove for format version 2 (ADR-0030): additions keep their notes, front
// tables and their own empty directories; an addition moved out and back has the same bytes.
#include "solid/container_v2.hpp"
#include "solid_test_support.hpp"

#include <stop_token>

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
constexpr const char *recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
constexpr const char *x86 = "solid/zstd-3/g2-r0/frame-16MiB/dedup/x86";

PackOptions options_2(std::string text_of_recipe, bool tables, std::string note = {}) {
    auto o = pack_options(std::move(text_of_recipe), 1);
    o.format = 2;
    o.front_tables = tables;
    o.note = std::move(note);
    return o;
}

template <class T> std::string why(const std::expected<T, seedarc::Error> &r) {
    return r ? std::string{} : ": " + r.error().message;
}

std::expected<SpliceSummary, seedarc::Error> splice(std::vector<fs::path> inputs,
                                                    const fs::path &out, std::size_t jobs = 1) {
    SpliceOptions o;
    o.jobs = jobs;
    return splice_archives(inputs, out, o);
}
std::expected<SplitSummary, seedarc::Error>
split(const fs::path &archive, std::vector<std::uint32_t> generations, const fs::path &out) {
    return split_archive(archive, generations, out, SplitOptions{});
}
std::expected<RemoveSummary, seedarc::Error>
remove_paths(const fs::path &archive, std::vector<std::string> paths, const fs::path &out) {
    RemoveOptions o;
    o.jobs = 1;
    return remove_from_archive(archive, paths, out, o);
}
bool same(const fs::path &a, const fs::path &b) { return read_all(a) == read_all(b); }

// Fails when either archive does not verify (front tables included).
void check_contents(const fs::path &archive, const std::map<std::string, std::vector<char>> &want,
                    const std::string &what) {
    const auto v = verify_archive(archive);
    check(v.has_value(), what + ": verifies" + why(v));
    const auto out = fs::path{archive}.replace_extension("out");
    const auto x = extract_archive(archive, out);
    check(x.has_value(), what + ": extracts" + why(x));
    if (x) {
        check_same_tree(snapshot(out), want, what + ": contents");
        fs::remove_all(out);
    }
}

void move_tests(const fs::path &work) {
    const auto at = [&](const char *name) { return work / name; };
    make_tree(at("a"));
    write_all(at("a2") / "later" / "c.txt", text("later ", 30));
    fs::create_directories(at("a3") / "note-dir");
    write_all(at("b") / "new" / "big", blocks((std::size_t{16} << 20) + 777, 41));
    write_all(at("b") / "new" / "big-copy", blocks((std::size_t{16} << 20) + 777, 41));
    write_all(at("b") / "new" / "x.txt", text("b ", 80));
    fs::create_directories(at("b") / "hollow");

    auto timed = options_2(recipe, true, "first");
    timed.added_time = 12345;
    const auto a = pack_tree(at("a"), at("a.sarc"), timed);
    const auto a2 = append_tree(at("a.sarc"), at("a2"), at("a2.sarc"), options_2(x86, false));
    const auto a3 = append_tree(at("a2.sarc"), at("a3"), at("a3.sarc"), options_2("", true, "dir"));
    const auto b = pack_tree(at("b"), at("b.sarc"), options_2(x86, true, "second"));
    check(a && a2 && a3 && b, "move: inputs" + why(a) + why(a2) + why(a3) + why(b));

    const auto pre = check_splice(std::vector{at("a3.sarc"), at("b.sarc")}, at("ab.sarc"));
    check(pre.ok() && !fs::exists(at("ab.sarc")), "splice v2: the check passes, nothing written");
    const auto s = splice({at("a3.sarc"), at("b.sarc")}, at("ab.sarc"));
    check(s.has_value(), "splice v2" + why(s));
    if (!s) {
        return;
    }
    check(s->files == 9 && pre.files == 9 && s->generations.size() == 4 &&
              s->empty_directories == 2 && pre.empty_directories == 2 && pre.frames == s->frames &&
              pre.bytes_before_trailer < s->archive_bytes,
          "splice v2: numbers");
    auto all = snapshot(at("a"));
    for (const char *more : {"a2", "a3", "b"}) {
        all.merge(snapshot(at(more)));
    }
    check_contents(at("ab.sarc"), all, "splice v2");
    const auto d = describe_archive(at("ab.sarc"));
    check(d && d->format_version == 2 && d->generations[0].note == "first" &&
              d->generations[0].added_time == 12345 && d->generations[2].note == "dir" &&
              d->generations[3].note == "second",
          "splice v2: notes and times go along");
    check(splice({at("a3.sarc"), at("b.sarc")}, at("ab4.sarc"), 4) &&
              same(at("ab4.sarc"), at("ab.sarc")),
          "splice v2: the thread count changes nothing");

    // Progress: bytes and files end at their totals and never fall; the archive stays the same.
    const auto watched = [&](auto options, const char *what, auto &&run) {
        Progress last;
        bool ok = true;
        std::uint64_t phases = 0;
        options.on_progress = [&](const Progress &p) {
            const bool begins = p.phase != last.phase || p.done < last.done;
            ok = ok &&
                 (begins ? p.done == 0 && p.files_done == 0 : p.files_done >= last.files_done) &&
                 p.files_done <= p.files_total && (p.total == 0 || p.done <= p.total);
            phases += p.phase == ProgressPhase::decoding && p.files_total != 0 &&
                              p.files_done == p.files_total && p.files.empty()
                          ? 1U
                          : 0U;
            last = p;
            last.files = {}; // valid only during the call
        };
        check(run(options) && ok && phases > 0, std::string{"progress, version 2: "} + what);
    };
    watched(SpliceOptions{}, "splice", [&](const SpliceOptions &o) {
        return splice_archives(std::vector{at("a3.sarc"), at("b.sarc")}, at("abp.sarc"), o) &&
               same(at("abp.sarc"), at("ab.sarc"));
    });
    watched(RemoveOptions{}, "remove", [&](const RemoveOptions &o) {
        const std::vector<std::string> gone{"new", "hollow"};
        return remove_from_archive(at("ab.sarc"), gone, at("rp.sarc"), o) &&
               same(at("rp.sarc"), at("a3.sarc"));
    });
    watched(VerifyOptions{}, "verify",
            [&](const VerifyOptions &o) { return verify_archive(at("ab.sarc"), o).has_value(); });

    // Out again, byte for byte; choosing the first ones gives the archive as it was then.
    check(split(at("ab.sarc"), {3}, at("s-b.sarc")) && same(at("s-b.sarc"), at("b.sarc")),
          "split v2: B comes back");
    check(split(at("ab.sarc"), {2, 0, 1}, at("s-a3.sarc")) && same(at("s-a3.sarc"), at("a3.sarc")),
          "split v2: A comes back");
    check(split(at("ab.sarc"), {0}, at("s-a.sarc")) && same(at("s-a.sarc"), at("a.sarc")),
          "split v2: the first addition is the first archive");
    check(split(at("ab.sarc"), {0, 1, 2, 3}, at("s-all.sarc")) &&
              same(at("s-all.sarc"), at("ab.sarc")),
          "split v2: everything is the archive itself");
    check(split(at("ab.sarc"), {1, 3}, at("s-13.sarc")).has_value(), "split v2: two apart");
    auto some = snapshot(at("a2"));
    some.merge(snapshot(at("b")));
    check_contents(at("s-13.sarc"), some, "split v2: two apart");

    // Remove: other additions copied, one packed again with its note and tables.
    const auto r = remove_paths(at("ab.sarc"), {"new/big", "later/c.txt"}, at("r.sarc"));
    check(r.has_value(), "remove v2" + why(r));
    all.erase("new/big");
    all.erase("later/c.txt"); // its folder stays, empty
    check_contents(at("r.sarc"), all, "remove v2");
    const auto dr = describe_archive(at("r.sarc"));
    check(r && r->removed_files == 2 && r->files == 7 && r->empty_directories == 3 && dr &&
              dr->generations.size() == 4 && dr->generations[3].note == "second",
          "remove v2: numbers and notes");
    const auto first = read_all(at("a.sarc")), after = read_all(at("r.sarc"));
    check(after.size() > first.size() &&
              std::ranges::equal(std::span{after}.first(first.size()), first),
          "remove v2: additions before the change keep their bytes");
    const auto opened = solid::open_archive(at("r.sarc"));
    check(opened && !opened->index.additions[0].table_bytes.empty() &&
              opened->index.additions[1].table_bytes.empty() &&
              !opened->index.additions[3].table_bytes.empty(),
          "remove v2: front tables where they were");

    // Failures leave nothing behind.
    auto bad = read_all(at("b.sarc"));
    if (const auto o = solid::open_archive(at("b.sarc"))) {
        bad[static_cast<std::size_t>(o->index.frames[0].offset + 40)] ^= 1;
    }
    write_all(at("bad.sarc"), bad);
    const std::vector<std::uint32_t> only{0};
    check(!splice({at("a.sarc"), at("bad.sarc")}, at("no.sarc")) &&
              !split_archive(at("bad.sarc"), only, at("no.sarc"), SplitOptions{}) &&
              !remove_paths(at("bad.sarc"), {"new/x.txt"}, at("no.sarc")),
          "move v2: a damaged frame is not copied");
    std::stop_source stopped;
    stopped.request_stop();
    check(!split_archive(at("ab.sarc"), only, at("no.sarc"), SplitOptions{}, stopped.get_token()),
          "move v2: cancelled");
    check(!fs::exists(at("no.sarc")) && !leftovers(work), "move v2: nothing left behind");
}

void directory_tests(const fs::path &work) {
    const auto at = [&](const char *name) { return work / name; };
    const auto dirs = [](const fs::path &archive) {
        const auto a = solid::open_archive(archive);
        return a ? a->index.directories : std::vector<std::string>{"unreadable" + why(a)};
    };
    const auto pack = [&](const char *in, const char *out) {
        const auto p = pack_tree(at(in), at(out), options_2(recipe, true));
        check(p.has_value(), "directories v2: pack" + why(p));
    };
    using Names = std::vector<std::string>;
    // `d` comes empty and is filled later.
    write_all(at("in") / "k.txt", text("k ", 9));
    fs::create_directories(at("in") / "d");
    write_all(at("more") / "d" / "q" / "x.txt", text("x ", 9));
    pack("in", "0.sarc");
    check(append_tree(at("0.sarc"), at("more"), at("1.sarc"), options_2(recipe, true)).has_value(),
          "directories v2: append");
    check(dirs(at("1.sarc")).empty(), "directories v2: d is not empty any more");
    check(split(at("1.sarc"), {0}, at("s.sarc")) && same(at("s.sarc"), at("0.sarc")),
          "directories v2: without the addition d is empty again");
    check(remove_paths(at("1.sarc"), {"d/q"}, at("r1.sarc")) && same(at("r1.sarc"), at("0.sarc")),
          "directories v2: removing all it brought gives the archive before");
    const auto r = remove_paths(at("1.sarc"), {"d/q/x.txt"}, at("r2.sarc"));
    check(r && r->added_empty_directories == 1 && dirs(at("r2.sarc")) == Names{"d/q"},
          "directories v2: an emptied folder stays with its addition" + why(r));
    const auto r3 = remove_paths(at("1.sarc"), {"d"}, at("r3.sarc"));
    check(r3 && dirs(at("r3.sarc")).empty() && r3->files == 1 && r3->generations.size() == 2 &&
              r3->generations[1].action == RemoveAction::drop,
          "directories v2: a folder goes with everything in it" + why(r3));

    // Nothing left: an empty archive, which can be appended to.
    const auto none = remove_paths(at("1.sarc"), {"d", "k.txt"}, at("none.sarc"));
    const auto dn = describe_archive(at("none.sarc"));
    check(none && none->files == 0 && dn && dn->generations.size() == 1 && dn->files == 0 &&
              verify_archive(at("none.sarc")).has_value(),
          "remove v2: an empty archive" + why(none));
    check(append_tree(at("none.sarc"), at("in"), at("again.sarc"), options_2(recipe, true))
              .has_value(),
          "remove v2: the empty archive takes files again");

    // Joining: directories already there, or filled there, are not listed twice.
    write_all(at("p") / "p.txt", text("p ", 9));
    fs::create_directories(at("p") / "d");
    fs::create_directories(at("only") / "d");
    fs::create_directories(at("other") / "D");
    fs::create_directories(at("third") / "z");
    pack("p", "p.sarc");
    pack("only", "only.sarc");
    pack("other", "other.sarc");
    pack("third", "third.sarc");
    check(splice({at("0.sarc"), at("p.sarc")}, at("j1.sarc")) && dirs(at("j1.sarc")) == Names{"d"},
          "splice v2: one empty directory in both");
    check(splice({at("1.sarc"), at("p.sarc")}, at("j2.sarc")) && dirs(at("j2.sarc")).empty(),
          "splice v2: an empty directory that has files elsewhere");
    check(splice({at("p.sarc"), at("third.sarc")}, at("j3.sarc")) &&
              dirs(at("j3.sarc")) == Names{"d", "z"},
          "splice v2: an archive of directories only may come later");
    check_code(splice({at("p.sarc"), at("only.sarc")}, at("no.sarc")), ErrorCode::invalid_argument,
               "splice v2: an addition that adds nothing");
    check_code(splice({at("p.sarc"), at("other.sarc")}, at("no.sarc")), ErrorCode::output_conflict,
               "splice v2: names that differ in case only");
    check_code(splice({at("0.sarc"), at("1.sarc")}, at("no.sarc")), ErrorCode::output_conflict,
               "splice v2: a path in both");
    check(pack_tree(at("p"), at("v1.sarc"), pack_options(recipe, 1)).has_value(), "version 1");
    check_code(splice({at("0.sarc"), at("v1.sarc")}, at("no.sarc")), ErrorCode::unsupported_feature,
               "splice: not both versions");
    check(!fs::exists(at("no.sarc")) && !leftovers(work), "refusals write nothing");
}
} // namespace

// Only the content: the same fingerprints, and the same bytes whatever extras the archive had.
void strip_tests(const fs::path &work) {
    const auto at = [&](const char *name) { return work / name; };
    make_tree(at("a"));
    write_all(at("b") / "big", blocks((std::size_t{16} << 20) + 777, 43)); // split over frames
    write_all(at("b") / "x.txt", text("b ", 80));
    fs::create_directories(at("b") / "hollow");
    const auto strip = [](const fs::path &from, const fs::path &to, std::size_t jobs = 1) {
        StripOptions o;
        o.jobs = jobs;
        return strip_archive(from, to, o);
    };

    auto timed = options_2(recipe, true, "first");
    timed.added_time = 12345;
    check(pack_tree(at("a"), at("rich1.sarc"), timed).has_value() &&
              append_tree(at("rich1.sarc"), at("b"), at("rich.sarc"), options_2(x86, true, "more"))
                  .has_value() &&
              pack_tree(at("a"), at("plain1.sarc"), options_2(recipe, false)).has_value() &&
              append_tree(at("plain1.sarc"), at("b"), at("plain.sarc"), options_2(x86, false))
                  .has_value(),
          "strip: inputs");
    const auto pre = check_strip(at("rich.sarc"), at("bare.sarc"));
    check(pre.ok() && !fs::exists(at("bare.sarc")), "strip: the check passes, nothing written");
    const auto s = strip(at("rich.sarc"), at("bare.sarc"));
    check(s && s->generations.size() == 2 && s->files == pre.files && s->frames == pre.frames &&
              s->archive_bytes < s->input_archive_bytes,
          "strip: numbers" + why(s));
    check(!same(at("rich.sarc"), at("plain.sarc")) && same(at("bare.sarc"), at("plain.sarc")),
          "strip: the bytes of an archive made without extras");
    check(strip(at("rich.sarc"), at("bare4.sarc"), 4) && same(at("bare4.sarc"), at("bare.sarc")),
          "strip: the thread count changes nothing");
    check(strip(at("bare.sarc"), at("again.sarc")) && same(at("again.sarc"), at("bare.sarc")),
          "strip: again gives the same bytes");
    const auto before = describe_archive(at("rich.sarc"));
    const auto after = describe_archive(at("bare.sarc"));
    bool kept = before && after && after->generations.size() == 2;
    for (std::size_t g = 0; kept && g < 2; ++g) {
        const auto &a = after->generations[g];
        kept = a.content_fingerprint == before->generations[g].content_fingerprint &&
               a.note.empty() && !a.added_time && !a.front_tables;
    }
    check(kept, "strip: fingerprints kept, extras gone");
    auto all = snapshot(at("a"));
    all.merge(snapshot(at("b")));
    check_contents(at("bare.sarc"), all, "strip");

    // An empty archive; version 1; an existing output; a damaged frame.
    fs::create_directories(at("none"));
    auto empty = options_2(recipe, false, "only a note");
    empty.allow_empty = true;
    check(pack_tree(at("none"), at("e.sarc"), empty) && strip(at("e.sarc"), at("e2.sarc")) &&
              verify_archive(at("e2.sarc")).has_value(),
          "strip: an empty archive");
    check(pack_tree(at("a"), at("v1.sarc"), pack_options(recipe, 1)).has_value(), "strip: v1");
    const auto old = strip(at("v1.sarc"), at("no.sarc"));
    check(!old && old.error().code == seedarc::ErrorCode::invalid_argument,
          "strip: version 1 is refused");
    const auto taken = strip(at("rich.sarc"), at("bare.sarc"));
    check(!taken && taken.error().code == seedarc::ErrorCode::output_conflict,
          "strip: an existing output is refused");
    auto bytes = read_all(at("rich.sarc"));
    bytes[bytes.size() / 2] ^= 1; // inside the frames of "big"
    write_all(at("bad.sarc"), bytes);
    const auto bad = strip(at("bad.sarc"), at("no.sarc"));
    check(!bad && !fs::exists(at("no.sarc")), "strip: a damaged frame writes nothing");
}

void move_2_tests(const fs::path &work) {
    move_tests(work / "move");
    strip_tests(work / "strip");
    directory_tests(work / "directories");
}
#endif
} // namespace solid_test
