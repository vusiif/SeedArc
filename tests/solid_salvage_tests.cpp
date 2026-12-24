// SPDX-License-Identifier: GPL-3.0-or-later
// salvage_archive (ADR-0030 section 7): whatever is damaged, a file is saved whole and right or
// not at all; records a stored file brings along count only where the archive is damaged there.
#include "codec/sha256.hpp"
#include "codec/solid.hpp"
#include "solid/container_v2.hpp"
#include "solid/salvage.hpp"
#include "solid_test_support.hpp"

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
constexpr const char *recipe = "solid/zstd-3/g1-r0/frame-16MiB";
using Files = std::map<std::string, std::vector<char>>;

PackOptions options_2(bool tables) {
    auto o = pack_options(recipe, 1);
    o.format = 2;
    o.front_tables = tables;
    return o;
}

struct Saved {
    bool ok = false;
    Files files;
    std::set<std::string> directories;
    std::map<std::string, std::string> lost;
    std::uint64_t unexplained = 0;
    [[nodiscard]] bool complete() const { return ok && lost.empty() && unexplained == 0; }
};

// The plan and the bytes it leads to, in memory.
Saved salvage(const std::vector<char> &bytes) {
    Saved out;
    auto a = solid::bytes_without_index(std::as_bytes(std::span{bytes}));
    const auto plan = solid::plan_salvage(a, {});
    if (!plan) {
        return out;
    }
    std::vector<char> frames(a.index.frames.size(), 0);
    for (const auto &e : a.index.entries) {
        std::fill_n(frames.begin() + e.frame, e.frames, char{1});
    }
    const auto visited = solid::visit_files(
        a,
        [&](const solid::Entry &e, std::span<const std::byte> piece,
            const solid::Piece &) -> std::expected<void, seedarc::Error> {
            auto &to = out.files[e.path];
            const auto *p = reinterpret_cast<const char *>(piece.data());
            to.insert(to.end(), p, p + piece.size());
            return {};
        },
        {}, {}, frames);
    check(visited.has_value(),
          "salvage: what is planned can be read" + (visited ? "" : ": " + visited.error().message));
    check(solid::check_paths(a.index).has_value(), "salvage: the planned paths are allowed");
    for (const auto &l : plan->lost) {
        out.lost.emplace(l.path, l.reason);
    }
    out.directories = {a.index.directories.begin(), a.index.directories.end()};
    out.unexplained = plan->unexplained_bytes;
    out.ok = visited.has_value();
    return out;
}

// Whether every saved file is one of `want`, byte for byte.
bool all_right(const Saved &s, const Files &want) {
    return std::ranges::all_of(s.files, [&](const auto &f) {
        const auto it = want.find(f.first);
        return it != want.end() && it->second == f.second;
    });
}

struct Sample {
    std::vector<char> bytes;
    std::vector<Files> added; // per addition
    Files all;
    solid::Index index;
};

// Three additions of one frame each.
Sample make_sample(const fs::path &dir, bool tables) {
    Sample s;
    s.added = {{{"a/one.txt", text("one ", 60)}, {"a/two.bin", noise(700, 3)}, {"empty", {}}},
               {{"a/three.txt", text("three ", 50)}, {"b/four.bin", noise(500, 4)}},
               {{"c/five.txt", text("five ", 70)}}};
    fs::path archive;
    for (std::size_t i = 0; i < s.added.size(); ++i) {
        const auto in = dir / ("in" + std::to_string(i));
        for (const auto &[name, bytes] : s.added[i]) {
            write_all(in / name, bytes);
            s.all[name] = bytes;
        }
        if (i == 0) {
            fs::create_directories(in / "hollow");
        }
        const auto next = dir / (std::to_string(i) + ".sarc");
        const auto ok = i == 0 ? pack_tree(in, next, options_2(tables)).has_value()
                               : append_tree(archive, in, next, options_2(tables)).has_value();
        check(ok, "salvage: sample");
        archive = next;
    }
    s.bytes = read_all(archive);
    if (auto a = solid::open_archive_bytes(std::as_bytes(std::span{s.bytes}))) {
        s.index = std::move(a->index);
    }
    check(s.index.frames.size() == 3, "salvage: one frame per addition");
    return s;
}

std::vector<char> flipped(std::vector<char> bytes, std::uint64_t at) {
    bytes[static_cast<std::size_t>(at)] ^= 0x41;
    return bytes;
}

bool has(const Saved &s, const Files &files) {
    return std::ranges::all_of(files, [&](const auto &f) { return s.files.contains(f.first); });
}

void damage_tests(const fs::path &work) {
    const auto with = make_sample(work / "with", true);
    const auto without = make_sample(work / "without", false);
    for (const auto *s : {&with, &without}) {
        const auto whole = salvage(s->bytes);
        check(whole.complete() && whole.files == s->all && whole.directories.contains("hollow"),
              "salvage: an intact archive comes back whole");
    }
    // One byte wrong, anywhere: with front tables at most one addition's files are missing.
    bool right = true, enough = true, told = true, front = false;
    for (std::size_t at = 0; at < with.bytes.size(); ++at) {
        const auto s = salvage(flipped(with.bytes, at));
        right = right && s.ok && all_right(s, with.all);
        std::size_t g = 0;
        while (g + 1 < with.added.size() && at >= with.index.generations[g + 1].record_offset) {
            ++g;
        }
        const auto &f = with.index.frames[g];
        const bool in_frame = at >= f.offset && at < f.offset + f.stored;
        for (std::size_t i = 0; i < with.added.size(); ++i) {
            enough = enough && (has(s, with.added[i]) || (in_frame && i == g));
        }
        // The files before the damage can be saved (ADR-0031 section 7); every other is named.
        for (const auto &[name, bytes] : with.all) {
            told = told && s.files.contains(name) != s.lost.contains(name);
        }
        front = front || (in_frame && !has(s, with.added[g]) &&
                          s.files.size() > with.all.size() - with.added[g].size());
    }
    check(right, "salvage: one wrong byte: every saved file is right");
    check(enough, "salvage: one wrong byte: only the files of a damaged frame are missing");
    check(told, "salvage: one wrong byte: the missing files are named");
    check(front, "salvage: one wrong byte: files before it in the frame are saved");
    // Cut anywhere: every addition whose frame is there comes back, by its front table.
    right = enough = true;
    for (std::size_t size = 0; size < with.bytes.size(); size += 3) {
        const auto s = salvage({with.bytes.begin(), with.bytes.begin() + std::ptrdiff_t(size)});
        right = right && all_right(s, with.all);
        for (std::size_t i = 0; i < with.added.size(); ++i) {
            const auto &f = with.index.frames[i];
            enough = enough && (size < f.offset + f.stored || has(s, with.added[i]));
        }
    }
    check(right && enough, "salvage: a cut archive gives every whole frame back");
    // Without front tables an addition needs its content index; its additional record it does not.
    for (std::size_t g = 0; g < without.added.size(); ++g) {
        const auto &a = without.index.additions[g];
        const auto no_index = salvage(flipped(without.bytes, a.index_offset + 30));
        check(no_index.ok && !has(no_index, without.added[g]) && all_right(no_index, without.all) &&
                  no_index.files.size() == without.all.size() - without.added[g].size() &&
                  no_index.unexplained != 0,
              "salvage: without a table or index the addition is lost, and it says so");
        const auto no_aux = salvage(flipped(without.bytes, a.aux_offset + 30));
        check(no_aux.files == without.all, "salvage: the additional record is not needed");
    }
    // Index and tables both gone for one addition, a hole over a record boundary.
    auto hole = with.bytes;
    const auto &second = with.index.generations[1];
    std::fill(hole.begin() + std::ptrdiff_t(second.record_offset + 5),
              hole.begin() + std::ptrdiff_t(with.index.additions[1].aux_offset + 40), '\0');
    const auto s = salvage(hole);
    check(has(s, with.added[0]) && has(s, with.added[2]) && !has(s, with.added[1]) &&
              all_right(s, with.all) && s.unexplained != 0,
          "salvage: a hole costs what lay in it");
}

void split_tests_2(const fs::path &work) {
    const auto big = blocks(std::size_t{40} << 20, 5);
    write_all(work / "in" / "big.bin", big);
    write_all(work / "in" / "copy.bin", big);
    write_all(work / "in" / "small.txt", text("small ", 50));
    auto o = options_2(true);
    o.recipe = std::string{recipe} + "/dedup";
    check(pack_tree(work / "in", work / "a.sarc", o).has_value(), "salvage split: packs");
    const auto bytes = read_all(work / "a.sarc");
    const auto a = solid::open_archive_bytes(std::as_bytes(std::span{bytes}));
    if (!a || a->index.frames.size() != 4) {
        check(false, "salvage split: three frames and one");
        return;
    }
    const Files all{{"big.bin", big}, {"copy.bin", big}, {"small.txt", text("small ", 50)}};
    const auto index_at = a->index.additions[0].index_offset + 30;
    check(salvage(flipped(bytes, index_at)).files == all,
          "salvage split: put together from the front tables");
    std::uint32_t first = 0;
    for (const auto &e : a->index.entries) {
        first = e.path == "big.bin" ? e.frame : first;
    }
    const auto &middle = a->index.frames[first + 1];
    for (const bool index_too : {false, true}) {
        auto bad = flipped(bytes, middle.offset + middle.stored / 2);
        if (index_too) {
            bad = flipped(std::move(bad), index_at);
        }
        const auto s = salvage(bad);
        check(s.files.size() == 1 && s.files.contains("small.txt") && s.lost.contains("big.bin") &&
                  s.lost.contains("copy.bin"),
              "salvage split: a file with a damaged piece is lost, not written in part");
    }
    // The table of a middle piece and the index gone.
    const auto table_at = middle.offset - a->index.additions[0].table_bytes[first + 1];
    const auto s = salvage(flipped(flipped(bytes, table_at + 30), index_at));
    check(s.files.size() == 1 && s.lost.contains("big.bin") && s.lost.contains("copy.bin"),
          "salvage split: a missing piece is noticed");
}

// A front table and its frame, true to the archive offset `at`, that give `path` the bytes `data`.
std::vector<char> forged(std::uint64_t at, const std::string &path, const std::vector<char> &data) {
    const auto r = solid::parse_recipe(recipe);
    const auto packed = codec::compress_solid(std::as_bytes(std::span{data}), 3);
    if (!r || !packed) {
        check(false, "salvage: forging");
        return {};
    }
    solid::Entry e;
    e.path = path;
    e.size = data.size();
    e.crc = crc32c(std::as_bytes(std::span{data}));
    solid::Frame f;
    f.raw = data.size();
    f.stored = packed->size();
    auto facts = solid::frame_facts(r->fields, 0, f.raw);
    facts.sha256 = codec::sha256({*packed});
    const solid::Entry *files[] = {&e};
    const auto record = solid::front_table_record(at, 0, *r, 0, 0, f, facts, files, 0);
    if (!record) {
        check(false, "salvage: forging a record");
        return {};
    }
    std::vector<char> out;
    for (const auto *part : {&*record, &*packed}) {
        const auto *p = reinterpret_cast<const char *>(part->data());
        out.insert(out.end(), p, p + part->size());
    }
    return out;
}

void forged_tests(const fs::path &work) {
    const Files plain{{"real.txt", text("real ", 40)}, {"z.txt", text("z ", 40)}};
    const auto host = noise(6000, 11); // stored as it is inside its frame
    const auto lie = text("not real ", 30);
    int n = 0;
    const auto archive = [&](const std::vector<char> &file, bool tables) {
        const auto dir = work / std::to_string(n++);
        write_all(dir / "in" / "host.bin", file);
        check(pack_tree(dir / "in", dir / "0.sarc", options_2(tables)).has_value(), "forged: pack");
        for (const auto &[name, bytes] : plain) {
            write_all(dir / "more" / name, bytes);
        }
        check(append_tree(dir / "0.sarc", dir / "more", dir / "1.sarc", options_2(tables))
                  .has_value(),
              "forged: append");
        return read_all(dir / "1.sarc");
    };
    for (const bool tables : {true, false}) {
        const auto first = archive(host, tables);
        const auto found = std::ranges::search(first, std::span{host}.subspan(1000, 64));
        if (found.empty()) {
            check(false, "forged: the host lies in its frame as it is");
            return;
        }
        const auto at = static_cast<std::uint64_t>(found.begin() - first.begin());
        for (const std::string path : {"fake.txt", "real.txt", "../out.txt", "REAL.TXT/x"}) {
            auto file = host;
            std::ranges::copy(forged(at, path, lie), file.begin() + 1000);
            const auto bytes = archive(file, tables);
            Files all = plain;
            all["host.bin"] = file;
            const auto intact = salvage(bytes);
            check(intact.complete() && intact.files == all,
                  "forged: inside an intact frame it is just a file's bytes");
            // Damage the frame in front of it. With the front table the walk steps over the frame;
            // damage that too, so that the search meets the forgery.
            const auto a = solid::open_archive_bytes(std::as_bytes(std::span{bytes}));
            if (!a) {
                check(false, "forged: opens");
                continue;
            }
            auto bad = flipped(bytes, at - 100);
            bad = flipped(std::move(bad), solid::header_bytes + 30);
            const auto s = salvage(bad);
            check(s.ok && s.lost.contains("host.bin") && s.files.contains("z.txt"),
                  "forged: the host is lost, the others are not");
            if (path == "fake.txt") {
                check(s.files.contains(path) && s.files.at(path) == lie && s.files.size() == 3,
                      "forged: cannot be told from a real record there");
            } else if (path == "real.txt") {
                check(!s.files.contains(path) && s.lost.contains(path) && s.files.size() == 1,
                      "forged: of two versions neither is taken");
            } else if (path == "../out.txt") {
                check(s.lost.contains(path) && s.files.size() == 2, "forged: no way out");
            } else {
                check(s.files.size() == 1 && s.lost.contains(path) && s.lost.contains("real.txt"),
                      "forged: a file is not a directory");
            }
        }
    }
}

void disk_tests(const fs::path &work) {
    const auto s = make_sample(work / "disk", true);
    const auto bad = flipped(s.bytes, s.index.frames[1].offset + 20);
    write_all(work / "bad.sarc", bad);
    const auto out = work / "out";
    check(!extract_archive(work / "bad.sarc", out), "salvage: extract refuses the archive");
    for (const std::size_t jobs : {1, 3}) {
        ExtractOptions o;
        o.decode_jobs = jobs;
        o.write_jobs = jobs;
        o.max_output_bytes = 10;
        check_code(salvage_archive(work / "bad.sarc", out, o), ErrorCode::resource_limit,
                   "salvage: --max-output");
        o.max_output_bytes.reset();
        const auto r = salvage_archive(work / "bad.sarc", out, o);
        // b/four.bin lies before the damage in the frame of the second addition.
        check(r && !r->complete() && r->lost.size() == 1 && r->lost[0].path == "a/three.txt" &&
                  r->extracted.files == s.all.size() - 1,
              "salvage: counts");
        auto want = snapshot(work / "disk" / "in0");
        want.merge(snapshot(work / "disk" / "in1"));
        want.erase("a/three.txt");
        want.merge(snapshot(work / "disk" / "in2"));
        check_same_tree(snapshot(out), want, "salvage: the files on disk");
        check_code(salvage_archive(work / "bad.sarc", out, o), ErrorCode::output_conflict,
                   "salvage: only into a new directory");
        fs::remove_all(out);
    }
    std::stop_source stopped;
    stopped.request_stop();
    check_code(salvage_archive(work / "bad.sarc", out, {}, stopped.get_token()),
               ErrorCode::cancelled, "salvage: cancelled");
    write_all(work / "noise.sarc", noise(3000, 1));
    check(!salvage_archive(work / "noise.sarc", out, {}), "salvage: nothing found");
    write_all(work / "none.sarc", {});
    check(!salvage_archive(work / "none.sarc", out, {}), "salvage: an empty file");
    check(pack_tree(work / "disk" / "in0", work / "v1.sarc", pack_options(recipe, 1)).has_value(),
          "salvage: version 1 sample");
    check_code(salvage_archive(work / "v1.sarc", out, {}), ErrorCode::unsupported_feature,
               "salvage: version 1 is refused");
    check(!fs::exists(out) && !leftovers(work), "salvage: nothing left behind");
}
} // namespace

void salvage_tests(const fs::path &work) {
    damage_tests(work);
    split_tests_2(work / "split");
    forged_tests(work / "forged");
    disk_tests(work);
}
#endif
} // namespace solid_test
