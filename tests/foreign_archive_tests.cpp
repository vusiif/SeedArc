// SPDX-License-Identifier: GPL-3.0-or-later
// Foreign archives (ADR-0023, FMT-001): the fixtures of tests/foreign (make_fixtures.py and
// README.md there) listed and extracted, every refusal checked for its error code and for leaving
// nothing behind.
#include "expect_error.hpp"
#include "seedarc/foreign_archive.hpp"
#include "test_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace seedarc::experimental;
using seedarc::ErrorCode;
using test_error::failed_with;
using test_error::failed_with_any;

namespace {
int failures = 0;
void check(bool condition, const std::string &description) {
    if (!condition) {
        std::cerr << "FAIL: " << description << '\n';
        ++failures;
    }
}

fs::path fixtures;
fs::path work;
int counter = 0;

std::string u8(const fs::path &p) {
    const auto s = p.generic_u8string();
    return {s.begin(), s.end()};
}

// relative path -> contents (nullopt: a directory)
using Tree = std::map<std::string, std::optional<std::string>>;

Tree read_tree(const fs::path &root) {
    Tree t;
    for (const auto &item : fs::recursive_directory_iterator(root)) {
        const auto rel = u8(fs::relative(item.path(), root));
        if (item.is_directory()) {
            t[rel] = std::nullopt;
        } else {
            std::ifstream in(item.path(), std::ios::binary);
            t[rel] = std::string{std::istreambuf_iterator<char>{in}, {}};
        }
    }
    return t;
}

std::string repeat(std::string_view s, int n) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        out += s;
    }
    return out;
}

const Tree expected_tree{
    {"a.txt", "hello\n"},
    {"dir", std::nullopt},
    {"dir/sub", std::nullopt},
    {"dir/sub/empty", std::nullopt},
    {"dir/\xE5\xAD\x90.txt", repeat("\xE5\xAD\x90\n", 1000)}, // 子.txt
    {"\xC3\xA9.txt", "nfd name\n"},                           // é.txt, NFC
};

const std::string single = repeat("one stream, no tar inside\n", 100);

bool no_temporaries() {
    for (const auto &item : fs::directory_iterator(work)) {
        if (u8(item.path().filename()).starts_with(".seedarc-")) {
            return false;
        }
    }
    return true;
}

fs::path fresh_target() { return work / ("out-" + std::to_string(++counter)); }

std::expected<ForeignExtractSummary, seedarc::Error>
extract(std::string_view fixture, const fs::path &target, const ForeignExtractOptions &options = {},
        std::stop_token stop = {}) {
    return extract_foreign_archive(fixtures / fixture, target, options, stop);
}

// A refusal: the right code, and nothing left behind.
void refused(std::string_view fixture, ErrorCode code, const ForeignExtractOptions &options = {},
             std::stop_token stop = {}) {
    const auto target = fresh_target();
    const auto r = extract(fixture, target, options, stop);
    check(failed_with(r, code), std::string{fixture} + ": refused with the expected code");
    check(!fs::exists(target), std::string{fixture} + ": no target after the refusal");
    check(no_temporaries(), std::string{fixture} + ": no temporary left");
}

bool modified_at_fixture_time(const fs::path &file) {
    using namespace std::chrono;
    const auto t = clock_cast<system_clock>(fs::last_write_time(file));
    return duration_cast<seconds>(t.time_since_epoch()).count() == 1577934245;
}

void tree_tests() {
    struct Case {
        std::string_view fixture;
        ForeignFormat outer;
        std::optional<ForeignFormat> inner;
        std::uint64_t skipped;
        bool times; // zip keeps DOS local times, which depend on the host's time zone
    };
    const Case cases[] = {
        {"tree.tar", ForeignFormat::tar, std::nullopt, 2, true},
        {"tree.tar.gz", ForeignFormat::gzip, ForeignFormat::tar, 2, true},
        {"tree.tar.bz2", ForeignFormat::bzip2, ForeignFormat::tar, 2, true},
        {"tree.tar.xz", ForeignFormat::xz, ForeignFormat::tar, 2, true},
        {"tree.tar.zst", ForeignFormat::zstd, ForeignFormat::tar, 2, true},
        {"tree.zip", ForeignFormat::zip, std::nullopt, 0, false},
        {"tree.7z", ForeignFormat::seven_zip, std::nullopt, 0, true},
        {"tree.rar", ForeignFormat::rar, std::nullopt, 0, true},      // WinRAR, solid
        {"vol.part1.rar", ForeignFormat::rar, std::nullopt, 0, true}, // WinRAR, five volumes
        {"vol.part3.rar", ForeignFormat::rar, std::nullopt, 0, true}, // opened from a later part
        {"store.rar", ForeignFormat::rar, std::nullopt, 1, true},     // make_fixtures.py
    };
    for (const auto &c : cases) {
        const std::string name{c.fixture};
        const auto target = fresh_target();
        const auto r = extract(c.fixture, target);
        check(r.has_value(), name + ": extracts");
        if (!r) {
            std::cerr << "  " << r.error().message << '\n';
            continue;
        }
        check(r->layers.outer == c.outer && r->layers.inner == c.inner, name + ": layers");
        check(r->files == 3 && r->directories == 3, name + ": files and directories counted");
        check(r->skipped.size() == c.skipped, name + ": links skipped and listed");
        check(read_tree(target) == expected_tree, name + ": the expected tree");
        if (c.times) {
            check(modified_at_fixture_time(target / "a.txt"), name + ": modification time");
        }
        const auto d = detect_foreign_archive(fixtures / c.fixture);
        check(d && *d && (*d)->outer == c.outer && (*d)->inner == c.inner, name + ": detected");
    }
    check(no_temporaries(), "no temporaries after the tree cases");
}

void single_stream_tests() {
    for (const auto *fixture :
         {"single.txt.gz", "single.txt.bz2", "single.txt.xz", "single.txt.zst"}) {
        const std::string name{fixture};
        const auto target = fresh_target();
        const auto r = extract(fixture, target);
        check(r && r->files == 1 && !r->layers.inner, name + ": one file");
        check(read_tree(target) == Tree{{"single.txt", single}}, name + ": named from the archive");
        const auto l = list_foreign_archive(fixtures / fixture);
        check(l && l->entries.size() == 1 && l->entries[0].path == "single.txt" &&
                  l->entries[0].size == single.size(),
              name + ": listed with its decompressed size");
    }
}

void list_tests() {
    const auto l = list_foreign_archive(fixtures / "tree.tar.gz");
    check(l.has_value(), "tree.tar.gz lists");
    if (l) {
        check(l->entries.size() == 9, "tree.tar.gz: every entry listed, links included");
        std::map<std::string, ForeignEntryKind> kinds;
        for (const auto &e : l->entries) {
            kinds[e.path] = e.kind;
        }
        check(kinds["./link"] == ForeignEntryKind::symlink, "symlink listed as such");
        check(kinds["./hard"] == ForeignEntryKind::hardlink, "hard link listed as such");
        check(kinds["./dir/sub/empty"] == ForeignEntryKind::directory, "directory listed");
    }
    const auto z = list_foreign_archive(fixtures / "tree.zip");
    check(z && z->entries.size() == 6, "tree.zip lists its six entries");
    const auto n = detect_foreign_archive(fixtures / "notarchive.bin");
    check(n && !*n, "random bytes are no foreign archive");
    ForeignLimits few;
    few.max_entries = 2;
    check(failed_with(list_foreign_archive(fixtures / "tree.zip", few), ErrorCode::resource_limit),
          "listing respects max_entries");
}

void refusal_tests() {
    refused("dotdot.tar", ErrorCode::unsafe_path);
    refused("longname.tar", ErrorCode::resource_limit);   // a 304-byte component (limit 255)
    refused("deep.tar", ErrorCode::resource_limit);       // 71 components (limit 64)
    refused("filedir.tar", ErrorCode::malformed_archive); // a file written first is removed
    refused("dup.zip", ErrorCode::unsafe_path);
    refused("case.zip", ErrorCode::unsafe_path);
    refused("reserved.zip", ErrorCode::unsafe_path);
    refused("cp437.zip", ErrorCode::unsafe_path);
    refused("crc.zip", ErrorCode::integrity_error);
    refused("trunc.tar.gz", ErrorCode::malformed_archive);
    refused("crc.txt.gz", ErrorCode::integrity_error);
    refused("notarchive.bin", ErrorCode::unsupported_feature);

    const auto target = fresh_target();
    const auto r = extract("absolute.tar", target);
    check(r && read_tree(target) == Tree{{"abs.txt", "abs\n"}}, "leading '/' is dropped");
    check(r && r->warnings.size() == 1, "and reported");

    ForeignExtractOptions few;
    few.limits.max_entries = 2;
    refused("tree.zip", ErrorCode::resource_limit, few);
    refused("tree.tar.gz", ErrorCode::resource_limit, few); // counted while streaming
    ForeignExtractOptions capped;
    capped.limits.max_output_bytes = 10;
    refused("tree.7z", ErrorCode::resource_limit, capped);
    refused("single.txt.zst", ErrorCode::resource_limit, capped);

    std::stop_source stop;
    stop.request_stop();
    refused("tree.tar.gz", ErrorCode::cancelled, {}, stop.get_token());

    const auto existing = fresh_target();
    fs::create_directory(existing);
    check(failed_with(extract("tree.zip", existing), ErrorCode::output_conflict),
          "an existing target is never written into");
    check(fs::is_empty(existing) && no_temporaries(), "and stays as it was");
}

void password_tests() {
    // ZipCrypto checks one byte of the key, so a wrong password is found by that byte or, rarely,
    // only by the CRC that follows: either refusal is right.
    refused("enc-zipcrypto.zip", ErrorCode::invalid_argument); // no password given
    ForeignExtractOptions wrong;
    wrong.password = "nope";
    {
        const auto target = fresh_target();
        check(failed_with_any(extract("enc-zipcrypto.zip", target, wrong),
                              {ErrorCode::invalid_argument, ErrorCode::integrity_error}),
              "ZipCrypto: wrong password refused");
        check(!fs::exists(target) && no_temporaries(), "ZipCrypto: nothing left");
    }
    refused("enc-aes.zip", ErrorCode::invalid_argument, wrong); // AES has a password verifier
    refused("enc-headers.7z", ErrorCode::invalid_argument);     // the listing itself is encrypted
    check(
        failed_with(list_foreign_archive(fixtures / "enc-headers.7z"), ErrorCode::invalid_argument),
        "encrypted 7z headers cannot be listed without the password");
    ForeignExtractOptions right;
    right.password = "pw";
    for (const auto *fixture : {"enc-zipcrypto.zip", "enc-aes.zip", "enc-headers.7z"}) {
        const auto target = fresh_target();
        const auto r = extract(fixture, target, right);
        check(r && read_tree(target) == Tree{{"a.txt", "hello\n"}},
              std::string{fixture} + ": extracts with the password");
    }
}

// ADR-0024: RAR 5 through unrarun. The tree cases are in tree_tests.
void rar_tests() {
    const auto l = list_foreign_archive(fixtures / "store.rar");
    check(l && l->layers.outer == ForeignFormat::rar && l->entries.size() == 7, "store.rar lists");
    if (l) {
        std::map<std::string, ForeignEntryKind> kinds;
        for (const auto &e : l->entries) {
            kinds[e.path] = e.kind;
        }
        check(kinds["link"] == ForeignEntryKind::symlink, "rar: link listed as such");
        check(kinds["dir/sub/empty"] == ForeignEntryKind::directory,
              "rar: directory listed without a trailing '/'");
    }

    refused("dotdot.rar", ErrorCode::unsafe_path);
    refused("case.rar", ErrorCode::unsafe_path);
    refused("reserved.rar", ErrorCode::unsafe_path);
    refused("crc.rar", ErrorCode::integrity_error);
    refused("old4.rar", ErrorCode::unsupported_feature);
    refused("old14.rar", ErrorCode::unsupported_feature);
    const auto old = detect_foreign_archive(fixtures / "old4.rar");
    check(old && *old && (*old)->outer == ForeignFormat::rar, "RAR 4 is detected as RAR");

    ForeignExtractOptions few;
    few.limits.max_entries = 2;
    refused("tree.rar", ErrorCode::resource_limit, few);
    ForeignExtractOptions capped;
    capped.limits.max_output_bytes = 10;
    refused("tree.rar", ErrorCode::resource_limit, capped);
    ForeignExtractOptions small_window;
    small_window.limits.max_dictionary_bytes = 1024;
    refused("tree.rar", ErrorCode::resource_limit, small_window);
    std::stop_source stop;
    stop.request_stop();
    refused("tree.rar", ErrorCode::cancelled, {}, stop.get_token());

    // A set without its later volumes, and a cut archive, copied into the work directory.
    const auto copied = [](std::string_view fixture, std::string_view as, std::size_t keep) {
        std::ifstream in(fixtures / fixture, std::ios::binary);
        std::string bytes{std::istreambuf_iterator<char>(in), {}};
        bytes.resize(std::min(bytes.size(), keep));
        const auto path = work / as;
        std::ofstream(path, std::ios::binary)
            .write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return path;
    };
    const std::pair<fs::path, ErrorCode> broken[] = {
        {copied("vol.part1.rar", "alone.part1.rar", SIZE_MAX), ErrorCode::io_error},
        {copied("tree.rar", "cut.rar", 150), ErrorCode::malformed_archive},
    };
    for (const auto &[source, code] : broken) {
        const auto target = fresh_target();
        check(failed_with(extract_foreign_archive(source, target, {}), code),
              u8(source.filename()) + ": refused with the expected code");
        check(!fs::exists(target) && no_temporaries(), u8(source.filename()) + ": nothing left");
        fs::remove(source);
    }

    // WinRAR -oi: the second file is stored as a reference to the first.
    {
        std::string text;
        for (int i = 0; i < 300; ++i) {
            text += "line " + std::to_string(i) + " of the copied file\n";
        }
        const auto target = fresh_target();
        const auto r = extract("copy.rar", target);
        check(r && r->files == 2 && read_tree(target) == Tree{{"one.txt", text}, {"two.txt", text}},
              "copy.rar: a file copy is written as a regular file");
    }

    {
        const auto target = fresh_target();
        const auto r = extract("blake.rar", target); // BLAKE2sp instead of CRC32 (-htb)
        check(r && read_tree(target) == Tree{{"a.txt", "hello\n"}}, "blake.rar extracts");
    }

    refused("enc.rar", ErrorCode::invalid_argument); // no password given
    ForeignExtractOptions wrong;
    wrong.password = "nope";
    refused("enc.rar", ErrorCode::invalid_argument, wrong);
    refused("enc-headers.rar", ErrorCode::invalid_argument, wrong);
    check(failed_with(list_foreign_archive(fixtures / "enc-headers.rar"),
                      ErrorCode::invalid_argument),
          "encrypted RAR headers cannot be listed without the password");
    ForeignExtractOptions right;
    right.password = "pw";
    for (const auto *fixture : {"enc.rar", "enc-headers.rar"}) {
        const auto target = fresh_target();
        const auto r = extract(fixture, target, right);
        check(r && read_tree(target) == Tree{{"a.txt", "hello\n"}},
              std::string{fixture} + ": extracts with the password");
    }
}
} // namespace

int main(int argc, char **argv) {
#if defined(_WIN32) || defined(__linux__)
    if (argc != 3) {
        std::cerr << "usage: seedarc_foreign_tests FIXTURES_DIR WORK_DIR\n";
        return 2;
    }
    fixtures = fs::absolute(argv[1]);
    work = fs::absolute(fs::path{argv[2]}) / ("foreign-" + test_fixture::unique_suffix());
    fs::create_directories(work);
    try {
        tree_tests();
        single_stream_tests();
        list_tests();
        refusal_tests();
        password_tests();
        rar_tests();
    } catch (const std::exception &e) {
        std::cerr << "FAIL: exception: " << e.what() << '\n';
        ++failures;
    }
    if (const auto ec = test_fixture::remove_tree(work); ec) {
        std::cerr << "warning: work tree not removed: " << ec.message() << '\n';
    }
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "foreign archive tests passed\n";
    return 0;
#else
    (void)argc;
    (void)argv;
    std::cout << "skipped: no safe output backend on this platform\n";
    return 0;
#endif
}
