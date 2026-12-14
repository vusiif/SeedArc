// SPDX-License-Identifier: GPL-3.0-or-later
// Splice and split (ADR-0020): generations moved between archives without recompressing them.
// The key checks: splitting an input's generations back out of a spliced archive gives that
// input byte for byte, and splitting every generation gives the archive itself.
#include "solid_test_support.hpp"

#include <stop_token>

#if defined(_WIN32) || defined(__linux__)
namespace solid_test {
namespace {
std::expected<SpliceSummary, seedarc::Error> splice(std::vector<fs::path> inputs,
                                                    const fs::path &out, std::size_t jobs = 1) {
    SpliceOptions options;
    options.jobs = jobs;
    return splice_archives(inputs, out, options);
}

std::expected<SplitSummary, seedarc::Error>
split(const fs::path &archive, std::vector<std::uint32_t> generations, const fs::path &out) {
    return split_archive(archive, generations, out, SplitOptions{});
}

std::map<std::string, std::vector<char>> merged(std::map<std::string, std::vector<char>> a,
                                                const std::map<std::string, std::vector<char>> &b) {
    a.insert(b.begin(), b.end());
    return a;
}

bool has_issue(const GenerationsCheck &c, ErrorCode code) {
    return std::ranges::any_of(c.issues, [&](const PlanIssue &i) { return i.code == code; });
}
} // namespace

void splice_tests(const fs::path &work) {
    constexpr std::size_t limit = 16u << 20;
    const std::string recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup"; // mapping revision 4
    const auto fastest = find_tier("fastest");                         // revision 5 (x86 filter)
    check(fastest.has_value(), "splice: the fastest tier exists");
    if (!fastest) {
        return;
    }
    const std::string x86{fastest->recipe};

    // A: one generation, revision 4, no empty directories.
    const auto tree_a = work / "sp-a";
    make_tree(tree_a);
    // B: revision 5 with a split file, an alias and an empty directory below a top-level folder
    // that holds files (kept when B's generation is split out on its own).
    const auto tree_b = work / "sp-b";
    write_all(tree_b / "new" / "big", blocks(limit + 777, 41));
    write_all(tree_b / "new" / "twin-1", text("twin ", 80));
    write_all(tree_b / "new" / "twin-2", text("twin ", 80));
    fs::create_directories(tree_b / "new" / "hollow");
    // C: appended to A, so A2 has two generations.
    const auto tree_c = work / "sp-c";
    write_all(tree_c / "later" / "c.txt", text("later generation ", 30));
    // D: a top-level empty directory, kept only when every generation is chosen.
    const auto tree_d = work / "sp-d";
    write_all(tree_d / "d" / "x.txt", text("d ", 20));
    fs::create_directories(tree_d / "lonely");
    // E: only an empty directory, no files.
    const auto tree_e = work / "sp-e";
    fs::create_directories(tree_e / "only");

    const auto a = work / "sp-a.sarc";
    const auto b = work / "sp-b.sarc";
    const auto a2 = work / "sp-a2.sarc";
    const auto d = work / "sp-d.sarc";
    const auto e = work / "sp-e.sarc";
    check(pack_tree(tree_a, a, pack_options(recipe, 1u)).has_value() &&
              pack_tree(tree_b, b, pack_options(x86, 1u)).has_value() &&
              append_tree(a, tree_c, a2, pack_options("", 1u)).has_value() &&
              pack_tree(tree_d, d, pack_options(recipe, 1u)).has_value() &&
              pack_tree(tree_e, e, pack_options(recipe, 1u)).has_value(),
          "splice: inputs packed");

    // A + B: both revisions in one archive, B's recipe last (and so its trailer level).
    const auto ab = work / "sp-ab.sarc";
    const auto pre = check_splice(std::vector{a, b}, ab);
    const auto s = splice({a, b}, ab);
    check(s.has_value(), "splice A + B" + (s ? "" : ": " + s.error().message));
    if (!s) {
        return;
    }
    const auto dab = describe_archive(ab);
    check(dab && dab->generations.size() == 2 && dab->generations[0].recipe == recipe &&
              dab->generations[1].recipe == x86 && dab->recipe == x86 && dab->files == 8 &&
              dab->empty_directories == 1,
          "splice: revisions 4 and 5 in one archive, the last recipe's trailer level");
    check(s->generations.size() == 2 && s->generations[1].input == 1 &&
              s->generations[1].generation == 0 && s->files == 8 && s->empty_directories == 1 &&
              s->input_archive_bytes == fs::file_size(a) + fs::file_size(b) &&
              s->archive_bytes == fs::file_size(ab),
          "splice: summary");
    {
        const auto opened = solid::open_archive(ab);
        check(pre.ok() && pre.path_conflicts == 0 && pre.files == s->files &&
                  pre.frames == s->frames && pre.empty_directories == s->empty_directories &&
                  pre.generations.size() == 2 && opened &&
                  pre.bytes_before_trailer == opened->index.trailer_offset,
              "check_splice predicts the spliced archive");
        // Review 2026-12-14 R12: the size the plan checks against the trailer limit is exact
        // for two generations and empty directories too.
        check(opened && solid::trailer_raw_bytes(opened->index) == opened->index.trailer_raw_bytes,
              "trailer_raw_bytes is exact for a spliced archive");
    }
    check(verify_archive(ab).has_value(), "splice: the result verifies");
    const auto out_ab = work / "sp-ab-out";
    check(extract_archive(ab, out_ab).has_value(), "splice: the result extracts");
    check_same_tree(snapshot(out_ab), merged(snapshot(tree_a), snapshot(tree_b)),
                    "splice: the result holds both inputs");
    check(splice({a, b}, work / "sp-ab-j4.sarc", 4).has_value() &&
              read_all(work / "sp-ab-j4.sarc") == read_all(ab),
          "splice bytes do not depend on the thread count");

    // Nothing recompressed: each input comes back byte for byte.
    check(split(ab, {1}, work / "sp-ab-1.sarc").has_value() &&
              read_all(work / "sp-ab-1.sarc") == read_all(b),
          "split of B's generation out of A + B gives B byte for byte");
    check(split(ab, {0}, work / "sp-ab-0.sarc").has_value() &&
              read_all(work / "sp-ab-0.sarc") == read_all(a),
          "split of A's generation out of A + B gives A byte for byte");
    check(split(ab, {1, 0}, work / "sp-ab-all.sarc").has_value() &&
              read_all(work / "sp-ab-all.sarc") == read_all(ab),
          "split of every generation gives the archive itself");

    // Three inputs, one with two generations; non-adjacent generations split out.
    const auto three = work / "sp-three.sarc";
    const auto st = splice({a2, b, d}, three);
    check(st && st->generations.size() == 4 && st->generations[0].input == 0 &&
              st->generations[1].input == 0 && st->generations[1].generation == 1 &&
              st->generations[2].input == 1 && st->generations[3].input == 2 &&
              st->empty_directories == 2,
          "splice of three archives, generations in order" + (st ? "" : ": " + st.error().message));
    check(split(three, {2}, work / "sp-three-b.sarc").has_value() &&
              read_all(work / "sp-three-b.sarc") == read_all(b),
          "B from the middle of three archives, byte for byte");
    check(split(three, {0, 1}, work / "sp-three-a2.sarc").has_value() &&
              read_all(work / "sp-three-a2.sarc") == read_all(a2),
          "two generations from the front: the appended archive byte for byte");
    {
        const auto gaps = work / "sp-three-03.sarc";
        const auto r = split(three, {3, 0}, gaps);
        const auto dg = describe_archive(gaps);
        const auto out = work / "sp-three-03-out";
        check(r && r->generations.size() == 2 && r->generations[0].generation == 0 &&
                  r->generations[1].generation == 3 && dg && dg->generations.size() == 2 &&
                  dg->empty_directories == 0 && verify_archive(gaps).has_value() &&
                  extract_archive(gaps, out).has_value(),
              "split of generations 0 and 3 (not adjacent)");
        auto want = merged(snapshot(tree_a), snapshot(tree_d));
        want.erase("lonely/"); // top level: dropped when only some generations are chosen
        check_same_tree(snapshot(out), want,
                        "split 0 and 3: their files, no top-level empty directory");
    }
    check(split(d, {0}, work / "sp-d-all.sarc").has_value() &&
              read_all(work / "sp-d-all.sarc") == read_all(d),
          "every generation chosen keeps a top-level empty directory");

    // Review 2026-12-14 R30: generations whose recipe applies the x86 filter, with files the rule
    // filters (synthetic call-heavy PE / ELF images), under two different filtered recipes. The
    // filtered frames are copied as they are: each input splits back out byte for byte.
    {
        const std::string x86_dedup = "solid/zstd-1/g1-r0/frame-16MiB/dedup/x86";
        const auto tree_x = work / "sp-x86-x";
        write_all(tree_x / "bin" / "app.exe", x86_image(Head::pe_x64, 192 * 1024, 51));
        write_all(tree_x / "bin" / "app-copy.exe", x86_image(Head::pe_x64, 192 * 1024, 51));
        write_all(tree_x / "lib" / "libx.so", x86_image(Head::elf_dyn_i386, 64 * 1024, 52));
        write_all(tree_x / "readme.txt", text("x86 generation ", 40));
        const auto tree_y = work / "sp-x86-y";
        write_all(tree_y / "tools" / "tool.exe", x86_image(Head::pe_i386, 96 * 1024, 53));
        write_all(tree_y / "tools" / "arm.exe", x86_image(Head::pe_arm64, 32 * 1024, 54));
        const auto x1 = work / "sp-x86-1.sarc";
        const auto x2 = work / "sp-x86-2.sarc";
        const auto x1_plain = work / "sp-x86-1-plain.sarc";
        check(pack_tree(tree_x, x1, pack_options(x86_dedup, 1u)).has_value() &&
                  pack_tree(tree_y, x2, pack_options(x86, 1u)).has_value() &&
                  pack_tree(tree_x, x1_plain,
                            pack_options("solid/zstd-1/g1-r0/frame-16MiB/dedup", 1u))
                      .has_value(),
              "splice x86: inputs packed");
        // The filter did apply to these inputs: the same tree without it is larger.
        check(fs::file_size(x1) < fs::file_size(x1_plain),
              "splice x86: the filtered input is smaller than the unfiltered one");
        const auto xx = work / "sp-x86.sarc";
        check(check_splice(std::vector{x1, x2}, xx).ok(), "splice x86: the check passes");
        const auto r = splice({x1, x2}, xx);
        check(r.has_value(), "splice x86" + (r ? std::string{} : ": " + r.error().message));
        const auto dx = describe_archive(xx);
        check(dx && dx->generations.size() == 2 && dx->generations[0].recipe == x86_dedup &&
                  dx->generations[1].recipe == x86 && dx->recipe == x86,
              "splice x86: both filtered recipes kept, generation by generation");
        check(verify_archive(xx).has_value(), "splice x86: the result verifies");
        const auto out_xx = work / "sp-x86-out";
        check(extract_archive(xx, out_xx).has_value(), "splice x86: the result extracts");
        check_same_tree(snapshot(out_xx), merged(snapshot(tree_x), snapshot(tree_y)),
                        "splice x86: the result holds both filtered inputs");
        check(splice({x1, x2}, work / "sp-x86-j4.sarc", 4).has_value() &&
                  read_all(work / "sp-x86-j4.sarc") == read_all(xx),
              "splice x86: bytes do not depend on the thread count");
        check(split(xx, {0}, work / "sp-x86-s0.sarc").has_value() &&
                  read_all(work / "sp-x86-s0.sarc") == read_all(x1),
              "split x86: the first filtered input back byte for byte");
        check(split(xx, {1}, work / "sp-x86-s1.sarc").has_value() &&
                  read_all(work / "sp-x86-s1.sarc") == read_all(x2),
              "split x86: the second filtered input back byte for byte");
        // With an unfiltered (revision 4) generation in front: A, then the filtered X1.
        const auto ax = work / "sp-a-x86.sarc";
        check(splice({a, x1}, ax).has_value() && verify_archive(ax).has_value() &&
                  split(ax, {1}, work / "sp-a-x86-1.sarc").has_value() &&
                  read_all(work / "sp-a-x86-1.sarc") == read_all(x1),
              "splice x86 after a revision 4 generation, and split back out");
    }

    // An archive with no files may come first only.
    check_code(splice({a, e}, work / "sp-ae.sarc"), ErrorCode::invalid_argument,
               "an archive without files after the first is refused");
    {
        const auto ea = work / "sp-ea.sarc";
        const auto r = splice({e, a}, ea);
        const auto dea = describe_archive(ea);
        check(r && dea && dea->generations.size() == 2 && dea->generations[0].files == 0 &&
                  dea->empty_directories == 1 && verify_archive(ea).has_value(),
              "an archive without files may come first" + (r ? "" : ": " + r.error().message));
        check(split(ea, {1}, work / "sp-ea-1.sarc").has_value() &&
                  read_all(work / "sp-ea-1.sarc") == read_all(a),
              "split after a leading empty-directory generation gives A");
        // Review 2026-12-14 R11: E+A has files, but its generation 0 has none; after the first
        // input it would be a later generation without files. The check says so, nothing is
        // written.
        const auto late = check_splice(std::vector{b, ea}, work / "sp-b-ea.sarc");
        check(has_issue(late, ErrorCode::invalid_argument),
              "check_splice: an input whose first generation has no files, after the first");
        check_code(splice({b, ea}, work / "sp-b-ea.sarc"), ErrorCode::invalid_argument,
                   "splice refuses it before writing");
        check(!fs::exists(work / "sp-b-ea.sarc") && !leftovers(work), "and writes nothing");
        check_code(split(ea, {0}, work / "sp-ea-0.sarc"), ErrorCode::invalid_argument,
                   "a split with neither files nor kept directories is refused");
    }

    // Refusals: path clashes (all listed by the check), limits, the generation list, the output.
    {
        const auto c = check_splice(std::vector{a, a}, work / "sp-aa.sarc");
        check(!c.ok() && c.path_conflicts == 5 && c.issues.size() == 5 &&
                  c.issues.front().code == ErrorCode::output_conflict &&
                  c.issues.front().input == 1u,
              "check_splice lists every path held twice");
        check_code(splice({a, a}, work / "sp-aa.sarc"), ErrorCode::output_conflict,
                   "an archive spliced with itself is refused");
        write_all(work / "sp-case" / "A" / "x.txt", text("case ", 3));
        write_all(work / "sp-file-dir" / "a", text("file where a directory is ", 3));
        check(pack_tree(work / "sp-case", work / "sp-case.sarc", pack_options(recipe, 1u)) &&
                  pack_tree(work / "sp-file-dir", work / "sp-file-dir.sarc",
                            pack_options(recipe, 1u)),
              "splice: clash inputs packed");
        const auto case_check =
            check_splice(std::vector{a, work / "sp-case.sarc"}, work / "sp-x.sarc");
        check(!case_check.ok() && case_check.path_conflicts == 0 &&
                  has_issue(case_check, ErrorCode::output_conflict),
              "check_splice reports a clash of case");
        check_code(splice({a, work / "sp-case.sarc"}, work / "sp-x.sarc"),
                   ErrorCode::output_conflict, "paths differing only in case are refused");
        check_code(splice({a, work / "sp-file-dir.sarc"}, work / "sp-x.sarc"),
                   ErrorCode::output_conflict,
                   "a file where another archive has a directory is refused");
        check_code(splice({a}, work / "sp-x.sarc"), ErrorCode::invalid_argument,
                   "splice of one archive is refused");
        const std::vector<fs::path> too_many(solid::max_generations + 1, a);
        check_code(splice(too_many, work / "sp-x.sarc"), ErrorCode::resource_limit,
                   "more generations than an archive may hold are refused");
        check_code(split(ab, {}, work / "sp-x.sarc"), ErrorCode::invalid_argument,
                   "no generation chosen");
        check_code(split(ab, {2}, work / "sp-x.sarc"), ErrorCode::invalid_argument,
                   "a generation out of range");
        check_code(split(ab, {1, 1}, work / "sp-x.sarc"), ErrorCode::invalid_argument,
                   "a generation given twice");
        const std::vector<std::uint32_t> none;
        const auto sc = check_split(ab, none, ab);
        check(has_issue(sc, ErrorCode::invalid_argument) &&
                  has_issue(sc, ErrorCode::output_conflict),
              "check_split lists an empty choice and an existing output together");
        check_code(splice({a, b}, ab), ErrorCode::output_conflict,
                   "splice never replaces its output");
        check_code(splice({a, b}, a), ErrorCode::output_conflict, "the output may not be an input");
        check_code(split(ab, {0}, ab), ErrorCode::output_conflict,
                   "split may not write over its input");
#ifdef _WIN32
        auto upper = ab.filename().string();
        std::ranges::transform(upper, upper.begin(), [](char ch) {
            return ch >= 'a' && ch <= 'z' ? static_cast<char>(ch - 'a' + 'A') : ch;
        });
        check_code(split(ab, {0}, ab.parent_path() / upper), ErrorCode::output_conflict,
                   "the input under another case is refused as the output");
#endif
        check(!fs::exists(work / "sp-aa.sarc") && !fs::exists(work / "sp-x.sarc") &&
                  !fs::exists(work / "sp-ae.sarc") && !fs::exists(work / "sp-ea-0.sarc"),
              "refused splices and splits write nothing");
    }

    // Damaged inputs: index damage is found by the check, frame damage only by the operation.
    {
        const auto bytes = read_all(a);
        const auto opened = solid::open_archive(a);
        check(opened.has_value(), "splice: A opens");
        if (opened) {
            auto damaged = bytes;
            const auto &f = opened->index.frames.front();
            damaged[static_cast<std::size_t>(f.offset + f.stored / 2)] ^= 0x5a;
            write_all(work / "sp-frame.sarc", damaged);
            const auto c = check_splice(std::vector{work / "sp-frame.sarc", b}, work / "sp-y.sarc");
            const auto r = splice({work / "sp-frame.sarc", b}, work / "sp-y.sarc");
            // The frame is decoded before its stored bytes are copied (solid::visit_files): the
            // damage is a decoding or file checksum failure, as in extract_archive.
            check(c.ok() && !r && r.error().code == ErrorCode::integrity_error,
                  "a damaged frame passes the check and fails the splice");
        }
        auto truncated = bytes;
        truncated.resize(truncated.size() - 7);
        write_all(work / "sp-cut.sarc", truncated);
        const auto c = check_splice(std::vector{b, work / "sp-cut.sarc"}, work / "sp-y.sarc");
        check(!c.ok() && c.issues.front().input == 1u &&
                  c.issues.front().code == ErrorCode::malformed_archive,
              "check_splice names the truncated input");
        check_code(splice({b, work / "sp-cut.sarc"}, work / "sp-y.sarc"),
                   ErrorCode::malformed_archive, "a truncated input is refused");
        check_code(split(work / "sp-cut.sarc", {0}, work / "sp-y.sarc"),
                   ErrorCode::malformed_archive, "split of a truncated archive is refused");
        check(!fs::exists(work / "sp-y.sarc"), "damaged inputs leave no output");
    }

    // Cancellation and progress.
    {
        std::stop_source stopped;
        stopped.request_stop();
        check_code(splice_archives(std::vector{a, b}, work / "sp-z.sarc", SpliceOptions{},
                                   stopped.get_token()),
                   ErrorCode::cancelled, "splice cancelled before it starts");
        std::stop_source midway;
        SplitOptions options;
        options.on_progress = [&](const Progress &p) {
            if (p.phase == ProgressPhase::decoding && p.done > 0) {
                midway.request_stop();
            }
        };
        const std::vector<std::uint32_t> one{1};
        check_code(split_archive(ab, one, work / "sp-z.sarc", options, midway.get_token()),
                   ErrorCode::cancelled, "split cancelled while copying");
        check(!fs::exists(work / "sp-z.sarc"), "cancelled operations leave no output");

        std::vector<Progress> seen;
        SpliceOptions watched;
        watched.on_progress = [&](const Progress &p) { seen.push_back(p); };
        check(splice_archives(std::vector{a, b}, work / "sp-p.sarc", watched).has_value() &&
                  read_all(work / "sp-p.sarc") == read_all(ab),
              "splice with progress reports gives the same bytes");
        const auto last_of = [&](ProgressPhase phase) {
            std::optional<Progress> last;
            for (const auto &p : seen) {
                if (p.phase == phase) {
                    last = p;
                }
            }
            return last;
        };
        const auto dec = last_of(ProgressPhase::decoding);
        const auto chk = last_of(ProgressPhase::checking);
        check(!seen.empty() && seen.front().phase == ProgressPhase::decoding &&
                  seen.front().done == 0 && dec && dab && dec->total == dab->expanded_bytes &&
                  dec->done == dec->total && chk && chk->total == fs::file_size(ab) &&
                  chk->done == chk->total && seen.back().phase == ProgressPhase::checking,
              "splice reports decoding, then checking, each to its total");
    }

    // An input replaced between the check and the copy: refused, no output.
    {
        const auto dc = work / "sp-dc.sarc";
        fs::copy_file(d, dc);
        SpliceOptions options;
        bool replaced = false;
        options.on_progress = [&](const Progress &) {
            if (!replaced) {
                replaced = true;
                fs::copy_file(a2, dc, fs::copy_options::overwrite_existing);
            }
        };
        check_code(splice_archives(std::vector{b, a, dc}, work / "sp-r.sarc", options),
                   ErrorCode::io_error, "an input replaced after the check is refused");
        check(replaced && !fs::exists(work / "sp-r.sarc"), "the replaced input leaves no output");
    }

    // As many inputs as an archive may hold generations. Every input open at once would fail
    // first on the per-process limits (1024 descriptors on Linux, 512 C runtime streams on
    // Windows); inputs are opened one at a time.
    {
        std::vector<fs::path> many;
        bool packed = true;
        for (std::uint32_t i = 0; i < solid::max_generations && packed; ++i) {
            const auto tree = work / "sp-many" / ("t" + std::to_string(i));
            write_all(tree / ("f" + std::to_string(i) + ".txt"),
                      text("generation " + std::to_string(i), 1));
            many.push_back(work / "sp-many" / ("p" + std::to_string(i) + ".sarc"));
            packed = pack_tree(tree, many.back(), pack_options(recipe, 1u)).has_value();
        }
        check(packed, "splice: many inputs packed");
        const auto all = work / "sp-many.sarc";
        const auto r = splice(many, all);
        check(r && r->generations.size() == solid::max_generations,
              "splice takes max_generations inputs");
        const auto last = work / "sp-many-last.sarc";
        check(r && split(all, {solid::max_generations - 1}, last).has_value() &&
                  read_all(last) == read_all(many.back()),
              "the last of max_generations inputs splits back out byte for byte");
        many.push_back(a);
        const auto c = check_splice(many, work / "sp-y.sarc");
        check(!c.ok() && has_issue(c, ErrorCode::resource_limit), "one input more is refused");
        fs::remove_all(work / "sp-many");
    }
    check(!leftovers(work), "splice and split leave no temporaries");
}
} // namespace solid_test
#endif
