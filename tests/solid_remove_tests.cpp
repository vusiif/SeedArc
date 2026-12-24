// SPDX-License-Identifier: GPL-3.0-or-later
// ADR-0021: remove_from_archive, check_remove and pure D2/D1/D4 planning tests.
#include "solid/remove.hpp"
#include "solid_test_support.hpp"

#include <atomic>
#include <stop_token>

namespace solid_test {
namespace {

solid::Index
make_plan_index(std::initializer_list<
                    std::pair<std::uint32_t, std::vector<std::pair<std::string, std::uint64_t>>>>
                    gens,
                std::vector<std::string> dirs) {
    solid::Index idx;
    const auto rec = *solid::parse_recipe("solid/zstd-1/g1-r0/frame-16MiB/dedup");
    for (const auto &[unused_id, files] : gens) {
        (void)unused_id;
        solid::Generation g;
        g.recipe = rec;
        g.first_file = static_cast<std::uint32_t>(idx.entries.size());
        for (const auto &[path, sz] : files) {
            solid::Entry e;
            e.path = path;
            e.size = sz;
            idx.entries.push_back(std::move(e));
        }
        g.end_file = static_cast<std::uint32_t>(idx.entries.size());
        idx.generations.push_back(std::move(g));
    }
    idx.directories = std::move(dirs);
    return idx;
}

std::vector<char> minimal_png_bytes(std::size_t extra) {
    static constexpr std::array<unsigned char, 33> hdr{
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00,
        0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
        0x00, 0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xDE,
    };
    std::vector<char> out;
    out.reserve(hdr.size() + extra);
    for (unsigned char b : hdr) {
        out.push_back(static_cast<char>(b));
    }
    std::uint32_t s = 0x12345678U;
    for (std::size_t i = 0; i < extra; ++i) {
        s = s * 1664525U + 1013904223U;
        out.push_back(static_cast<char>(s >> 24));
    }
    return out;
}

} // namespace

void remove_plan_tests() {
    // 1. File empties parent: a/b/x.txt -> records a/b.
    {
        const auto idx = make_plan_index({{0, {{"a/b/x.txt", 10}, {"top.txt", 5}}}}, {});
        const std::vector<std::string> rm{"a/b/x.txt"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.issues.empty(), "remove plan: file empties parent ok");
        check(p.new_directories == std::vector<std::string>{"a/b"}, "remove plan: D2 records a/b");
        check(p.added_empty_directories == 1, "remove plan: added_empty_directories == 1");
    }

    // 2. Dir empties parent: remove a/b -> records a.
    {
        const auto idx = make_plan_index({{0, {{"a/b/x.txt", 10}, {"top.txt", 5}}}}, {});
        const std::vector<std::string> rm{"a/b/"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.issues.empty(), "remove plan: dir empties parent ok");
        check(p.new_directories == std::vector<std::string>{"a"},
              "remove plan: D2 records a when a/b removed");
    }

    // 3. Sibling file / deeper sibling / sibling recorded empty dir prevent recording parent.
    {
        const auto idx = make_plan_index(
            {{0, {{"a/x.txt", 1}, {"a/sub/y.txt", 1}, {"b/x.txt", 1}, {"c/x.txt", 1}}}},
            {"b/empty"});
        const std::vector<std::string> rm{"a/x.txt", "b/x.txt"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.issues.empty(), "remove plan: siblings ok");
        check(p.new_directories == std::vector<std::string>{"b/empty"},
              "remove plan: sibling file & sibling empty dir prevent parent recording");
        check(p.added_empty_directories == 0, "remove plan: 0 added empty dirs");
    }

    // 4. Nested emptied dirs: removing a/b/c/x.txt AND a/y.txt -> ONLY a/b/c recorded (leaf).
    {
        const auto idx =
            make_plan_index({{0, {{"a/b/c/x.txt", 1}, {"a/y.txt", 1}, {"z.txt", 1}}}}, {});
        const std::vector<std::string> rm{"a/b/c/x.txt", "a/y.txt"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.issues.empty(), "remove plan: nested emptied dirs ok");
        check(p.new_directories == std::vector<std::string>{"a/b/c"},
              "remove plan: nested emptied dirs keeps deepest leaf a/b/c only");
    }

    // 5. Overlapping selection: removing a/b AND a/b/c/x.txt -> ONLY a recorded (a/b is gone).
    {
        const auto idx = make_plan_index({{0, {{"a/b/c/x.txt", 1}, {"z.txt", 1}}}}, {});
        const std::vector<std::string> rm{"a/b", "a/b/c/x.txt"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.issues.empty(), "remove plan: overlapping selection ok");
        check(p.new_directories == std::vector<std::string>{"a"},
              "remove plan: overlapping selection records a, not a/b/c");
    }

    // 6. Byte-order '-' vs '/': a-b/x.txt must not confuse prefix checks on a/c/y.txt.
    {
        const auto idx =
            make_plan_index({{0, {{"a-b/x.txt", 1}, {"a/c/y.txt", 1}, {"a.d/k.txt", 1}}}}, {});
        const std::vector<std::string> rm{"a/c/y.txt"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.issues.empty(), "remove plan: dash/dot sibling ok");
        check(p.new_directories == std::vector<std::string>{"a/c"},
              "remove plan: dash/dot sibling records a/c");
        const std::vector<std::string> rm_a{"a"};
        const auto pa = solid::plan_removal(idx, rm_a);
        check(pa.issues.empty() && pa.removed_file_count == 1 && pa.kept_files == 2,
              "remove plan: removing 'a' does not match a-b or a.d");
        check(pa.new_directories.empty(), "remove plan: top-level 'a' records no empty dir");
    }

    // 7. Removing recorded empty dir a/b -> records a; removing dir holding deeper empty dir a/b/c
    //    -> removes a/b/c and records a.
    {
        const auto idx = make_plan_index({{0, {{"keep.txt", 1}}}}, {"a/b", "p/q/r"});
        const std::vector<std::string> rm{"a/b", "p/q"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.issues.empty(), "remove plan: remove empty dirs ok");
        check(p.removed_empty_directories == 2, "remove plan: 2 empty dirs removed");
        check(p.new_directories == std::vector<std::string>{"a", "p"},
              "remove plan: removing empty dirs records their emptied parents");
        check(p.added_empty_directories == 2, "remove plan: 2 empty dirs added");
        check(p.generations[0].action == RemoveAction::copy,
              "remove plan: empty-dir-only removal copies generation untouched");
    }

    // 8. Cross-generation sibling prevents empty dir.
    {
        const auto idx = make_plan_index({{0, {{"a/x.txt", 1}}}, {1, {{"a/y.txt", 1}}}}, {});
        const std::vector<std::string> rm{"a/x.txt"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.issues.empty(), "remove plan: cross-gen ok");
        check(p.new_directories.empty(), "remove plan: cross-gen sibling keeps a non-empty");
        check(p.generations[0].action == RemoveAction::drop && !p.generations[0].new_generation,
              "remove plan: emptied gen 0 dropped");
        check(p.generations[1].action == RemoveAction::copy &&
                  p.generations[1].new_generation == 0U,
              "remove plan: gen 1 shifts to 0");
    }

    // 9. All files removed leaving D2 empty dir: gen 0 stays as 0-file rebuild, gen 1 dropped.
    {
        const auto idx = make_plan_index({{0, {{"sub/x.txt", 10}}}, {1, {{"top.txt", 20}}}}, {});
        const std::vector<std::string> rm{"sub/x.txt", "top.txt"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.issues.empty(), "remove plan: all files removed leaving D2 dir ok");
        check(p.kept_files == 0 && p.new_directories == std::vector<std::string>{"sub"},
              "remove plan: 0 kept files, sub recorded");
        check(p.generations[0].action == RemoveAction::rebuild &&
                  p.generations[0].new_generation == 0U && p.generations[0].kept_files == 0,
              "remove plan: gen 0 kept as 0-file rebuild");
        check(p.generations[1].action == RemoveAction::drop && !p.generations[1].new_generation,
              "remove plan: gen 1 dropped");
    }

    // 10. D4 empty archive refusal & bad/empty path refusals.
    {
        const auto idx = make_plan_index({{0, {{"top.txt", 1}}}}, {});
        const std::vector<std::string> rm_all{"top.txt"};
        const auto p_empty = solid::plan_removal(idx, rm_all);
        check(!p_empty.issues.empty() && p_empty.issues.front().code == ErrorCode::invalid_argument,
              "remove plan: D4 empty archive refused");

        const std::vector<std::string> empty_paths;
        const auto p_none = solid::plan_removal(idx, empty_paths);
        check(!p_none.issues.empty() && p_none.issues.front().code == ErrorCode::invalid_argument,
              "remove plan: empty path list refused");

        const std::vector<std::string> bad_paths{"", "/", "missing1", "missing2"};
        const auto p_bad = solid::plan_removal(idx, bad_paths);
        check(p_bad.issues.size() == 4, "remove plan: all 4 bad paths reported");
    }

    // 11. The rule, path by path: itself or anything below it, and no name that only starts alike.
    {
        const auto idx = make_plan_index(
            {{0, {{"a", 1}, {"ab/c", 1}, {"d/e/f", 1}, {"d/e.txt", 1}, {"d/ef/g", 1}}},
             {1, {{"d/e/h/i", 1}, {"z/a", 1}}}},
            {"d/e/none", "d/en", "q/r"});
        const std::vector<std::string> rm{"d/e/", "a", "d/e/f", "q", "ab/c/x", "d/e"};
        const auto p = solid::plan_removal(idx, rm);
        check(p.removed_files == decltype(p.removed_files){1, 0, 1, 0, 0, 1, 0} &&
                  p.removed_dirs == decltype(p.removed_dirs){1, 0, 1},
              "remove plan: a path selects itself and what is below it");
        check(p.issues.size() == 1 && p.issues[0].message.ends_with("ab/c/x"),
              "remove plan: a path below a file selects nothing");
    }

    // 12. Naming every file one by one: a quarter of an hour if each name looked at every file.
    {
        std::vector<std::pair<std::string, std::uint64_t>> files;
        std::vector<std::string> rm;
        for (int i = 0; i < 300'000; ++i) {
            files.emplace_back("folder/file-" + std::to_string(i), 1);
            rm.push_back(files.back().first);
        }
        files.emplace_back("kept", 1);
        const auto p = solid::plan_removal(make_plan_index({{0, std::move(files)}}, {}), rm);
        check(p.issues.empty() && p.removed_file_count == rm.size() && p.kept_files == 1,
              "remove plan: many paths at once");
    }
}

#if defined(_WIN32) || defined(__linux__)
void remove_tests(const fs::path &work) {
    const auto dir = work / "remove";
    fs::create_directories(dir);

    // ---- 1. Single-generation byte identity (rev 6 /store + k>1 + dedup primary removed + D2) ---
    {
        const auto in = dir / "g1-in";
        const auto dup_text = text("duplicate content for primary promotion ", 120);
        const auto png = minimal_png_bytes(4096);
        write_all(in / "a" / "first.txt", dup_text);
        write_all(in / "b" / "second.txt", dup_text); // alias of a/first.txt
        write_all(in / "img" / "pic.png", png);       // store_group in rev 6
        write_all(in / "only" / "gone.txt", text("empties parent ", 40));
        write_all(in / "top-drop.txt", text("top level ", 20));
        fs::create_directories(in / "keep-hollow");

        const std::string recipe = "solid/zstd-3/g2-r1/frame-16MiB/dedup/x86/store";
        const auto orig = dir / "g1.sarc";
        auto opts = pack_options(recipe, 1);
        opts.time_resolution_ns = exact_time_resolution_ns;
        const auto packed = pack_tree(in, orig, opts);
        check(packed.has_value(), "remove g1: pack succeeds");

        const auto after = dir / "g1-removed.sarc";
        const std::vector<std::string> to_remove{"a/first.txt", "only/gone.txt", "top-drop.txt"};
        const auto chk = check_remove(orig, to_remove, after);
        check(chk.ok() && chk.removed_files == 3 && chk.kept_files == 2 &&
                  chk.added_empty_directories == 2 && chk.kept_empty_directories == 3 &&
                  chk.generations.size() == 1 && chk.generations[0].action == RemoveAction::rebuild,
              "remove g1: check_remove plan matches");
        check(!fs::exists(after), "remove g1: check_remove writes nothing");

        RemoveOptions ro;
        ro.jobs = 2;
        const auto rm = remove_from_archive(orig, to_remove, after, ro);
        check(rm.has_value(), "remove g1: remove succeeds");
        if (rm) {
            check(rm->removed_files == 3 && rm->files == 2 && rm->empty_directories == 3 &&
                      rm->added_empty_directories == 2 && rm->leftover.empty(),
                  "remove g1: summary counts match");
        }
        check(verify_archive(after).has_value(), "remove g1: verify succeeds");

        // Compare byte-for-byte with packing the remaining tree + D2 empty dirs directly.
        const auto ref_tree = dir / "g1-ref-tree";
        const auto ext = extract_archive(after, ref_tree);
        check(ext.has_value(), "remove g1: extract succeeds");
        check(fs::is_directory(ref_tree / "a") && fs::is_directory(ref_tree / "only") &&
                  fs::is_directory(ref_tree / "keep-hollow"),
              "remove g1: D2 empty dirs and existing empty dir extracted");
        check(!fs::exists(ref_tree / "a" / "first.txt") &&
                  !fs::exists(ref_tree / "only" / "gone.txt") &&
                  !fs::exists(ref_tree / "top-drop.txt"),
              "remove g1: removed files absent");
        check(read_all(ref_tree / "b" / "second.txt") == dup_text &&
                  read_all(ref_tree / "img" / "pic.png") == png,
              "remove g1: kept alias and stored PNG intact");

        const auto ref_arc = dir / "g1-ref.sarc";
        check(pack_tree(ref_tree, ref_arc, opts).has_value(), "remove g1: pack ref tree");
        check(read_all(after) == read_all(ref_arc),
              "remove g1: matches pack_tree of remaining tree + D2 dirs byte-for-byte");

        // Determinism: jobs=1, jobs=4, reversed & duplicate path order produce identical bytes.
        const auto after_j1 = dir / "g1-removed-j1.sarc";
        RemoveOptions ro1;
        ro1.jobs = 1;
        const std::vector<std::string> dup_order{"top-drop.txt", "only/gone.txt", "a/first.txt",
                                                 "a/first.txt"};
        check(remove_from_archive(orig, dup_order, after_j1, ro1).has_value(),
              "remove g1: j1 + reordered/duplicate paths succeeds");
        check(read_all(after) == read_all(after_j1),
              "remove g1: byte-identical across jobs and path order");
    }

    // ---- 2. Multi-generation (rev 4 + rev 5 + rev 6): copy, rebuild, drop, prefix identity ------
    {
        const auto g0_dir = dir / "mg-g0";
        const auto g1_dir = dir / "mg-g1";
        const auto g2_dir = dir / "mg-g2";
        write_all(g0_dir / "g0" / "keep0.txt", text("gen0 keep ", 100));
        write_all(g0_dir / "g0" / "drop0.txt", text("gen0 drop ", 50));
        fs::create_directories(g0_dir / "empty-top" / "inner");

        write_all(g1_dir / "g1" / "keep1.txt", text("gen1 keep ", 80));
        write_all(g1_dir / "g1" / "drop1.txt", text("gen1 drop ", 60));

        write_all(g2_dir / "g2" / "keep2.png", minimal_png_bytes(8192));
        write_all(g2_dir / "g2" / "drop2.txt", text("gen2 drop ", 70));

        const auto a0 = dir / "mg0.sarc";
        const auto a1 = dir / "mg1.sarc";
        const auto a2 = dir / "mg2.sarc";
        check(pack_tree(g0_dir, a0, pack_options("solid/zstd-1/g1-r0/frame-16MiB/dedup", 1))
                  .has_value(),
              "remove mg: pack g0 (rev 4)");
        check(append_tree(a0, g1_dir, a1,
                          pack_options("solid/lzma2-1/g1-r0/frame-16MiB/dedup/x86", 1))
                  .has_value(),
              "remove mg: append g1 (rev 5)");
        check(append_tree(a1, g2_dir, a2,
                          pack_options("solid/zstd-3/g1-r0/frame-16MiB/dedup/x86/store", 1))
                  .has_value(),
              "remove mg: append g2 (rev 6)");

        // 2a. Remove file only in gen 2: gens 0 & 1 copied verbatim (prefix bytes identical!).
        const auto r_last = dir / "mg-last.sarc";
        const std::vector<std::string> p_last{"g2/drop2.txt"};
        const auto s_last = remove_from_archive(a2, p_last, r_last);
        check(s_last.has_value(), "remove mg: remove in last gen succeeds");
        if (s_last) {
            check(s_last->generations.size() == 3 &&
                      s_last->generations[0].action == RemoveAction::copy &&
                      s_last->generations[1].action == RemoveAction::copy &&
                      s_last->generations[2].action == RemoveAction::rebuild,
                  "remove mg: gens 0,1 copied and gen 2 rebuilt");
        }
        check(verify_archive(r_last).has_value(), "remove mg: verify last-gen remove");
        const auto old_open = solid::open_archive(a2);
        const auto new_open = solid::open_archive(r_last);
        check(old_open.has_value() && new_open.has_value(), "remove mg: reopen both");
        if (old_open && new_open) {
            const auto prefix_len = old_open->index.generations[2].record_offset;
            const auto old_bytes = read_all(a2);
            const auto new_bytes = read_all(r_last);
            check(old_bytes.size() >= prefix_len && new_bytes.size() >= prefix_len &&
                      std::equal(old_bytes.begin(),
                                 old_bytes.begin() + static_cast<std::ptrdiff_t>(prefix_len),
                                 new_bytes.begin()),
                  "remove mg: bytes before last gen are byte-for-byte identical");
            check(new_open->index.generations[2].recipe == old_open->index.generations[2].recipe,
                  "remove mg: rebuilt gen 2 preserves rev 6 recipe");
        }

        // 2b. Remove file only in middle gen 1: gens 0 & 2 copied, gen 1 rebuilt with rev 5.
        const auto r_mid = dir / "mg-mid.sarc";
        const std::vector<std::string> p_mid{"g1/drop1.txt"};
        const auto s_mid = remove_from_archive(a2, p_mid, r_mid);
        check(s_mid.has_value(), "remove mg: middle gen remove succeeds");
        if (s_mid) {
            check(s_mid->generations[0].action == RemoveAction::copy &&
                      s_mid->generations[1].action == RemoveAction::rebuild &&
                      s_mid->generations[2].action == RemoveAction::copy,
                  "remove mg: middle gen rebuilt, outer gens copied");
        }
        check(verify_archive(r_mid).has_value(), "remove mg: verify middle-gen remove");

        // 2c. Remove all files of gen 1: gen 1 dropped, gen 2 shifts to 1, matches split {0,2}.
        const auto r_drop1 = dir / "mg-drop1.sarc";
        const std::vector<std::string> p_drop1{"g1"};
        const auto s_drop1 = remove_from_archive(a2, p_drop1, r_drop1);
        check(s_drop1.has_value(), "remove mg: drop gen 1 succeeds");
        if (s_drop1) {
            check(s_drop1->generations[1].action == RemoveAction::drop &&
                      !s_drop1->generations[1].new_generation &&
                      s_drop1->generations[2].new_generation == 1U,
                  "remove mg: gen 1 dropped and gen 2 shifted to 1");
        }
        const auto split02 = dir / "mg-split02.sarc";
        const std::vector<std::uint32_t> keep02{0, 2};
        check(split_archive(a2, keep02, split02, SplitOptions{}).has_value(),
              "remove mg: split {0,2}");
        const auto l_drop1 = list_archive(r_drop1);
        const auto l_split02 = list_archive(split02);
        check(l_drop1.has_value() && l_split02.has_value() &&
                  l_drop1->files.size() == l_split02->files.size(),
              "remove mg: drop gen 1 file count matches split {0,2}");
        check(verify_archive(r_drop1).has_value(), "remove mg: verify drop gen 1");

        // 2d. Remove all files of last gen 2: header trailer_level updates to gen 1's recipe.
        const auto r_drop2 = dir / "mg-drop2.sarc";
        const std::vector<std::string> p_drop2{"g2"};
        const auto s_drop2 = remove_from_archive(a2, p_drop2, r_drop2);
        check(s_drop2.has_value(), "remove mg: drop last gen succeeds");
        const auto d_drop2 = describe_archive(r_drop2);
        check(d_drop2.has_value() && d_drop2->generations.size() == 2 &&
                  d_drop2->recipe == "solid/lzma2-1/g1-r0/frame-16MiB/dedup/x86" &&
                  d_drop2->trailer_level == 19,
              "remove mg: dropping last gen updates header trailer_level");

        // 2e. Remove only a recorded empty directory: all 3 gens copied, parent empty-top recorded.
        const auto r_edir = dir / "mg-edir.sarc";
        const std::vector<std::string> p_edir{"empty-top/inner"};
        const auto s_edir = remove_from_archive(a2, p_edir, r_edir);
        check(s_edir.has_value(), "remove mg: remove recorded empty dir succeeds");
        if (s_edir) {
            check(s_edir->removed_files == 0 && s_edir->removed_empty_directories == 1 &&
                      s_edir->added_empty_directories == 1 &&
                      s_edir->generations[0].action == RemoveAction::copy &&
                      s_edir->generations[1].action == RemoveAction::copy &&
                      s_edir->generations[2].action == RemoveAction::copy,
                  "remove mg: empty-dir-only removal copies all gens");
        }
        const auto l_edir = list_archive(r_edir);
        check(l_edir.has_value() &&
                  l_edir->empty_directories == std::vector<std::string>{"empty-top"},
              "remove mg: removing empty-top/inner leaves empty-top");
        check(verify_archive(r_edir).has_value(), "remove mg: verify empty-dir-only remove");
    }

    // ---- 3. All files removed leaving D2 empty directory -> valid 0-file gen 0 ------------------
    {
        const auto in = dir / "onlydir-in";
        write_all(in / "keepme" / "sole.txt", text("sole file ", 10));
        const auto arc = dir / "onlydir.sarc";
        const std::string recipe = "solid/zstd-3/g1-r0/frame-16MiB/dedup/x86/store";
        check(pack_tree(in, arc, pack_options(recipe, 1)).has_value(), "remove 0file: pack");
        const auto out = dir / "onlydir-out.sarc";
        const std::vector<std::string> rm_p{"keepme/sole.txt"};
        const auto s = remove_from_archive(arc, rm_p, out);
        check(s.has_value(), "remove 0file: remove succeeds leaving keepme/");
        if (s) {
            check(s->files == 0 && s->empty_directories == 1 && s->frames == 0,
                  "remove 0file: 0 files, 1 empty dir, 0 frames");
        }
        check(verify_archive(out).has_value(), "remove 0file: verify succeeds");
        const auto ext = dir / "onlydir-ext";
        check(extract_archive(out, ext).has_value() && fs::is_directory(ext / "keepme"),
              "remove 0file: extracts keepme/");
        const auto ref = dir / "onlydir-ref.sarc";
        check(pack_tree(ext, ref, pack_options(recipe, 1)).has_value(), "remove 0file: pack ref");
        check(read_all(out) == read_all(ref),
              "remove 0file: matches pack_tree of empty dir byte-for-byte");
    }

    // ---- 3b. Split file (> 16 MiB) primary removed, alias promoted cleanly ----------------------
    {
        const auto in = dir / "split-in";
        std::vector<char> big(17U << 20, 'S');
        for (std::size_t i = 0; i < big.size(); i += 4096) {
            big[i] = static_cast<char>('A' + ((i / 4096) % 26));
        }
        write_all(in / "a-primary.bin", big);
        write_all(in / "b-alias.bin", big);
        write_all(in / "note.txt", text("note ", 20));
        const auto arc = dir / "split.sarc";
        const std::string recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
        check(pack_tree(in, arc, pack_options(recipe, 2)).has_value(), "remove split: pack");
        const auto out = dir / "split-out.sarc";
        const std::vector<std::string> rm_p{"a-primary.bin"};
        RemoveOptions ro;
        ro.jobs = 2;
        const auto s = remove_from_archive(arc, rm_p, out, ro);
        check(s.has_value() && s->removed_files == 1 && s->files == 2,
              "remove split: primary removed and alias promoted");
        check(verify_archive(out).has_value(), "remove split: verify succeeds");
        const auto ext = dir / "split-ext";
        check(extract_archive(out, ext).has_value(), "remove split: extract succeeds");
        check(!fs::exists(ext / "a-primary.bin") && read_all(ext / "b-alias.bin") == big,
              "remove split: promoted alias matches original 17 MiB bytes");
    }

    // ---- 4. Refusals, damage, progress & cancellation -------------------------------------------
    {
        const auto in = dir / "ref-in";
        write_all(in / "a.txt", text("alpha ", 60));
        write_all(in / "b.txt", text("beta ", 60));
        const auto arc = dir / "ref.sarc";
        check(
            pack_tree(in, arc, pack_options("solid/zstd-1/g1-r0/frame-16MiB/dedup", 1)).has_value(),
            "remove ref: pack");
        const auto out = dir / "ref-out.sarc";

        // Output == input -> output_conflict.
        const std::vector<std::string> p_a{"a.txt"};
        check_code(remove_from_archive(arc, p_a, arc), ErrorCode::output_conflict,
                   "remove ref: output == input refused");
        // D4 empty archive -> invalid_argument.
        const std::vector<std::string> p_all{"a.txt", "b.txt"};
        check_code(remove_from_archive(arc, p_all, out), ErrorCode::invalid_argument,
                   "remove ref: D4 empty archive refused");
        check(!fs::exists(out), "remove ref: D4 writes nothing");
        // Invalid jobs / memory_budget_percent.
        RemoveOptions bad_opts;
        bad_opts.jobs = 0;
        check_code(remove_from_archive(arc, p_a, out, bad_opts), ErrorCode::invalid_argument,
                   "remove ref: jobs=0 refused");
        bad_opts.jobs.reset();
        bad_opts.memory_budget_percent = 0;
        check_code(remove_from_archive(arc, p_a, out, bad_opts), ErrorCode::invalid_argument,
                   "remove ref: memory_budget_percent=0 refused");

        // Damaged frame in rebuilt gen -> integrity_error, writes nothing.
        const auto bad_arc = dir / "ref-corrupt.sarc";
        auto bytes = read_all(arc);
        const auto opened = solid::open_archive(arc);
        check(opened.has_value(), "remove ref: open for corruption");
        if (opened && !opened->index.frames.empty()) {
            const auto off = opened->index.frames[0].offset + opened->index.frames[0].stored / 2;
            bytes[static_cast<std::size_t>(off)] ^= 0x55;
            write_all(bad_arc, bytes);
            check_code(remove_from_archive(bad_arc, p_a, out), ErrorCode::integrity_error,
                       "remove ref: corrupt frame in rebuilt gen refused");
            check(!fs::exists(out), "remove ref: corrupt rebuilt frame writes nothing");
        }

        // Damaged frame in copied gen -> integrity_error, writes nothing.
        const auto g1_in = dir / "ref-g1-in";
        write_all(g1_in / "c.txt", text("gamma ", 60));
        write_all(g1_in / "d.txt", text("delta ", 60));
        const auto arc2 = dir / "ref2.sarc";
        check(append_tree(arc, g1_in, arc2, pack_options("solid/zstd-1/g1-r0/frame-16MiB/dedup", 1))
                  .has_value(),
              "remove ref: append for copied-gen corruption");
        const auto opened2 = solid::open_archive(arc2);
        if (opened2 && !opened2->index.frames.empty()) {
            auto b2 = read_all(arc2);
            const auto off0 = opened2->index.frames[0].offset + opened2->index.frames[0].stored / 2;
            b2[static_cast<std::size_t>(off0)] ^= 0x55;
            const auto bad_copy = dir / "ref2-corrupt-copy.sarc";
            write_all(bad_copy, b2);
            const std::vector<std::string> p_c{"c.txt"};
            check_code(remove_from_archive(bad_copy, p_c, out), ErrorCode::integrity_error,
                       "remove ref: corrupt frame in copied gen refused");
            check(!fs::exists(out), "remove ref: corrupt copied frame writes nothing");
        }

        // Cancellation before start and mid-operation via progress callback leave nothing.
        std::stop_source ss;
        ss.request_stop();
        check_code(remove_from_archive(arc, p_a, out, RemoveOptions{}, ss.get_token()),
                   ErrorCode::cancelled, "remove ref: pre-cancelled");
        check(!fs::exists(out), "remove ref: pre-cancelled writes nothing");

        std::stop_source mid_ss;
        RemoveOptions mid_opts;
        mid_opts.on_progress = [&](const Progress &) { mid_ss.request_stop(); };
        check_code(remove_from_archive(arc2, std::vector<std::string>{"c.txt"}, out, mid_opts,
                                       mid_ss.get_token()),
                   ErrorCode::cancelled, "remove ref: mid-operation cancelled");
        check(!fs::exists(out), "remove ref: mid-cancelled writes nothing");

        // Progress monotonic and ends at total.
        bool bad_progress = false;
        std::optional<ProgressPhase> last_phase;
        std::uint64_t last_done = 0;
        bool saw_checking_end = false;
        RemoveOptions prog_opts;
        prog_opts.on_progress = [&](const Progress &pr) {
            if (pr.total > 0 && pr.done > pr.total) {
                bad_progress = true;
            }
            if (last_phase && *last_phase == pr.phase && pr.done < last_done) {
                bad_progress = true;
            }
            if (pr.phase == ProgressPhase::checking && pr.total > 0 && pr.done == pr.total) {
                saw_checking_end = true;
            }
            last_phase = pr.phase;
            last_done = pr.done;
        };
        check(remove_from_archive(arc, p_a, out, prog_opts).has_value(),
              "remove ref: progress run succeeds");
        check(!bad_progress && saw_checking_end,
              "remove ref: progress monotonic & reaches checking");
    }

    check(!leftovers(dir), "remove: no .seedarc-* leftovers");
}
#endif

} // namespace solid_test
