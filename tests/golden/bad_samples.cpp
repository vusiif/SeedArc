// SPDX-License-Identifier: GPL-3.0-or-later
// Bad-archive samples of the frozen format version 1 (ADR-0017 item 6): fixed files that every
// reader must refuse, made from one small valid archive (base.sarc) by the damage cases of
// solid.archive (header, frame and trailer bytes) and solid_format_tests.cpp (index changes past
// the trailer checksum, with the trailer written again). They also seed the solid fuzz target.
//
//   bad_samples write     <out-dir> <work-dir>   make base.sarc, the bad files and cases.tsv
//   bad_samples check     <dir> <work-dir>       every committed bad file is refused as cases.tsv
//                                                says, by describe, verify and extract alike,
//                                                and extract leaves nothing; base.sarc is accepted
//   bad_samples reproduce <dir> <work-dir>       writing again gives the same bytes (builds with
//                                                the library versions of mapping revisions 4 and
//                                                5, which are the same)
//
// `check` is the permanent promise; `reproduce` follows the writer like golden.v1.reproduce.
#include "../solid_test_support.hpp"

#include <array>
#include <sstream>
#include <stdexcept>

#if defined(_WIN32) || defined(__linux__)
namespace {
using namespace solid_test;

constexpr std::size_t frame_limit = 16u << 20;
constexpr std::string_view recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
// 2020-01-02 03:04:05 UTC, a multiple of 100 ns (NTFS keeps 100 ns, Linux 1 ns).
constexpr std::int64_t base_time_ns = 1577934245000000000;

// A 1 KiB noise block repeated without stamps: 16 MiB of it compresses to a few KiB, so every
// sample stays under the fuzzers' 16 KiB input limit.
std::vector<char> repeated(std::size_t size, std::uint64_t seed) {
    const auto unit = noise(1024, seed);
    std::vector<char> out(size);
    for (std::size_t at = 0; at < size; ++at) {
        out[at] = unit[at % unit.size()];
    }
    return out;
}

// Sets the time from nanoseconds since 1970 (UTC, no leap seconds) by each library's own epoch:
// MSVC counts 100 ns ticks from 1601, libstdc++ has file_clock::from_sys.
void set_time(const fs::path &path, std::int64_t ns) {
#if defined(_WIN32)
    constexpr std::int64_t ticks_1601_to_1970 = 116444736000000000;
    const fs::file_time_type t{fs::file_time_type::duration{ns / 100 + ticks_1601_to_1970}};
#else
    const std::chrono::sys_time<std::chrono::nanoseconds> sys{std::chrono::nanoseconds{ns}};
    const auto t = std::chrono::time_point_cast<fs::file_time_type::duration>(
        std::chrono::file_clock::from_sys(sys));
#endif
    fs::last_write_time(path, t);
}

// a.txt | big: 2 frames | big-copy: alias of big | z.txt; empty directories e1 and e2/sub.
// Frames: 0 a.txt, 1-2 big, 3 z.txt.
std::vector<char> base_archive(const fs::path &work) {
    const auto tree = work / "tree";
    fs::remove_all(tree);
    const auto big = repeated(frame_limit + 777, 31);
    write_all(tree / "a.txt", text("before ", 40));
    write_all(tree / "big", big);
    write_all(tree / "big-copy", big);
    write_all(tree / "z.txt", text("after ", 40));
    fs::create_directories(tree / "e1");
    fs::create_directories(tree / "e2" / "sub");
    std::int64_t step = 0;
    for (const auto *name : {"a.txt", "big", "big-copy", "z.txt"}) {
        set_time(tree / name, base_time_ns + 100 * step++);
    }
    const auto out = work / "base.sarc";
    fs::remove(out);
    const auto packed = pack_tree(tree, out, pack_options(std::string{recipe}, 1u));
    check(packed && packed->files == 4 && packed->frames == 4 && packed->split_files == 2 &&
              packed->empty_directories == 2,
          "base archive: 4 files, 4 frames, a split file and its alias, 2 empty directories");
    if (!packed) { // every sample is made from it
        throw std::runtime_error("cannot make the base archive: " + packed.error().message);
    }
    return read_all(out);
}

std::vector<std::byte> as_bytes(const std::vector<char> &v) {
    const auto *p = reinterpret_cast<const std::byte *>(v.data());
    return {p, p + v.size()};
}

std::vector<char> as_chars(const std::vector<std::byte> &v) {
    const auto *p = reinterpret_cast<const char *>(v.data());
    return {p, p + v.size()};
}

// The archive with its index changed by `change` and the trailer written again (frames kept).
std::vector<char> rewritten(const std::vector<char> &archive,
                            const std::function<void(solid::Index &)> &change) {
    const auto image = as_bytes(archive);
    auto opened = solid::open_archive_bytes(image);
    if (!opened) {
        return {};
    }
    auto index = opened->index;
    change(index);
    const auto tail = solid::tail(index);
    if (!tail) {
        return {};
    }
    std::vector<std::byte> out(image.begin(),
                               image.begin() + static_cast<std::ptrdiff_t>(index.trailer_offset));
    out.insert(out.end(), tail->begin(), tail->end());
    return as_chars(out);
}

// The archive with its GEN body changed by `change` in both copies, every checksum right. The
// body: offset 8, index 4, first file 4, revision 2 (at 16), length 2, Seed 4 (at 20), ...
std::vector<char> gen_changed(const std::vector<char> &archive,
                              const std::function<bool(std::vector<std::byte> &)> &change) {
    const auto image = as_bytes(archive);
    const auto opened = solid::open_archive_bytes(image);
    if (!opened || opened->index.generations.size() != 1) {
        return {};
    }
    auto index = opened->index;
    auto &body = index.generations[0].body;
    if (body.size() < 24 || !change(body)) {
        return {};
    }
    const auto record = solid::gen_record(body);
    const auto tail = solid::tail(index);
    if (!tail) {
        return {};
    }
    std::vector<std::byte> out(image.begin(),
                               image.begin() + static_cast<std::ptrdiff_t>(index.trailer_offset));
    std::ranges::copy(record, out.begin() + static_cast<std::ptrdiff_t>(solid::header_bytes));
    out.insert(out.end(), tail->begin(), tail->end());
    return as_chars(out);
}

struct Case {
    std::string name;
    // "open": describe, verify and extract all fail with `code`. "data": the index is fine
    // (describe succeeds); verify and extract fail with `code`.
    std::string stage;
    ErrorCode code;
    std::string what;
    std::vector<char> bytes;
};

constexpr std::array<std::pair<ErrorCode, std::string_view>, 5> code_names{{
    {ErrorCode::malformed_archive, "malformed_archive"},
    {ErrorCode::unsupported_feature, "unsupported_feature"},
    {ErrorCode::integrity_error, "integrity_error"},
    {ErrorCode::resource_limit, "resource_limit"},
    {ErrorCode::unsafe_path, "unsafe_path"},
}};

std::string_view name_of(ErrorCode code) {
    for (const auto &[c, n] : code_names) {
        if (c == code) {
            return n;
        }
    }
    return "other";
}

std::vector<Case> make_cases(const std::vector<char> &base) {
    std::vector<Case> cases;
    const auto entry = [](solid::Index &m, std::string_view path) -> solid::Entry & {
        return *std::ranges::find(m.entries, path, &solid::Entry::path);
    };
    const auto index_case = [&](std::string name, std::string what,
                                const std::function<void(solid::Index &)> &change,
                                ErrorCode code = ErrorCode::malformed_archive) {
        cases.push_back({std::move(name), "open", code, std::move(what), rewritten(base, change)});
    };
    const auto byte_case = [&](std::string name, std::string stage, ErrorCode code,
                               std::string what,
                               const std::function<void(std::vector<char> &)> &change) {
        auto b = base;
        change(b);
        cases.push_back({std::move(name), std::move(stage), code, std::move(what), std::move(b)});
    };

    // Header, frame and trailer bytes (solid.archive).
    byte_case("header-magic", "open", ErrorCode::malformed_archive, "the first magic byte changed",
              [](auto &b) { b[0] = 'X'; });
    byte_case("header-version-2", "open", ErrorCode::unsupported_feature, "format version 2",
              [](auto &b) { b[8] = 2; });
    byte_case("header-flag-experimental", "open", ErrorCode::unsupported_feature,
              "flag 1: an experimental archive from before the freeze", [](auto &b) { b[12] = 1; });
    byte_case("header-flag-unknown", "open", ErrorCode::unsupported_feature, "unknown flag 2",
              [](auto &b) { b[12] = 2; });
    byte_case("header-trailer-level", "open", ErrorCode::malformed_archive,
              "trailer level changed, so the header no longer matches its checksum in the trailer",
              [](auto &b) { b[16] = 3; });
    byte_case("frame-byte", "data", ErrorCode::integrity_error,
              "a byte inside the first frame flipped; the index is still fine", [](auto &b) {
                  // The first frame starts right after the GEN record: header 32 | tag 8 |
                  // length 4.
                  std::uint32_t body = 0;
                  for (int i = 0; i < 4; ++i) {
                      body |= std::uint32_t{static_cast<unsigned char>(b[40 + i])} << (8 * i);
                  }
                  b[32 + 16 + body + 4] ^= 0x40;
              });
    byte_case("trailer-byte", "open", ErrorCode::integrity_error, "a trailer byte flipped",
              [](auto &b) { b[b.size() - 30] ^= 1; });
    byte_case("truncated", "open", ErrorCode::malformed_archive, "the last byte cut off",
              [](auto &b) { b.pop_back(); });

    // Index changes past the trailer checksum (solid_format_tests.cpp).
    index_case("split-frames-too-many", "a split file claims one frame too many",
               [&](auto &m) { ++entry(m, "big").frames; });
    index_case("split-frames-too-few", "a split file claims one frame too few",
               [&](auto &m) { --entry(m, "big").frames; });
    index_case("split-alias-frame-count", "the alias of a split file claims another frame count",
               [&](auto &m) { entry(m, "big-copy").frames = 3; });
    index_case("split-alias-offset", "the alias of a split file starts at an offset",
               [&](auto &m) { entry(m, "big-copy").frame_offset = 1; });
    index_case("split-first-frame", "a split file starts at the wrong frame",
               [&](auto &m) { ++entry(m, "big").frame; });
    index_case("small-two-frames", "a small file claims two frames",
               [&](auto &m) { entry(m, "z.txt").frames = 2; });
    index_case("frame-count-zero", "a file of zero frames",
               [&](auto &m) { entry(m, "a.txt").frames = 0; });
    index_case("split-piece-size", "a piece of a split file one byte short",
               [](auto &m) { m.frames[1].raw -= 1; });
    index_case("split-piece-group", "a piece of a split file in a group the recipe does not have",
               [](auto &m) { m.frames[2].group = 1; });
    index_case("dir-above-file", "a listed empty directory with a file below it",
               [&](auto &m) { entry(m, "z.txt").path = "e1/z.txt"; });
    index_case("dir-above-dir", "a listed empty directory with a directory below it",
               [](auto &m) { m.directories = {"e1", "e2", "e2/sub"}; });
    index_case("dirs-out-of-order", "directories out of order",
               [](auto &m) { m.directories = {"e2/sub", "e1"}; });
    index_case("dir-repeated", "a directory listed twice",
               [](auto &m) { m.directories = {"e1", "e1"}; });
    index_case(
        "dir-named-like-file", "a directory with the name of a file",
        [](auto &m) { m.directories = {"a.txt", "e1"}; }, ErrorCode::unsafe_path);
    index_case(
        "dir-bad-path", "a directory path that leaves the output",
        [](auto &m) { m.directories = {"../e1"}; }, ErrorCode::unsafe_path);
    const auto seed_of = [](const std::vector<std::byte> &b) {
        std::uint32_t v = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            v |= std::to_integer<std::uint32_t>(b[20 + i]) << (8 * i);
        }
        return v;
    };
    const auto set_seed = [](std::vector<std::byte> &b, std::uint32_t v) {
        for (std::size_t i = 0; i < 4; ++i) {
            b[20 + i] = static_cast<std::byte>((v >> (8 * i)) & 0xff);
        }
    };
    // Base is a revision 4 record. Seed + 74 472 (the revision 4 count) is, under revision 5, the
    // same recipe with the x86 filter, which a revision 4 record cannot hold (ADR-0015 decision 8,
    // ADR-0019); the sample's bytes predate revision 5 and stay as they are.
    cases.push_back({"seed-non-canonical", "open", ErrorCode::malformed_archive,
                     "the recipe under a non-canonical Seed, every checksum right",
                     gen_changed(base, [&](auto &b) {
                         set_seed(b, seed_of(b) + solid::recipe_count_r4);
                         return true;
                     })});
    cases.push_back({"split-crc", "data", ErrorCode::integrity_error,
                     "a split file and its alias with the wrong CRC32C (checked at the last piece)",
                     rewritten(base, [&](solid::Index &m) {
                         entry(m, "big").crc ^= 1;
                         entry(m, "big-copy").crc ^= 1;
                     })});
    // Added with seed mapping revision 5 (ADR-0019).
    cases.push_back({"revision-5-unfiltered", "open", ErrorCode::malformed_archive,
                     "a revision 5 record holding a recipe without the x86 filter",
                     gen_changed(base, [](auto &b) {
                         b[16] = std::byte{5};
                         return true;
                     })});
    cases.push_back({"revision-3", "open", ErrorCode::unsupported_feature,
                     "seed mapping revision 3 (dropped with ADR-0015)",
                     gen_changed(base, [](auto &b) {
                         b[16] = std::byte{3};
                         return true;
                     })});
    cases.push_back({"revision-5-past-count", "open", ErrorCode::malformed_archive,
                     "a revision 5 record holding a Seed past the revision 5 recipe count",
                     gen_changed(base, [&](auto &b) {
                         b[16] = std::byte{5};
                         set_seed(b, seed_of(b) + solid::recipe_count_r5);
                         return true;
                     })});
    // Added with seed mapping revision 6 (ADR-0022; revision-6 moved to revision-7).
    cases.push_back({"revision-7", "open", ErrorCode::unsupported_feature,
                     "seed mapping revision 7, which this reader does not know",
                     gen_changed(base, [](auto &b) {
                         b[16] = std::byte{7};
                         return true;
                     })});
    cases.push_back({"revision-6-unstore", "open", ErrorCode::malformed_archive,
                     "a revision 6 record holding a recipe without store routing",
                     gen_changed(base, [](auto &b) {
                         b[16] = std::byte{6};
                         return true;
                     })});
    cases.push_back({"revision-6-past-count", "open", ErrorCode::malformed_archive,
                     "a revision 6 record holding a Seed past the revision 6 recipe count",
                     gen_changed(base, [&](auto &b) {
                         b[16] = std::byte{6};
                         set_seed(b, seed_of(b) + solid::recipe_count);
                         return true;
                     })});
    index_case("rev4-store-group", "a revision 4 frame claiming store_group 0xff", [](auto &m) {
        m.frames[0].group = solid::store_group;
        m.frames[0].stored = m.frames[0].raw;
    });
    for (const auto &c : cases) {
        check(!c.bytes.empty() && c.bytes != base, "case built: " + c.name);
    }
    return cases;
}

std::string tsv(const std::vector<Case> &cases) {
    std::ostringstream out;
    out << "# file\tstage\terror\twhat\n";
    for (const auto &c : cases) {
        out << c.name << ".sarc\t" << c.stage << '\t' << name_of(c.code) << '\t' << c.what << '\n';
    }
    return out.str();
}

std::vector<char> chars(const std::string &s) { return {s.begin(), s.end()}; }

void write_mode(const fs::path &dir, const fs::path &work) {
    const auto base = base_archive(work);
    const auto cases = make_cases(base);
    if (failures != 0) {
        return;
    }
    fs::create_directories(dir);
    write_all(dir / "base.sarc", base);
    for (const auto &c : cases) {
        write_all(dir / (c.name + ".sarc"), c.bytes);
    }
    write_all(dir / "cases.tsv", chars(tsv(cases)));
    std::cout << cases.size() << " bad samples and base.sarc (" << base.size() << " B) written\n";
}

void reproduce_mode(const fs::path &dir, const fs::path &work) {
    const auto base = base_archive(work);
    const auto cases = make_cases(base);
    check(read_all(dir / "base.sarc") == base, "base.sarc reproduced");
    for (const auto &c : cases) {
        check(read_all(dir / (c.name + ".sarc")) == c.bytes, "reproduced: " + c.name);
    }
    check(read_all(dir / "cases.tsv") == chars(tsv(cases)), "cases.tsv reproduced");
    std::cout << cases.size() << " bad samples reproduced\n";
}

std::optional<ErrorCode> code_named(std::string_view name) {
    for (const auto &[c, n] : code_names) {
        if (n == name) {
            return c;
        }
    }
    return std::nullopt;
}

void check_mode(const fs::path &dir, const fs::path &work) {
    check(describe_archive(dir / "base.sarc").has_value() &&
              verify_archive(dir / "base.sarc").has_value(),
          "base.sarc is accepted");
    const auto listing = read_all(dir / "cases.tsv");
    std::istringstream lines{std::string{listing.data(), listing.size()}};
    std::set<std::string> listed;
    std::string line;
    while (std::getline(lines, line)) {
        if (line.empty() || line.starts_with('#')) {
            continue;
        }
        std::vector<std::string> f;
        std::istringstream cells{line};
        for (std::string cell; std::getline(cells, cell, '\t');) {
            f.push_back(cell);
        }
        const auto code = f.size() == 4 ? code_named(f[2]) : std::nullopt;
        if (!code || (f[1] != "open" && f[1] != "data")) {
            check(false, "cases.tsv line: " + line);
            continue;
        }
        listed.insert(f[0]);
        const auto file = dir / f[0];
        const auto what = f[0] + " (" + f[3] + ")";
        if (f[1] == "open") {
            check_code(describe_archive(file), *code, "describe refuses " + what);
        } else {
            check(describe_archive(file).has_value(), "describe reads the index of " + what);
        }
        check_code(verify_archive(file), *code, "verify refuses " + what);
        const auto out = work / "out";
        fs::remove_all(out);
        check_code(extract_archive(file, out), *code, "extract refuses " + what);
        check(!fs::exists(out) && !leftovers(work), "extract leaves nothing for " + what);
    }
    std::size_t files = 0;
    for (const auto &e : fs::directory_iterator(dir)) {
        const auto name = e.path().filename().string();
        if (name.ends_with(".sarc") && name != "base.sarc") {
            ++files;
            check(listed.contains(name), "listed in cases.tsv: " + name);
        }
    }
    check(files == listed.size() && files > 0, "every bad sample is listed once");
    std::cout << listed.size() << " bad samples refused\n";
}
} // namespace

int main(int argc, char *argv[]) {
    if (argc != 4) {
        std::cerr << "usage: bad_samples write|check|reproduce <dir> <work-dir>\n";
        return 2;
    }
    const std::string_view mode{argv[1]};
    const fs::path dir{argv[2]};
    const fs::path work{argv[3]};
    try {
        fs::remove_all(work);
        fs::create_directories(work);
        if (mode == "write") {
            write_mode(dir, work);
        } else if (mode == "check") {
            check_mode(dir, work);
        } else if (mode == "reproduce") {
            reproduce_mode(dir, work);
        } else {
            std::cerr << "unknown mode\n";
            return 2;
        }
        fs::remove_all(work);
    } catch (const std::exception &e) {
        std::cerr << "FAIL: exception: " << e.what() << '\n';
        return 1;
    }
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
#else
#include <iostream>
int main() {
    std::cerr << "bad_samples needs the Windows or Linux file system backend\n";
    return 1;
}
#endif
