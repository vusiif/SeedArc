// SPDX-License-Identifier: GPL-3.0-or-later
// Something else takes the output's name while it is written: nothing of it is replaced, and the
// finished output gets the next name when there is one (PackOptions::next_name and the like).
#include "seedarc/foreign_archive.hpp"
#include "solid_test_support.hpp"

#include <functional>
#include <stdexcept>

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
// One operation that writes `out` / name; the callbacks go into its options.
struct Kind {
    std::string label;
    bool directory; // extraction: the output is one
    std::function<std::expected<void, seedarc::Error>(const fs::path &, ProgressCallback, NextName)>
        run;
    std::function<bool(const fs::path &)> good; // the output holds what it should
};

template <class T>
std::expected<void, seedarc::Error> done(const std::expected<T, seedarc::Error> &r) {
    return r ? std::expected<void, seedarc::Error>{} : std::unexpected(r.error());
}

void take(const fs::path &path, bool directory) {
    if (directory) {
        fs::create_directory(path);
    } else {
        write_all(path, text("theirs", 1));
    }
}

bool untouched(const fs::path &path, bool directory) {
    return directory ? fs::is_directory(path) && fs::is_empty(path)
                     : read_all(path) == text("theirs", 1);
}

void one_kind(const fs::path &dir, const Kind &kind) {
    fs::create_directories(dir);
    const auto what = [&](const char *text) { return kind.label + ": " + text; };
    // Takes the names once the writing has begun, after the output was found to be free.
    const auto taker = [&](std::vector<fs::path> names) {
        return [&kind, names, taken = false](const Progress &p) mutable {
            if (!taken && p.phase != ProgressPhase::preparing) {
                taken = true;
                for (const auto &name : names) {
                    take(name, kind.directory);
                }
            }
        };
    };
    const auto entries = [&] {
        return std::distance(fs::directory_iterator{dir}, fs::directory_iterator{});
    };

    check_code(kind.run(dir / "a", taker({dir / "a"}), {}), ErrorCode::output_conflict,
               what("taken, no other name"));
    check(untouched(dir / "a", kind.directory) && entries() == 1, what("only theirs is left"));

    // Two more are taken before a free one.
    int asked = 0;
    const NextName next = [&]() -> std::optional<std::string> {
        return "b" + std::to_string(++asked);
    };
    const auto r = kind.run(dir / "b0", taker({dir / "b0", dir / "b1", dir / "b2"}), next);
    check(r.has_value() && asked == 3,
          what("goes on to a free name") + (r ? "" : ": " + r.error().message));
    check(untouched(dir / "b0", kind.directory) && untouched(dir / "b1", kind.directory) &&
              untouched(dir / "b2", kind.directory) && kind.good(dir / "b3") && entries() == 5,
          what("the output under the next name, theirs as they were"));

    // Not asked when the name stays free.
    asked = 0;
    check(kind.run(dir / "c", {}, next).has_value() && asked == 0 && kind.good(dir / "c"),
          what("the name it was given"));

    const auto refused = [&](const char *name, const NextName &bad, ErrorCode code) {
        const auto before = entries();
        check_code(kind.run(dir / name, taker({dir / name}), bad), code, what(name));
        check(untouched(dir / name, kind.directory) && entries() == before + 1,
              what("nothing left"));
    };
    refused(
        "no more names", [] { return std::optional<std::string>{}; }, ErrorCode::output_conflict);
    refused(
        "throws", []() -> std::optional<std::string> { throw std::runtime_error{"no"}; },
        ErrorCode::output_conflict);
    refused(
        "the same again", [] { return std::optional<std::string>{"the same again"}; },
        ErrorCode::output_conflict);
    refused(
        "elsewhere", [] { return std::optional<std::string>{"../out"}; }, ErrorCode::unsafe_path);
    check(!fs::exists(dir.parent_path() / "out"), what("nothing outside the directory"));
}
} // namespace

void name_taken_tests(const fs::path &work) {
    const auto base = work / "name-taken";
    make_tree(base / "tree");
    const auto tree = snapshot(base / "tree");
    const auto pack = pack_options("solid/zstd-3/g1-r0/frame-16MiB", 1u);
    check(pack_tree(base / "tree", base / "in.sarc", pack).has_value(), "name taken: pack");
    ForeignCreateOptions zip;
    check(create_foreign_archive(std::vector{base / "tree"}, base / "in.zip", zip).has_value(),
          "name taken: zip");
    const auto same = [&](const fs::path &p) { return snapshot(p) == tree; };
    const std::vector<Kind> kinds{
        {"pack", false,
         [&](const fs::path &out, ProgressCallback progress, NextName next) {
             auto o = pack;
             o.on_progress = std::move(progress);
             o.next_name = std::move(next);
             return done(pack_tree(base / "tree", out, o));
         },
         [&](const fs::path &p) { return read_all(p) == read_all(base / "in.sarc"); }},
        {"extract", true,
         [&](const fs::path &out, ProgressCallback progress, NextName next) {
             ExtractOptions o;
             o.on_progress = std::move(progress);
             o.next_name = std::move(next);
             return done(extract_archive(base / "in.sarc", out, {}, o));
         },
         same},
        {"zip", false,
         [&](const fs::path &out, ProgressCallback progress, NextName next) {
             auto o = zip;
             o.on_progress = std::move(progress);
             o.next_name = std::move(next);
             return done(create_foreign_archive(std::vector{base / "tree"}, out, o));
         },
         [](const fs::path &p) { return list_foreign_archive(p).has_value(); }},
        {"unzip", true,
         [&](const fs::path &out, ProgressCallback progress, NextName next) {
             ForeignExtractOptions o;
             o.on_progress = std::move(progress);
             o.next_name = std::move(next);
             return done(extract_foreign_archive(base / "in.zip", out, o));
         },
         same},
    };
    for (const auto &kind : kinds) {
        one_kind(base / kind.label, kind);
    }

    auto volumes = pack;
    volumes.format = 2;
    volumes.volume_size = min_volume_bytes;
    volumes.next_name = [] { return std::optional<std::string>{"other.sarc"}; };
    check_code(pack_tree(base / "tree", base / "v.sarc", volumes), ErrorCode::invalid_argument,
               "volumes take no other name");
}
#endif
} // namespace solid_test
