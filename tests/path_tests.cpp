// SPDX-License-Identifier: GPL-3.0-or-later
#include "expect_error.hpp"
#include "seedarc/archive_path.hpp"

#include <array>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <vector>

using namespace seedarc::experimental;
using seedarc::ErrorCode;
using test_error::failed_with;

int main() {
    int failures = 0;
    const auto check = [&failures](bool condition, const char *description) {
        if (!condition) {
            std::cerr << "FAIL: " << description << '\n';
            ++failures;
        }
    };
    for (const auto name : {"file.txt", ".config", "folder/sub/file"}) {
        check(validate_archive_path(name).has_value(), "valid ASCII relative path");
    }
    // Review 2026-12-14 R30: the canonical order. '/' sorts before every other byte, so a
    // directory's subtree follows it at once ("a/z" before "a.d" and "a-b"), unlike plain byte
    // order; bytes compare unsigned (UTF-8 after ASCII); a strict weak order.
    {
        const std::vector<std::string> sorted{"a",     "a/b", "a/z", "a-b",      "a.d",
                                              "a.d/x", "ab",  "b",   "\xc3\xa9", "\xe4\xb8\xad"};
        for (std::size_t i = 0; i < sorted.size(); ++i) {
            check(!archive_path_less(sorted[i], sorted[i]), "archive_path_less is irreflexive");
            for (std::size_t j = i + 1; j < sorted.size(); ++j) {
                check(archive_path_less(sorted[i], sorted[j]) &&
                          !archive_path_less(sorted[j], sorted[i]),
                      "archive_path_less: component order, '/' first, unsigned bytes");
            }
        }
    }
    // ADR-0005: the same answers on every platform.
    // CJK, NFC e-acute, the Hangul syllable GA, an emoji directory with an Arabic name.
    for (const auto name : {"\xe4\xb8\xad\xe6\x96\x87.txt", "caf\xc3\xa9", "\xea\xb0\x80",
                            "\xf0\x9f\x98\x80/\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a"}) {
        check(validate_archive_path(name).has_value(), "valid NFC relative path");
    }
    const auto unsafe = [&](const char *name, const char *description) {
        const auto result = validate_archive_path(name);
        check(!result && result.error().code == seedarc::ErrorCode::unsafe_path, description);
    };
    unsafe("cafe\xcc\x81", "NFD (e + U+0301) is not NFC");
    unsafe("\xe1\x84\x80\xe1\x85\xa1", "conjoining jamo L+V compose to a syllable: not NFC");
    unsafe("\xe2\x84\xab", "U+212B ANGSTROM SIGN is a singleton: not NFC");
    unsafe("a\xcc\xa3\xcc\x82", "a + U+0323 + U+0302 composes to U+1EAD: not NFC");
    unsafe("x\xcd\xb8", "U+0378 is unassigned");
    unsafe("\xef\xb7\x90", "U+FDD0 is a noncharacter");
    unsafe("\xef\xa4\x80", "U+F900 CJK compatibility ideograph is a singleton: not NFC");
    check(validate_archive_path("\xf3\xb0\x80\x80x").has_value(), "plane 15 private use accepted");
    {
        std::string longest;
        for (int i = 0; i < 85; ++i) {
            longest += "\xe4\xb8\xad";
        }
        check(validate_archive_path(longest).has_value(), "255 UTF-8 bytes per component");
        const auto result = validate_archive_path(longest + "a");
        check(!result && result.error().code == seedarc::ErrorCode::resource_limit,
              "256 UTF-8 bytes per component is the limit");
    }
    // The manifest's ASCII fast path must give the same answer as the general path, error code
    // and message included, so its checks stay in step with components_of.
    {
        std::string long_part(255, 'a'), too_long_part(256, 'a'), deep;
        for (int i = 0; i < 64; ++i) {
            deep += (i == 0 ? "" : "/") + std::string{"d"};
        }
        const std::string too_deep = deep + "/d", too_long(4097, 'a');
        const std::array<std::string, 40> cases{"a",
                                                "A/B/c.txt",
                                                "dir/file",
                                                ".config",
                                                "x.y.z",
                                                "a b",
                                                " lead",
                                                "",
                                                "/abs",
                                                "trail/",
                                                "a//b",
                                                ".",
                                                "..",
                                                "a/./b",
                                                "a/../b",
                                                "end.",
                                                "end ",
                                                "a\\b",
                                                "c:x",
                                                "a<b",
                                                "a>b",
                                                "a\"b",
                                                "a|b",
                                                "a?b",
                                                "a*b",
                                                "a~b",
                                                std::string{"ctl\x01"},
                                                std::string{"del\x7f"},
                                                "CON",
                                                "con.txt",
                                                "Com1.tar.gz",
                                                "lpt9",
                                                "COM0",
                                                "nul  .x",
                                                "CLOCK$",
                                                "conout$/x",
                                                long_part,
                                                too_long_part,
                                                too_deep,
                                                too_long};
        for (const auto &name : cases) {
            const auto single = validate_archive_path(name);
            const std::array<PathEntry, 1> one{{{name, false}}};
            const auto manifest = validate_manifest_paths(one);
            const bool same = single.has_value() == manifest.has_value() &&
                              (single || (single.error().code == manifest.error().code &&
                                          single.error().message == manifest.error().message));
            check(same, ("ASCII fast path agrees with components_of: " + name).c_str());
        }
        check(validate_manifest_paths(std::array<PathEntry, 1>{{{deep, false}}}).has_value(),
              "64 components accepted");
        const std::array<PathEntry, 2> kelvin{{{"K", false}, {"\xe2\x84\xaa", false}}};
        check(failed_with(validate_manifest_paths(kelvin), ErrorCode::unsafe_path),
              "ASCII K collides with U+212A KELVIN SIGN");
        const std::array<PathEntry, 2> mixed{{{"Dir/x", false}, {"dir", false}}};
        check(failed_with(validate_manifest_paths(mixed), ErrorCode::unsafe_path),
              "ASCII case-folded file used as an ancestor");
    }
    {
        const std::array<PathEntry, 2> umlaut{{{"\xc3\x84", false}, {"\xc3\xa4", false}}};
        check(failed_with(validate_manifest_paths(umlaut), ErrorCode::unsafe_path),
              "U+00C4 / U+00E4 collide");
        const std::array<PathEntry, 2> sigma{{{"\xcf\x83", false}, {"\xcf\x82", false}}};
        check(failed_with(validate_manifest_paths(sigma), ErrorCode::unsafe_path),
              "sigma / final sigma collide");
        const std::array<PathEntry, 2> deseret{
            {{"\xf0\x90\x90\x80", false}, {"\xf0\x90\x90\xa8", false}}};
        check(failed_with(validate_manifest_paths(deseret), ErrorCode::unsafe_path),
              "supplementary U+10400 / U+10428 collide");
        const std::array<PathEntry, 2> sharp{{{"\xc3\x9f", false}, {"ss", false}}};
        check(validate_manifest_paths(sharp).has_value(),
              "simple folding keeps sharp s and ss apart");
        const std::array<PathEntry, 2> ancestor{{{"\xc3\x84/x", false}, {"\xc3\xa4", false}}};
        check(failed_with(validate_manifest_paths(ancestor), ErrorCode::unsafe_path),
              "case-folded file used as an ancestor");
    }
    for (const auto name : {"",
                            ".",
                            "..",
                            "a/../b",
                            "a/./b",
                            "/root",
                            "a/",
                            "a//b",
                            "C:/file",
                            "C:file",
                            "\\\\server\\share",
                            "\\\\?\\C:\\file",
                            "a\\b",
                            "a:stream",
                            "NUL.txt",
                            "con",
                            "AUX",
                            "COM1.bin",
                            "LPT9",
                            "COM\xc2\xb9",
                            "CONIN$",
                            "CONOUT$",
                            "a.",
                            "a ",
                            "bad?",
                            "a~1",
                            "\xc0\xaf",
                            "\xed\xa0\x80",
                            "\xf4\x90\x80\x80",
                            "cafe\xcc\x81"}) {
        check(failed_with(validate_archive_path(name), ErrorCode::unsafe_path),
              "reject malicious, malformed or ambiguous path");
    }
    // Malformed UTF-8 is an unsafe path on every platform (overlong, surrogate, > U+10FFFF,
    // truncated, stray continuation, invalid lead bytes).
    for (const auto name :
         {"\xc0\xaf", "\xc1\xbf", "\xe0\x80\xaf", "\xed\xa0\x80", "\xf0\x80\x80\xaf",
          "\xf4\x90\x80\x80", "\xf5\x80\x80\x80", "\xe4\xb8", "a\x80", "\xff", "ok/\xc3"}) {
        const auto result = validate_archive_path(name);
        check(!result && result.error().code == seedarc::ErrorCode::unsafe_path,
              "malformed UTF-8 rejected as unsafe path");
    }
    check(failed_with(validate_archive_path(std::string_view{"a\0b", 3}), ErrorCode::unsafe_path),
          "reject embedded NUL");
    check(failed_with(validate_archive_path(std::string(256, 'x')), ErrorCode::resource_limit),
          "component size limit");
    check(failed_with(validate_archive_path(std::string(4097, 'x')), ErrorCode::resource_limit),
          "path byte limit");
    std::string deep = "a";
    for (int i = 0; i < 64; ++i) {
        deep += "/a";
    }
    check(failed_with(validate_archive_path(deep), ErrorCode::resource_limit),
          "component count limit");
    const std::array<PathEntry, 3> valid{{{"a", true}, {"a/b", false}, {"empty", true}}};
    check(validate_manifest_paths(valid).has_value(), "directory and child accepted");
    const std::array<PathEntry, 2> repeated{{{"A.txt", false}, {"a.txt", false}}};
    check(failed_with(validate_manifest_paths(repeated), ErrorCode::unsafe_path), "case collision");
    const std::array<PathEntry, 2> duplicate{{{"a", true}, {"a", false}}};
    check(failed_with(validate_manifest_paths(duplicate), ErrorCode::unsafe_path),
          "duplicate type conflict");
    const std::array<PathEntry, 2> prefix{{{"a/b/c", false}, {"A", false}}};
    check(failed_with(validate_manifest_paths(prefix), ErrorCode::unsafe_path),
          "file used as ancestor, independent of order");
    // The directories the paths imply take part too (the reader used to materialise them; now
    // validate_manifest_paths compares neighbours in archive order instead).
    {
        const std::array<PathEntry, 2> implied{{{"Dir/a", false}, {"dir/b", false}}};
        check(failed_with(validate_manifest_paths(implied), ErrorCode::unsafe_path),
              "implied ancestors spelled two ways collide");
        const std::array<PathEntry, 2> listed{{{"Dir", true}, {"dir/x", false}}};
        check(failed_with(validate_manifest_paths(listed), ErrorCode::unsafe_path),
              "a listed directory and an implied one collide");
        const std::array<PathEntry, 3> between{
            {{"top/Mid/a", false}, {"top/mid-z", false}, {"top/mid/b", false}}};
        check(failed_with(validate_manifest_paths(between), ErrorCode::unsafe_path),
              "implied ancestor collision across a neighbour");
        const std::array<PathEntry, 2> deep_case{{{"a/b/c/D/e", false}, {"a/b/c/d/f", false}}};
        check(failed_with(validate_manifest_paths(deep_case), ErrorCode::unsafe_path),
              "deep implied ancestors collide");
        const std::array<PathEntry, 2> umlaut_dir{{{"\xc3\x84/x", false}, {"\xc3\xa4/y", false}}};
        check(failed_with(validate_manifest_paths(umlaut_dir), ErrorCode::unsafe_path),
              "non-ASCII implied ancestors collide");
        const std::array<PathEntry, 5> same{{{"a/b/c", false},
                                             {"a/b/d", false},
                                             {"a/b-x", false},
                                             {"a/b", true},
                                             {"a/bz/q", false}}};
        check(validate_manifest_paths(same).has_value(), "one spelling of each ancestor accepted");
        // The message names the two spellings that clash, in archive order whatever the input
        // order: the paths themselves, or the shared directory spelled two ways.
        const auto message = [](std::span<const PathEntry> entries) {
            const auto r = validate_manifest_paths(entries);
            return r ? std::string{} : r.error().message;
        };
        const std::array<PathEntry, 2> reversed{{{"a.txt", false}, {"A.txt", false}}};
        check(message(repeated) ==
                      "duplicate or case-colliding archive path: \"A.txt\" and \"a.txt\"" &&
                  message(reversed) == message(repeated),
              "case collision names both paths, in a fixed order");
        check(message(implied) == "duplicate or case-colliding archive path: \"Dir\" and \"dir\"",
              "implied ancestor collision names the two directory spellings");
        check(message(prefix) == "file is also used as an archive directory: \"A\" and \"a/b/c\"",
              "file used as a directory names the file and the path below it");
        const std::array<PathEntry, 3> file_dir{
            {{"x/f", false}, {"x/f-1", false}, {"X/F/g", false}}};
        check(failed_with(validate_manifest_paths(file_dir), ErrorCode::unsafe_path),
              "file used as an implied ancestor in another case");
        // Depth and length come first: 2 000 paths of 2 048 components each are refused at the
        // first one (the old reader built every ancestor of every path before that check).
        std::vector<PathEntry> deep_paths;
        for (int i = 0; i < 2000; ++i) {
            std::string p = "d" + std::to_string(10000 + i);
            while (p.size() + 2 <= 4095) {
                p += "/a";
            }
            deep_paths.push_back({p, true});
        }
        PathLimits wide;
        wide.max_entries = deep_paths.size();
        wide.max_metadata_bytes = std::numeric_limits<std::size_t>::max();
        const auto r = validate_manifest_paths(deep_paths, wide);
        check(!r && r.error().code == seedarc::ErrorCode::resource_limit,
              "over-deep paths refused first");
    }
    auto limits = PathLimits{};
    limits.max_entries = 1;
    check(failed_with(validate_manifest_paths(valid, limits), ErrorCode::resource_limit),
          "manifest count limit");
    limits = {};
    limits.max_metadata_bytes = 33;
    check(failed_with(validate_manifest_paths(valid, limits), ErrorCode::resource_limit),
          "aggregate metadata limit");
    // The caller's limits are the only ones: no fixed 100 000-entry or 16 MiB ceiling inside
    // (v1 readers accept 4 000 000 files and as many empty directories, ADR-0017 item 4).
    std::vector<PathEntry> many;
    many.reserve(150'001);
    many.push_back({"d", true});
    for (int i = 0; i < 150'000; ++i) {
        auto name = std::to_string(1'000'000 + i);
        many.push_back({"d/" + name + std::string(100, 'x'), false}); // 141 B each, ~20 MiB
    }
    limits = {};
    limits.max_entries = many.size();
    limits.max_metadata_bytes = std::size_t{64} << 20;
    check(validate_manifest_paths(many, limits).has_value(),
          "150 001 entries and 20 MiB of paths within the caller's limits");
    limits.max_entries = many.size() - 1;
    check(failed_with(validate_manifest_paths(many, limits), ErrorCode::resource_limit),
          "one entry above the caller's entry limit");
    limits.max_entries = many.size();
    limits.max_metadata_bytes = std::size_t{16} << 20;
    check(failed_with(validate_manifest_paths(many, limits), ErrorCode::resource_limit),
          "above the caller's metadata limit");
    return failures == 0 ? 0 : 1;
}
