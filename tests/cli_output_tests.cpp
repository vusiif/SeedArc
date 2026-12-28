// SPDX-License-Identifier: GPL-3.0-or-later
// What the CLI makes of text it did not choose (paths, messages): cli/output.cpp.
#include "eggs.hpp"
#include "output.hpp"

#include <iostream>

namespace {
int failures = 0;

void same(const std::string &got, std::string_view want, std::string_view what) {
    if (got != want) {
        ++failures;
        std::cerr << "FAILED: " << what << ": " << got << '\n';
    }
}
} // namespace

int main() {
    using seedarc::cli::json_string;
    using seedarc::cli::terminal_text;
    same(json_string("a\"b\\c\n\x7f"), R"("a\"b\\c\u000a\u007f")", "JSON: quotes and controls");
    same(json_string("\xe7\x85\xa7\xf0\x9f\x98\x80"), "\"\xe7\x85\xa7\xf0\x9f\x98\x80\"",
         "JSON: other text as it is");
    same(json_string("\xc2\x9b\xd8\x9c\xe2\x80\xae\xe2\x81\xa6"), R"("\u009b\u061c\u202e\u2066")",
         "JSON: what a terminal acts on");
    // Linux file names may be any bytes.
    same(json_string("x\xff\xe2\x80nname"), R"("x\ufffd\ufffd\ufffdnname")",
         "JSON: broken UTF-8 replaced, the letter after it kept");
    same(json_string("\xc0\xaf|\xed\xa0\x80|\xf4\x90\x80\x80|\xe7\x85"),
         R"("\ufffd\ufffd|\ufffd\ufffd\ufffd|\ufffd\ufffd\ufffd\ufffd|\ufffd\ufffd")",
         "JSON: overlong, surrogate, too large, cut off");
    same(terminal_text("a\x1b[2J\xe2\x80\xae"), "a<U+001B>[2J<U+202E>", "terminal: controls");
    same(terminal_text("\xe2\x80nname"), "\xe2\x80nname", "terminal: no letter lost");
    // The hint about the egg for photos: from 100 MiB, and from half of the input.
    using seedarc::cli::photo_hint;
    constexpr std::uint64_t mib = std::uint64_t{1} << 20;
    same(photo_hint(82 * 5 * mib, 500 * mib).value_or(""),
         "82% of this input is JPEG; --recipe egg/photos@1 would make the archive about 14% "
         "smaller, but much slower to pack and extract (seedarc egg --list)",
         "photos: the hint");
    same(photo_hint(100 * mib, 200 * mib) ? "yes" : "no", "yes", "photos: just enough");
    same(photo_hint(100 * mib - 1, 100 * mib) ? "yes" : "no", "no", "photos: too few");
    same(photo_hint(100 * mib, 200 * mib + 1) ? "yes" : "no", "no", "photos: less than half");
    return failures == 0 ? 0 : 1;
}
