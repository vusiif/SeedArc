// SPDX-License-Identifier: GPL-3.0-or-later
// Foreign archives (ADR-0023, FMT-001): the fixtures of tests/foreign (make_fixtures.py and
// README.md there) listed and extracted, every refusal checked for its error code and for leaving
// nothing behind; and archives written in every format (phase 4), read back and compared.
#include "expect_error.hpp"
#include "seedarc/foreign_archive.hpp"
#include "test_fixture.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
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
        bool times; // zip and RAR 4 keep local times, which depend on the host's time zone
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
        {"store4.rar", ForeignFormat::rar, std::nullopt, 1, false},   // the same as RAR 4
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

// Names a zip does not mark as Unicode (FMT-001): guessed per archive, or as asked.
// The decoder memory cap (patch 0007, ForeignLimits::max_dictionary_bytes).
bool decoder_memory_refusal(const std::expected<ForeignExtractSummary, seedarc::Error> &r) {
    return failed_with(r, ErrorCode::resource_limit) &&
           r.error().message.find("decoder memory") != std::string::npos;
}

void decoder_memory_tests() {
    // An xz that declares a 4 GiB dictionary: refused under the default 1 GiB cap, nothing left.
    {
        const auto target = fresh_target();
        const auto r = extract("bigdict.xz", target);
        check(decoder_memory_refusal(r), "bigdict.xz: refused for its declared dictionary");
        if (!r) {
            std::cerr << "  " << r.error().message << '\n';
        }
        check(!fs::exists(target) && no_temporaries(), "bigdict.xz: nothing left behind");
        ForeignExtractOptions roomy;
        roomy.limits.max_dictionary_bytes = std::uint64_t{8} << 30;
        roomy.limits.max_decoder_memory_bytes = std::uint64_t{8} << 30; // the 2 GiB total too
        check(decoder_memory_refusal(extract("bigdict.xz", fresh_target(),
                                             [] {
                                                 ForeignExtractOptions o;
                                                 o.limits.max_dictionary_bytes = std::uint64_t{8}
                                                                                 << 30;
                                                 return o;
                                             }())),
              "bigdict.xz: still refused by the 2 GiB total when only the dictionary cap rises");
        const auto t2 = fresh_target();
        const auto ok = extract("bigdict.xz", t2, roomy);
        // A cap above the declared size lets the allocation through; the allocation itself may
        // still fail on a small machine, which is reported as plain "out of memory", never as the
        // cap.
        check(ok.has_value() || !decoder_memory_refusal(ok), "bigdict.xz: a higher cap is used");
    }
    // A cap below every dictionary refuses each decoder kind; the default then works again.
    ForeignExtractOptions low;
    low.limits.max_dictionary_bytes = 1;
    for (const auto fixture : {"tree.7z", "tree.tar.xz", "tree.tar.zst", "single.txt.xz"}) {
        const auto target = fresh_target();
        const auto r = extract(fixture, target, low);
        check(decoder_memory_refusal(r), std::string{fixture} + ": refused under a 1-byte cap");
        if (!r && !decoder_memory_refusal(r)) {
            std::cerr << "  " << r.error().message << '\n';
        }
        check(!fs::exists(target), std::string{fixture} + ": no target after the refusal");
        check(extract(fixture, fresh_target()).has_value(),
              std::string{fixture} + ": extracts under the default cap");
    }
    check(no_temporaries(), "no temporaries after the decoder memory cases");
    // Two reads at once: what one is refused is not why the other fails.
    {
        std::jthread refused([](const std::stop_token &stop) {
            while (!stop.stop_requested()) {
                (void)list_foreign_archive(fixtures / "bigdict.xz");
            }
        });
        int wrong = 0;
        for (int i = 0; i < 300; ++i) {
            const auto r = list_foreign_archive(fixtures / "trunc.tar.gz");
            wrong += r || r.error().message.find("decoder memory") != std::string::npos ? 1 : 0;
        }
        check(wrong == 0, "another read's refusal is not taken for this one's (" +
                              std::to_string(wrong) + " of 300)");
    }
}

void write_file(const fs::path &file, std::string_view data); // below

// A 7z file around `header`: the packed streams, then the header, both with the right checksums.
std::string sevenzip_with(std::string_view packed, std::string_view header) {
    const auto crc32 = [](std::string_view data) {
        std::uint32_t crc = 0xffffffffU;
        for (const char c : data) {
            crc ^= static_cast<unsigned char>(c);
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1U) ^ ((crc & 1U) != 0 ? 0xedb88320U : 0U);
            }
        }
        return ~crc;
    };
    const auto little = [](std::uint64_t value, int bytes) {
        std::string out;
        for (int i = 0; i < bytes; ++i) {
            out += static_cast<char>((value >> (8 * i)) & 0xffU);
        }
        return out;
    };
    const auto start =
        little(packed.size(), 8) + little(header.size(), 8) + little(crc32(header), 4);
    return std::string{"7z\xbc\xaf\x27\x1c\x00\x04", 8} + little(crc32(start), 4) + start +
           std::string{packed} + std::string{header};
}

// A 7z header may declare any size and any counts; what it makes us take has a cap (patch 0010).
void sevenzip_header_memory_tests() {
    const auto number = [](std::uint64_t value) {
        std::string out{"\xff"};
        for (int i = 0; i < 8; ++i) {
            out += static_cast<char>((value >> (8 * i)) & 0xffU);
        }
        return out;
    };
    const auto bytes = [](std::initializer_list<int> list) {
        std::string out;
        for (const int b : list) {
            out += static_cast<char>(b);
        }
        return out;
    };
    // One packed stream of one byte at offset 0.
    const auto one_stream = bytes({0x06, 0, 1, 0x09, 1, 0});
    // A header packed with LZMA2, `size` bytes when unpacked.
    const auto packed_header = [&](std::uint64_t size) {
        return sevenzip_with("x", bytes({0x17}) + one_stream +
                                      bytes({0x07, 0x0b, 1, 0, 1, 0x21, 0x21, 1, 0x10, 0x0c}) +
                                      number(size) + bytes({0, 0}));
    };
    constexpr std::uint64_t most = 0x7fffffff; // 7-Zip's own limit for a count
    const std::vector<std::pair<std::string, std::string>> hostile{
        {"8 GiB of packed header", packed_header(std::uint64_t{8} << 30)},
        {"packed streams",
         sevenzip_with("x", bytes({0x01, 0x04, 0x06, 0}) + number(most) + bytes({0x09, 1, 0}))},
        {"folders", sevenzip_with("x", bytes({0x01, 0x04}) + one_stream + bytes({0x07, 0x0b}) +
                                           number(most) + bytes({0, 0, 0}))},
        {"files in a folder",
         sevenzip_with("x", bytes({0x01, 0x04}) + one_stream +
                                bytes({0x07, 0x0b, 1, 0, 1, 1, 0, 0x0c, 1, 0, 0x08, 0x0d}) +
                                number(most) + bytes({0x09, 0, 0, 0}))},
        {"files with attributes",
         sevenzip_with("x", bytes({0x01, 0x05}) + number(most) + bytes({0x15, 2, 1, 0, 0, 0}))},
    };
    const auto archive = work / "header.7z";
    const auto refused_for_header = [](const auto &r) {
        const bool ok = failed_with(r, ErrorCode::resource_limit) &&
                        r.error().message.find("header") != std::string::npos;
        if (!ok) {
            std::cerr << "  " << (r ? "accepted" : r.error().message) << '\n';
        }
        return ok;
    };
    for (const auto &[what, content] : hostile) {
        write_file(archive, content);
        check(refused_for_header(list_foreign_archive(archive, ForeignLimits{})),
              "7z header, " + what + ": listing refused");
        const auto target = fresh_target();
        check(refused_for_header(extract_foreign_archive(archive, target, ForeignExtractOptions{})),
              "7z header, " + what + ": extraction refused");
        check(!fs::exists(target) && no_temporaries(), what + ": nothing left behind");
    }
    // The cap is the one of the caller: 1 MiB passes under 2 MiB (and is then found damaged).
    write_file(archive, packed_header(std::uint64_t{1} << 20));
    ForeignLimits limits;
    limits.max_dictionary_bytes = std::uint64_t{2} << 20;
    check(failed_with(list_foreign_archive(archive, limits), ErrorCode::malformed_archive),
          "7z header of 1 MiB: read under a 2 MiB cap");
    limits.max_dictionary_bytes = std::uint64_t{512} << 10;
    check(refused_for_header(list_foreign_archive(archive, limits)),
          "7z header of 1 MiB: refused under a 512 KiB cap");
}

void legacy_name_tests() {
    struct Case {
        std::string_view fixture;
        std::optional<ForeignNameEncoding> legacy;
        std::string_view name; // UTF-8
    };
    const Case cases[] = {
        {"gbk.zip", ForeignNameEncoding::gbk, "\xE6\x8A\xA5\xE5\x91\x8A.txt"}, // 报告.txt
        {"big5.zip", ForeignNameEncoding::big5,
         "\xE7\xB9\x81\xE9\xAB\x94\xE4\xB8\xAD\xE6\x96\x87\xE8\xAA\xAA\xE6\x98\x8E.txt"},
        {"sjis.zip", ForeignNameEncoding::shift_jis,
         "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x81\xAE\xE3\x83\x95\xE3\x82\xA1\xE3\x82\xA4"
         "\xE3\x83\xAB.txt"},
        {"euckr.zip", ForeignNameEncoding::euc_kr,
         "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4 \xEB\xAC\xB8\xEC\x84\x9C.txt"},
        {"utf8-noflag.zip", ForeignNameEncoding::utf8, "na\xC3\xAFve-\xE4\xB8\xAD\xE6\x96\x87.txt"},
        {"cp437.zip", ForeignNameEncoding::cp437, "caf\xC3\xA9.txt"},
        // Info-ZIP Unicode Path field: the name is Unicode, its GBK bytes are not used.
        {"izunicode.zip", std::nullopt, "\xE7\xBB\x9F\xE4\xB8\x80\xE7\xA0\x81.txt"},
    };
    for (const auto &c : cases) {
        const std::string fixture{c.fixture};
        const auto l = list_foreign_archive(fixtures / c.fixture, ForeignListOptions{});
        check(l && l->legacy_names == c.legacy, fixture + ": names read in the expected encoding");
        const auto target = fresh_target();
        const auto r = extract(c.fixture, target);
        check(r && r->legacy_names == c.legacy, fixture + ": extracts");
        if (!r) {
            std::cerr << "  " << r.error().message << '\n';
            continue;
        }
        check(fs::exists(target / fs::path{std::u8string{c.name.begin(), c.name.end()}}),
              fixture + ": file named as expected");
    }
    // The whole GBK tree, with 乗 (0x81 0x5C: its second byte is not a separator).
    const auto target = fresh_target();
    check(extract("gbk.zip", target).has_value(), "gbk.zip extracts");
    const std::string dir = "\xE4\xB8\xAD\xE6\x96\x87\xE7\x9B\xAE\xE5\xBD\x95"; // 中文目录
    const std::string note = dir + "/\xE8\xAF\xB4\xE6\x98\x8E\xE6\x96\x87\xE4\xBB\xB6.txt";
    const std::string jou = dir + "/\xE4\xB9\x97.txt";
    check(read_tree(target) ==
              Tree{{dir, std::nullopt},
                   {note, note},
                   {jou, jou},
                   {"\xE6\x8A\xA5\xE5\x91\x8A.txt", "\xE6\x8A\xA5\xE5\x91\x8A.txt"}},
          "gbk.zip: the expected tree");
    // Asked for another encoding: the GBK names do not all decode in Shift-JIS; listed with
    // U+FFFD, refused at extraction.
    ForeignListOptions sjis;
    sjis.name_encoding = ForeignNameEncoding::shift_jis;
    const auto l = list_foreign_archive(fixtures / "gbk.zip", sjis);
    check(l && l->legacy_names == ForeignNameEncoding::shift_jis &&
              std::ranges::any_of(l->entries,
                                  [](const ForeignEntry &e) {
                                      return e.path.find("\xEF\xBF\xBD") != std::string::npos;
                                  }),
          "gbk.zip as Shift-JIS: listed with U+FFFD");
    ForeignExtractOptions as_sjis;
    as_sjis.name_encoding = ForeignNameEncoding::shift_jis;
    refused("gbk.zip", ErrorCode::unsafe_path, as_sjis);
    ForeignListOptions as_gbk;
    as_gbk.name_encoding = ForeignNameEncoding::gbk;
    const auto b = list_foreign_archive(fixtures / "big5.zip", as_gbk);
    check(b && b->legacy_names == ForeignNameEncoding::gbk, "big5.zip as GBK: read as asked");
    // Labels.
    for (const auto e :
         {ForeignNameEncoding::automatic, ForeignNameEncoding::utf8, ForeignNameEncoding::gbk,
          ForeignNameEncoding::big5, ForeignNameEncoding::shift_jis, ForeignNameEncoding::euc_kr,
          ForeignNameEncoding::cp437}) {
        check(parse_foreign_name_encoding(foreign_name_encoding_label(e)) == e,
              "name encoding label round-trips: " + std::string{foreign_name_encoding_label(e)});
    }
    check(parse_foreign_name_encoding("CP936") == ForeignNameEncoding::gbk &&
              parse_foreign_name_encoding("Shift-JIS") == ForeignNameEncoding::shift_jis &&
              !parse_foreign_name_encoding("latin1"),
          "name encoding aliases");
}

// The progress reports (ProgressCallback): each phase from 0 to its total, never backwards.
struct Recorded {
    std::vector<Progress> reports;
    std::vector<std::string> named; // the files in hand, as reported
    void add(const Progress &p) {
        reports.push_back(p);
        reports.back().files = {}; // valid only during the call
        for (const auto &f : p.files) {
            named.push_back(f.done <= f.size || f.size == 0 ? f.path : "too far: " + f.path);
        }
    }
    [[nodiscard]] bool well_formed(std::initializer_list<ProgressPhase> phases) const {
        std::vector<ProgressPhase> seen;
        for (std::size_t i = 0; i < reports.size(); ++i) {
            const auto &p = reports[i];
            if (p.total != 0 && p.done > p.total) {
                return false;
            }
            if (seen.empty() || seen.back() != p.phase) {
                if (p.done != 0) {
                    return false;
                }
                seen.push_back(p.phase);
            } else if (p.done < reports[i - 1].done) {
                return false;
            }
            const bool last = i + 1 == reports.size() || reports[i + 1].phase != p.phase;
            if (last && p.total != 0 && p.done != p.total) {
                return false;
            }
        }
        return std::ranges::equal(seen, phases);
    }
};

void progress_tests() {
    for (const auto *fixture : {"tree.zip", "tree.7z", "tree.tar", "tree.tar.xz", "tree.rar",
                                "single.txt.gz", "gbk.zip"}) {
        const std::string name{fixture};
        Recorded rec;
        ForeignExtractOptions o;
        o.on_progress = [&rec](const Progress &p) { rec.add(p); };
        const auto r = extract(fixture, fresh_target(), o);
        check(r.has_value(), name + ": extracts with progress");
        check(r && rec.reports.back().files_total == r->files &&
                  rec.reports.back().files_done == r->files,
              name + ": files counted");
        check(rec.well_formed({ProgressPhase::decoding, ProgressPhase::checking}),
              name + ": decoding then checking, each from 0 to its total");
        const auto decoded = std::ranges::find_if(
            rec.reports, [](const Progress &p) { return p.phase == ProgressPhase::decoding; });
        const bool stream = name.ends_with(".xz") || name.ends_with(".gz");
        check(decoded != rec.reports.end() &&
                  decoded->total ==
                      (stream ? fs::file_size(fixtures / fixture) : (r ? r->bytes : 0)),
              name + ": decoding total (file bytes, or the archive's bytes for a stream)");
        const auto checked = std::ranges::find_if(
            rec.reports, [](const Progress &p) { return p.phase == ProgressPhase::checking; });
        check(checked != rec.reports.end() && r && checked->total == r->bytes,
              name + ": checking total");
    }
    Recorded rec;
    ForeignExtractOptions o;
    o.recheck_contents = false;
    o.on_progress = [&rec](const Progress &p) { rec.reports.push_back(p); };
    check(extract("tree.zip", fresh_target(), o).has_value() &&
              rec.well_formed({ProgressPhase::decoding}),
          "no checking phase without recheck_contents");
    // A callback that throws: the extraction goes on.
    ForeignExtractOptions thrower;
    thrower.on_progress = [](const Progress &) { throw 1; };
    check(extract("tree.zip", fresh_target(), thrower).has_value(),
          "a throwing progress callback does not stop the extraction");
    // Listing a compressed stream decodes it whole: decoding over the archive's bytes. Archives
    // listed from their headers report nothing.
    for (const auto *fixture : {"tree.tar.xz", "tree.tar.zst", "single.txt.gz"}) {
        Recorded listed;
        ForeignListOptions lo;
        lo.on_progress = [&listed](const Progress &p) { listed.reports.push_back(p); };
        const auto l = list_foreign_archive(fixtures / fixture, lo);
        check(l.has_value() && listed.well_formed({ProgressPhase::decoding}) &&
                  !listed.reports.empty() &&
                  listed.reports.front().total == fs::file_size(fixtures / fixture),
              std::string{fixture} + ": listing reports decoding over the archive's bytes");
    }
    Recorded headers;
    ForeignListOptions ho;
    ho.on_progress = [&headers](const Progress &p) { headers.reports.push_back(p); };
    check(list_foreign_archive(fixtures / "tree.7z", ho).has_value() && headers.reports.empty(),
          "tree.7z: listing from the headers reports nothing");
}
void refusal_tests() {
    refused("dotdot.tar", ErrorCode::unsafe_path);
    refused("longname.tar", ErrorCode::resource_limit);   // a 304-byte component (limit 255)
    refused("deep.tar", ErrorCode::resource_limit);       // 71 components (limit 64)
    refused("filedir.tar", ErrorCode::malformed_archive); // a file written first is removed
    refused("dup.zip", ErrorCode::unsafe_path);
    refused("case.zip", ErrorCode::unsafe_path);
    refused("reserved.zip", ErrorCode::unsafe_path);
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

std::uint32_t crc32_of(std::string_view data) {
    std::uint32_t c = 0xFFFFFFFFU;
    for (const char byte : data) {
        c ^= static_cast<unsigned char>(byte);
        for (int k = 0; k < 8; ++k) {
            c = (c >> 1) ^ (0xEDB88320U & (0U - (c & 1U)));
        }
    }
    return ~c;
}

// 2020-01-02 03:04:04 on this machine's clock, in ns since 1970.
std::int64_t fixture_local_time() {
    std::tm tm{};
    tm.tm_year = 120;
    tm.tm_mday = 2;
    tm.tm_hour = 3;
    tm.tm_min = 4;
    tm.tm_sec = 4;
    tm.tm_isdst = -1;
    return static_cast<std::int64_t>(std::mktime(&tm)) * 1'000'000'000;
}

// ADR-0024: RAR 1.5 to 4.x. store4.rar is also in tree_tests.
void rar4_tests() {
    // Archives of RAR 1.54, 2.50, 3.00 and WinRAR 4.20 (README.md). What they hold was compared
    // with WinRAR's UnRAR; here by size and CRC-32.
    struct File {
        std::string_view name;
        std::size_t size;
        std::uint32_t crc;
    };
    struct Case {
        std::string_view fixture;
        const char *password;
        std::vector<File> files;
    };
    const Case cases[] = {
        {"r154.rar", nullptr, {{"README.md", 4198, 0x509E5E3CU}}},
        {"r250-lz.rar", nullptr, {{"BIGLZ.BIN", 167936, 0x46CE9077U}}},
        {"r250-solid.rar",
         nullptr,
         {{"SOLID1.TXT", 15840, 0x97668CF2U}, {"SOLID2.TXT", 13800, 0x28833332U}}},
        {"r300-vol.rar", nullptr, {{"cvolume.bin", 4096, 0x96DE2BEFU}}},
        {"r300-e8e9.rar", nullptr, {{"x86_e8e9_stream.bin", 196608, 0xDC573E1BU}}},
        {"r300-rgb.rar", nullptr, {{"rgb_gradient_24bit.bmp", 196662, 0xBF03AA49U}}},
        {"r300-ppmd.rar", nullptr, {{"repeated_phrase_64k.txt", 44544, 0x884FAB33U}}},
        {"r300-enc.rar", "password", {{"hello.txt", 30, 0xA538535EU}}},
        {"r420-enc-headers.rar", "password", {{"hello.txt", 30, 0xA538535EU}}},
        {"r420-enc-mixed.rar",
         "known-pass",
         {{"1File.txt", 5, 0x578A2019U},
          {"2\xE4\xB8\xAD\xE6\x96\x87.txt", 32, 0x1E180200U},
          {"3Sec.txt", 30, 0xBEF64217U}}},
        {"r420-time.rar", nullptr, {{"hello.txt", 30, 0xA538535EU}}},
    };
    for (const auto &c : cases) {
        const std::string name{c.fixture};
        ForeignExtractOptions options;
        if (c.password != nullptr) {
            refused(c.fixture, ErrorCode::invalid_argument); // none given
            options.password = "wrong";
            refused(c.fixture, ErrorCode::invalid_argument, options);
            options.password = c.password;
        }
        const auto target = fresh_target();
        const auto r = extract(c.fixture, target, options);
        check(r.has_value(), name + ": extracts" + (r ? "" : " (" + r.error().message + ")"));
        const auto tree = r ? read_tree(target) : Tree{};
        check(tree.size() == c.files.size(), name + ": the expected number of files");
        for (const auto &f : c.files) {
            const auto at = tree.find(std::string{f.name});
            check(at != tree.end() && at->second && at->second->size() == f.size &&
                      crc32_of(*at->second) == f.crc,
                  name + ": " + std::string{f.name} + " as UnRAR has it");
        }
    }

    const auto l = list_foreign_archive(fixtures / "store4.rar");
    check(l && l->entries.size() == 7 && !l->legacy_names, "store4.rar lists, names Unicode");
    for (const auto &e : l ? l->entries : std::vector<ForeignEntry>{}) {
        check(e.modified == fixture_local_time(), "store4.rar: local time of " + e.path);
        check((e.path == "link") == (e.kind == ForeignEntryKind::symlink),
              "store4.rar: only the link is a link");
    }

    // Names without a Unicode form: guessed, or read as asked.
    const auto target = fresh_target();
    const auto g = extract("gbk4.rar", target);
    const std::string dir = "\xE4\xB8\xAD\xE6\x96\x87\xE7\x9B\xAE\xE5\xBD\x95"; // 中文目录
    const std::string note = dir + "/\xE8\xAF\xB4\xE6\x98\x8E\xE6\x96\x87\xE4\xBB\xB6.txt";
    const std::string jou = dir + "/\xE4\xB9\x97.txt"; // 乗: its second GBK byte is '\'
    const std::string report = "\xE6\x8A\xA5\xE5\x91\x8A.txt";
    check(g && g->legacy_names == ForeignNameEncoding::gbk, "gbk4.rar: the encoding is guessed");
    check(g && read_tree(target) ==
                   Tree{{dir, std::nullopt}, {note, note}, {jou, jou}, {report, report}},
          "gbk4.rar: the expected tree");
    ForeignExtractOptions one;
    one.paths = {jou};
    const auto single_target = fresh_target();
    check(extract("gbk4.rar", single_target, one).has_value() &&
              read_tree(single_target) == Tree{{dir, std::nullopt}, {jou, jou}},
          "gbk4.rar: one file by its decoded path");
    ForeignExtractOptions sjis;
    sjis.name_encoding = ForeignNameEncoding::shift_jis;
    refused("gbk4.rar", ErrorCode::unsafe_path, sjis);

    refused("dotdot4.rar", ErrorCode::unsafe_path);
    refused("crc4.rar", ErrorCode::integrity_error);
    refused("old4.rar", ErrorCode::malformed_archive); // a signature and filler
    const auto old = detect_foreign_archive(fixtures / "old4.rar");
    check(old && *old && (*old)->outer == ForeignFormat::rar, "RAR 4 is detected as RAR");
    ForeignExtractOptions tight;
    tight.limits.max_dictionary_bytes = 1024;
    refused("r300-e8e9.rar", ErrorCode::resource_limit, tight);
    refused("r300-ppmd.rar", ErrorCode::resource_limit, tight);

    // After other bytes in a file, found by its checked main header.
    std::string bytes = "\x89PNG" + std::string(5000, 'x') + std::string("Rar!\x1A\x07\0", 7) +
                        std::string(40, 'y'); // a signature alone is not an archive
    const auto start = bytes.size();
    std::ifstream in(fixtures / "store4.rar", std::ios::binary);
    bytes.append(std::istreambuf_iterator<char>(in), {});
    const auto picture = work / "picture.png";
    std::ofstream(picture, std::ios::binary)
        .write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    const auto inside = list_foreign_archive(picture);
    check(inside && inside->archive_offset == start && inside->entries.size() == 7,
          "RAR 4 after other bytes is found");
    fs::remove(picture);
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
    refused("old14.rar", ErrorCode::unsupported_feature);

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
// --- writing (phase 4) ---

void write_file(const fs::path &file, std::string_view data) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::string read_file(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>{in}, {}};
}

fs::path from_u8(std::string_view s) { return fs::path{std::u8string{s.begin(), s.end()}}; }

// work/create-src/tree: the tree of the fixtures, written fresh (the input of every create test).
fs::path create_source() {
    const auto base = work / "create-src";
    if (!fs::exists(base)) {
        for (const auto &[rel, data] : expected_tree) {
            if (data) {
                write_file(base / "tree" / from_u8(rel), *data);
            } else {
                fs::create_directories(base / "tree" / from_u8(rel));
            }
        }
    }
    return base;
}

std::expected<ForeignCreateSummary, seedarc::Error>
create(const std::vector<fs::path> &inputs, const fs::path &output, ForeignLayers format,
       std::optional<unsigned> threads = 1, const std::string &tier = "medium",
       std::stop_token stop = {}) {
    ForeignCreateOptions options;
    options.format = format;
    options.tier = tier;
    options.threads = threads;
    return create_foreign_archive(inputs, output, options, stop);
}

// A create refusal: the right code, no output, no temporary.
void create_refused(const std::vector<fs::path> &inputs, ForeignLayers format, ErrorCode code,
                    const std::string &name, const std::string &tier = "medium",
                    std::stop_token stop = {}) {
    const auto output = work / ("refused-" + std::to_string(++counter) + ".out");
    check(failed_with(create(inputs, output, format, 1, tier, stop), code),
          name + ": refused with the expected code");
    check(!fs::exists(output), name + ": no output");
    check(no_temporaries(), name + ": no temporary left");
}

void create_progress_tests() {
    const auto base = create_source();
    for (const auto *ext : {"zip", "7z", "tar.zst", "tar.gz"}) {
        const std::string name = std::string{"create progress "} + ext;
        Recorded rec;
        ForeignCreateOptions options;
        options.format = *parse_foreign_format(ext);
        options.threads = 2;
        options.on_progress = [&rec](const Progress &p) { rec.add(p); };
        const auto r = create_foreign_archive(std::vector<fs::path>{base / "tree"},
                                              work / (std::string{"progress."} + ext), options);
        check(r.has_value(), name + ": written");
        check(rec.well_formed({ProgressPhase::preparing, ProgressPhase::encoding}),
              name + ": preparing then encoding, each from 0 to its total");
        check(!rec.reports.empty() && r && rec.reports.back().files_total == r->files &&
                  rec.reports.back().files_done == r->files,
              name + ": files counted");
        check(!rec.reports.empty() && r && rec.reports.back().total == r->input_bytes,
              name + ": encoding total = input bytes");
    }
    // A file large enough for reports on the way: it is the one named, in both directions.
    const auto big = work / "progress-big.bin";
    {
        std::vector<char> bytes(std::size_t{6} << 20);
        std::uint32_t x = 7;
        for (auto &b : bytes) {
            x = x * 1664525U + 1013904223U;
            b = static_cast<char>(x >> 24);
        }
        std::ofstream(big, std::ios::binary)
            .write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    const auto only_big = [](const Recorded &rec) {
        return !rec.named.empty() && std::ranges::all_of(rec.named, [](const auto &n) {
            return n == "progress-big.bin";
        });
    };
    for (const auto *ext : {"zip", "7z", "tar.zst"}) {
        const std::string name = std::string{"progress of a large file, "} + ext;
        const auto archive = work / (std::string{"progress-big."} + ext);
        Recorded packing;
        ForeignCreateOptions options;
        options.format = *parse_foreign_format(ext);
        options.on_progress = [&packing](const Progress &p) { packing.add(p); };
        check(create_foreign_archive(std::vector<fs::path>{big}, archive, options).has_value() &&
                  only_big(packing),
              name + ": named while packing");
        Recorded unpacking;
        ForeignExtractOptions back;
        back.on_progress = [&unpacking](const Progress &p) { unpacking.add(p); };
        check(extract_foreign_archive(archive, fresh_target(), back).has_value() &&
                  only_big(unpacking),
              name + ": named while extracting");
    }
}

void create_tests() {
    const auto base = create_source();
    // One directory given: its contents at the archive's root, as compress stores them.
    const auto expected = read_tree(base / "tree");
    check(expected == expected_tree, "create: the source tree written");
    const std::vector<fs::path> input{base / "tree"};
    struct Case {
        const char *extension;
        ForeignLayers layers;
    };
    const Case cases[] = {
        {"zip", {ForeignFormat::zip, {}}},
        {"7z", {ForeignFormat::seven_zip, {}}},
        {"tar", {ForeignFormat::tar, {}}},
        {"tar.gz", {ForeignFormat::gzip, ForeignFormat::tar}},
        {"tar.bz2", {ForeignFormat::bzip2, ForeignFormat::tar}},
        {"tar.xz", {ForeignFormat::xz, ForeignFormat::tar}},
        {"tar.zst", {ForeignFormat::zstd, ForeignFormat::tar}},
    };
    for (const auto &c : cases) {
        const std::string name = std::string{"create "} + c.extension;
        const auto archive = work / (std::string{"created."} + c.extension);
        const auto r = create(input, archive, c.layers);
        check(r.has_value(), name + ": written");
        if (!r) {
            std::cerr << "  " << r.error().message << '\n';
            continue;
        }
        check(r->files == 3 && r->directories == 3, name + ": files and directories counted (" +
                                                        std::to_string(r->files) + ", " +
                                                        std::to_string(r->directories) + ")");
        check(r->input_bytes == 6 + 4000 + 9, name + ": input bytes");
        check(r->archive_bytes == fs::file_size(archive), name + ": archive bytes");
        check(foreign_format_for_name(archive) == c.layers, name + ": named for its format");
        const auto d = detect_foreign_archive(archive);
        check(d && *d && (*d)->outer == c.layers.outer && (*d)->inner == c.layers.inner,
              name + ": detected as written");
        const auto target = fresh_target();
        const auto x = extract_foreign_archive(archive, target, {});
        if (!x) {
            std::cerr << "  " << x.error().message << '\n';
        }
        check(x && x->files == 3 && x->directories == 3, name + ": extracts every entry");
        check(read_tree(target) == expected, name + ": the same tree back");

        // The same input, options and thread count give the same bytes.
        const auto again = work / (std::string{"again."} + c.extension);
        check(create(input, again, c.layers).has_value() && read_file(again) == read_file(archive),
              name + ": deterministic with one thread");

        // Writing never replaces a file.
        check(failed_with(create(input, archive, c.layers), ErrorCode::output_conflict),
              name + ": an existing output is refused");
    }

    // One file in a single stream; extraction names it from the archive.
    for (const auto &[extension, format] :
         {std::pair{"gz", ForeignFormat::gzip}, std::pair{"bz2", ForeignFormat::bzip2},
          std::pair{"xz", ForeignFormat::xz}, std::pair{"zst", ForeignFormat::zstd}}) {
        const std::string name = std::string{"create single ."} + extension;
        const auto file = base / "tree" / "a.txt";
        const auto archive = work / (std::string{"single.txt."} + extension);
        const auto r = create({file}, archive, {format, {}});
        check(r && r->files == 1 && r->directories == 0, name + ": written");
        const auto target = fresh_target();
        const auto x = extract_foreign_archive(archive, target, {});
        check(x && read_tree(target) == Tree{{"single.txt", "hello\n"}},
              name + ": the file back, named from the archive");
        create_refused(input, {format, {}}, ErrorCode::invalid_argument,
                       name + ": a directory is refused");
        create_refused({file, base / "tree" / from_u8("\xC3\xA9.txt")}, {format, {}},
                       ErrorCode::invalid_argument, name + ": two files are refused");
    }

    // Each tier, smallest .. fastest, writes an archive that extracts to the same tree.
    for (const auto *tier : {"smallest", "smaller", "faster", "fastest"}) {
        for (const auto format : {ForeignFormat::seven_zip, ForeignFormat::zstd}) {
            const ForeignLayers layers = format == ForeignFormat::zstd
                                             ? ForeignLayers{format, ForeignFormat::tar}
                                             : ForeignLayers{format, {}};
            const auto archive =
                work / ("tier-" + std::string{tier} + "." + foreign_format_label(layers));
            const auto r = create(input, archive, layers, 2, tier);
            const auto target = fresh_target();
            check(r && extract_foreign_archive(archive, target, {}) &&
                      read_tree(target) == expected,
                  std::string{"tier "} + tier + " " + foreign_format_label(layers));
        }
    }

    // The tier picks the level.
    check(foreign_level({ForeignFormat::zip, {}}, "smallest") == 9 &&
              foreign_level({ForeignFormat::zip, {}}, "fastest") == 1 &&
              foreign_level({ForeignFormat::zstd, ForeignFormat::tar}, "smallest") == 19 &&
              foreign_level({ForeignFormat::tar, {}}, "medium") == 0,
          "levels by tier");
    check(!foreign_level({ForeignFormat::zip, {}}, "middle"), "an unknown tier has no level");

    // Names and labels.
    check(foreign_format_for_name("a.TGZ") ==
              ForeignLayers{ForeignFormat::gzip, ForeignFormat::tar},
          "a .tgz name is tar.gz");
    check(foreign_format_for_name("a.tar.zst") ==
              ForeignLayers{ForeignFormat::zstd, ForeignFormat::tar},
          "a .tar.zst name is tar.zst");
    check(foreign_format_for_name("a.gz") == ForeignLayers{ForeignFormat::gzip, {}},
          "a .gz name is gz");
    check(!foreign_format_for_name("a.sarc") && !foreign_format_for_name("a.rar"),
          "no foreign format to write for .sarc or .rar");
    check(parse_foreign_format("tar.xz") == ForeignLayers{ForeignFormat::xz, ForeignFormat::tar} &&
              parse_foreign_format("zstd") == ForeignLayers{ForeignFormat::zstd, {}} &&
              !parse_foreign_format("rar"),
          "format names parse; rar is not one");
    check(foreign_format_label({ForeignFormat::bzip2, ForeignFormat::tar}) == "tar.bz2",
          "label tar.bz2");

    // Refusals leave nothing behind.
    create_refused(input, {ForeignFormat::rar, {}}, ErrorCode::unsupported_feature,
                   "RAR is never written");
    create_refused(input, {ForeignFormat::zip, ForeignFormat::tar}, ErrorCode::invalid_argument,
                   "tar inside zip is no format");
    create_refused(input, {ForeignFormat::zip, {}}, ErrorCode::invalid_argument, "unknown tier",
                   "middle");
    create_refused({work / "no-such-input"}, {ForeignFormat::zip, {}}, ErrorCode::io_error,
                   "a missing input");
    {
        std::stop_source stopped;
        stopped.request_stop();
        create_refused(input, {ForeignFormat::seven_zip, {}}, ErrorCode::cancelled,
                       "a stopped create", "medium", stopped.get_token());
    }
    {
        const auto output = work / "bad-threads.zip";
        check(failed_with(create(input, output, {ForeignFormat::zip, {}}, 0),
                          ErrorCode::invalid_argument) &&
                  !fs::exists(output),
              "zero threads are refused");
    }
    check(no_temporaries(), "no temporaries after the create cases");
}

// --- FMT-002: encryption when writing ---

std::expected<ForeignCreateSummary, seedarc::Error>
create_encrypted(const fs::path &output, ForeignLayers format, std::optional<std::string> password,
                 bool names = false) {
    ForeignCreateOptions options;
    options.format = format;
    options.threads = 1;
    options.password = std::move(password);
    options.encrypt_names = names;
    return create_foreign_archive(std::vector<fs::path>{create_source() / "tree"}, output, options);
}

void encryption_tests() {
    const ForeignLayers zip{ForeignFormat::zip, {}};
    const ForeignLayers seven{ForeignFormat::seven_zip, {}};
    const auto expected = read_tree(create_source() / "tree");
    ForeignExtractOptions wrong;
    wrong.password = "not it";
    struct Case {
        const char *name;
        ForeignLayers format;
        std::string password;
        bool names;
    };
    const Case cases[] = {
        {"enc.zip", zip, "Secret pw!", false},
        {"enc.7z", seven, "\xE5\xAF\x86\xE7\xA0\x81 pw", false}, // "密码 pw": 7z takes UTF-8
        {"enc-names.7z", seven, "Secret pw!", true},
    };
    for (const auto &c : cases) {
        const std::string name = std::string{"encrypt "} + c.name;
        const auto archive = work / c.name;
        const auto r = create_encrypted(archive, c.format, c.password, c.names);
        check(r && r->encrypted && r->names_encrypted == c.names, name + ": written, as asked");
        if (!r) {
            std::cerr << "  " << r.error().message << '\n';
            continue;
        }
        const auto listed = list_foreign_archive(archive);
        if (c.names) {
            check(failed_with(listed, ErrorCode::invalid_argument) &&
                      listed.error().message == foreign_password_needed,
                  name + ": the listing needs the password");
            ForeignListOptions with;
            with.password = c.password;
            const auto l = list_foreign_archive(archive, with);
            check(l && l->entries.size() == 6, name + ": listed with the password");
        } else {
            check(listed && listed->entries.size() == 6 &&
                      std::ranges::any_of(listed->entries,
                                          [](const ForeignEntry &e) { return e.encrypted; }),
                  name + ": names listed without the password, files marked encrypted");
        }
        {
            const auto target = fresh_target();
            const auto x = extract_foreign_archive(archive, target, {});
            check(failed_with(x, ErrorCode::invalid_argument) && !fs::exists(target),
                  name + ": refused without the password");
        }
        {
            const auto target = fresh_target();
            const auto x = extract_foreign_archive(archive, target, wrong);
            // zip AES checks the password, and so does a 7z listing (its checksum); 7z contents
            // carry no check, so a wrong key shows as damaged data, said to be maybe the password.
            const bool as_wrong =
                c.format == zip || c.names
                    ? failed_with(x, ErrorCode::invalid_argument) &&
                          x.error().message == foreign_wrong_password
                    : failed_with_any(x,
                                      {ErrorCode::malformed_archive, ErrorCode::integrity_error}) &&
                          x.error().message.find("wrong password?") != std::string::npos;
            if (!x) {
                std::cerr << "  wrong password: " << x.error().message << '\n';
            }
            check(as_wrong && !fs::exists(target) && no_temporaries(),
                  name + ": a wrong password is refused, and said to be one");
        }
        ForeignExtractOptions right;
        right.password = c.password;
        const auto target = fresh_target();
        const auto x = extract_foreign_archive(archive, target, right);
        if (!x) {
            std::cerr << "  " << x.error().message << '\n';
        }
        check(x && read_tree(target) == expected, name + ": the same tree back with the password");
    }

    // Refusals, before anything is written.
    const auto refuse = [&](ForeignLayers format, std::optional<std::string> password, bool names,
                            const std::string &name) {
        const auto output = work / ("refused-" + std::to_string(++counter) + ".out");
        check(failed_with(create_encrypted(output, format, std::move(password), names),
                          ErrorCode::invalid_argument) &&
                  !fs::exists(output) && no_temporaries(),
              "encrypt refused: " + name);
    };
    refuse({ForeignFormat::gzip, ForeignFormat::tar}, "pw", false, "tar.gz cannot be encrypted");
    refuse({ForeignFormat::tar, {}}, "pw", false, "tar cannot be encrypted");
    refuse(zip, "pw", true, "zip cannot encrypt names");
    refuse(seven, std::nullopt, true, "names need a password");
    refuse(seven, "", false, "an empty password");
    refuse(zip, "\xE5\xAF\x86\xE7\xA0\x81", false, "a zip password that is not ASCII");
    refuse(zip, std::string(100, 'x'), false, "a zip password over 99 characters");
    refuse(seven, "\xFF\xFE", false, "a password that is not UTF-8");
}

// --- FMT-002: what extraction restores besides the bytes ---

// A ustar archive by hand: `files` (name, mode, data), every entry at the fixtures' time.
std::string ustar(const std::vector<std::tuple<std::string, unsigned, std::string>> &files) {
    std::string out;
    const auto octal = [](char *field, std::size_t width, std::uint64_t value) {
        std::string digits(width - 1, '0');
        for (std::size_t i = width - 1; i-- > 0 && value != 0; value >>= 3) {
            digits[i] = static_cast<char>('0' + (value & 7));
        }
        std::copy(digits.begin(), digits.end(), field);
        field[width - 1] = '\0';
    };
    for (const auto &[name, mode, data] : files) {
        std::array<char, 512> h{};
        std::copy(name.begin(), name.end(), h.data());
        octal(h.data() + 100, 8, mode);
        octal(h.data() + 108, 8, 0);
        octal(h.data() + 116, 8, 0);
        octal(h.data() + 124, 12, data.size());
        octal(h.data() + 136, 12, 1577934245);
        std::fill(h.begin() + 148, h.begin() + 156, ' ');
        h[156] = '0';
        std::copy_n("ustar", 6, h.data() + 257);
        h[263] = '0';
        h[264] = '0';
        unsigned sum = 0;
        for (const char c : h) {
            sum += static_cast<unsigned char>(c);
        }
        octal(h.data() + 148, 7, sum);
        h[155] = ' ';
        out.append(h.data(), h.size());
        out += data;
        out.append((512 - data.size() % 512) % 512, '\0');
    }
    out.append(1024, '\0');
    return out;
}

void metadata_tests() {
    // Directory times (the fixtures' directories carry the same time as their files).
    for (const auto *fixture : {"tree.tar", "tree.7z", "tree.rar"}) {
        const auto target = fresh_target();
        const auto r = extract(fixture, target);
        check(r && modified_at_fixture_time(target / "dir") &&
                  modified_at_fixture_time(target / "dir" / "sub" / "empty"),
              std::string{fixture} + ": directories keep their modification times");
    }

    // The owner's execute bit, from the recorded Unix mode (Linux; Windows has none to set).
    const auto tar = work / "modes.tar";
    write_file(tar, ustar({{"run.sh", 0755, "#!/bin/sh\n"}, {"data.txt", 0644, "data\n"}}));
    const auto listed = list_foreign_archive(tar);
    check(listed && listed->entries.size() == 2 && listed->entries[0].posix_mode &&
              (*listed->entries[0].posix_mode & 0777) == 0755,
          "modes.tar: the Unix mode is listed");
    {
        const auto target = fresh_target();
        const auto r = extract_foreign_archive(tar, target, {});
        check(r && read_tree(target) == Tree{{"run.sh", "#!/bin/sh\n"}, {"data.txt", "data\n"}},
              "modes.tar: extracts");
#ifdef __linux__
        using fs::perms;
        const auto run = fs::status(target / "run.sh").permissions();
        const auto data = fs::status(target / "data.txt").permissions();
        check((run & perms::all) == (perms::owner_all), "modes.tar: run.sh is 0700");
        check((data & perms::all) == (perms::owner_read | perms::owner_write),
              "modes.tar: data.txt stays 0600");
#endif
    }

    // The total decoder memory: a 1-byte limit refuses every capped decoder, as such.
    ForeignExtractOptions tight;
    tight.limits.max_decoder_memory_bytes = 1;
    ForeignExtractOptions modest;
    modest.limits.max_decoder_memory_bytes = std::uint64_t{64} << 20;
    for (const auto fixture : {"tree.7z", "tree.tar.xz", "tree.tar.zst", "single.txt.xz"}) {
        const auto target = fresh_target();
        const auto r = extract(fixture, target, tight);
        check(decoder_memory_refusal(r) && r.error().message.find("at once") != std::string::npos,
              std::string{fixture} + ": refused under a 1-byte total");
        if (!r && !decoder_memory_refusal(r)) {
            std::cerr << "  " << r.error().message << '\n';
        }
        check(!fs::exists(target), std::string{fixture} + ": nothing left");
        check(extract(fixture, fresh_target(), modest).has_value(),
              std::string{fixture} + ": extracts under a 64 MiB total");
    }
    // A multithreaded xz (several blocks): the decoder takes fewer threads under a small total.
    {
        const auto big = work / "blocks-src";
        std::string data;
        for (int i = 0; data.size() < (std::size_t{6} << 20); ++i) {
            data += std::to_string(i * 2654435761U) + '\n';
        }
        write_file(big / "big.txt", data);
        ForeignCreateOptions o;
        o.format = {ForeignFormat::xz, {}};
        o.tier = "fastest";
        o.threads = 4;
        const auto xz = work / "blocks.xz";
        const auto made = create_foreign_archive(std::vector<fs::path>{big / "big.txt"}, xz, o);
        check(made.has_value(), "blocks.xz: written with four threads");
        ForeignExtractOptions little;
        little.limits.max_decoder_memory_bytes = std::uint64_t{24} << 20;
        const auto target = fresh_target();
        const auto r = extract_foreign_archive(xz, target, little);
        if (!r) {
            std::cerr << "  " << r.error().message << '\n';
        }
        // A single stream is named from the archive: blocks.xz holds "blocks".
        check(r && read_file(target / "blocks") == data, "blocks.xz: extracts under 24 MiB total");
    }

#ifdef _WIN32
    // The mark of the web: copied from the archive to every file, unless asked not to.
    const auto zoned = work / "zoned.zip";
    fs::copy_file(fixtures / "tree.zip", zoned);
    const std::string mark = "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=https://example.test/\r\n";
    const auto stream = [](const fs::path &p) {
        return fs::path{p.native() + L":Zone.Identifier"};
    };
    {
        std::ofstream out(stream(zoned), std::ios::binary);
        out << mark;
    }
    if (read_file(stream(zoned)) != mark) {
        std::cout << "note: no alternate data streams in the work directory; zone test skipped\n";
    } else {
        const auto target = fresh_target();
        const auto r = extract_foreign_archive(zoned, target, {});
        if (!r) {
            std::cerr << "  " << r.error().message << '\n';
        }
        check(r && r->zone_identifier, "zoned.zip: reports the mark passed on");
        for (const auto *file : {"a.txt", "dir/\xE5\xAD\x90.txt", "\xC3\xA9.txt"}) {
            check(read_file(stream(target / from_u8(file))) == mark,
                  std::string{"zoned.zip: "} + file + " carries the archive's mark");
        }
        check(!fs::exists(stream(target / "dir")), "zoned.zip: directories get no mark");
        ForeignExtractOptions off;
        off.propagate_zone_identifier = false;
        const auto plain = fresh_target();
        const auto p = extract_foreign_archive(zoned, plain, off);
        check(p && !p->zone_identifier && !fs::exists(stream(plain / "a.txt")),
              "zoned.zip: no mark when turned off");
    }
    {
        const auto target = fresh_target();
        const auto r = extract("tree.zip", target);
        check(r && !r->zone_identifier && !fs::exists(stream(target / "a.txt")),
              "an unmarked archive gives no mark");
    }
#endif
    check(no_temporaries(), "no temporaries after the metadata cases");
}

// Tar names in a legacy code page (FMT-004): read from the tar itself, where all the names are
// known at once, and from a .tar.gz, where they come one by one; the same result both ways.
void legacy_tar_tests() {
    struct Case {
        ForeignNameEncoding encoding;
        std::vector<std::pair<std::string, std::string>> names; // as stored, in UTF-8
    };
    const Case cases[] = {
        {ForeignNameEncoding::cp437,
         {{"Gr\x94\xE1"
           "e.txt",
           "Gr\xC3\xB6\xC3\x9F"
           "e.txt"}}}, // Größe.txt
        {ForeignNameEncoding::cp437,
         {{"K\x94ln/Fran\x87"
           "ais.txt",
           "K\xC3\xB6ln/Fran\xC3\xA7"
           "ais.txt"},
          {"r\x82sum\x82.txt", "r\xC3\xA9sum\xC3\xA9.txt"}}}, // Köln/Français.txt résumé.txt
        {ForeignNameEncoding::cp437,
         {{"cr\x82\x82"
           "e.txt",
           "cr\xC3\xA9\xC3\xA9"
           "e.txt"},
          {"\x82t\x82.txt", "\xC3\xA9t\xC3\xA9.txt"}}}, // créée.txt été.txt
        {ForeignNameEncoding::cp437,
         {{"\x9A"
           "berblick.txt",
           "\xC3\x9C"
           "berblick.txt"},
          {"ni\xA4o.txt", "ni\xC3\xB1o.txt"}}}, // Überblick.txt niño.txt
        {ForeignNameEncoding::cp437,
         {{"Lettre \x85 \x90lise.txt", "Lettre \xC3\xA0 \xC3\x89lise.txt"}}}, // Lettre à Élise.txt
        {ForeignNameEncoding::shift_jis,
         {{"\x83"
           "e\x83X\x83g.txt",
           "\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88.txt"}}}, // テスト.txt
        {ForeignNameEncoding::shift_jis,
         {{"report_\x83"
           "e\x83X\x83g.txt",
           "report_\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88.txt"}}},                // report_テスト.txt
        {ForeignNameEncoding::shift_jis, {{"\x95\\.txt", "\xE8\xA1\xA8.txt"}}}, // 表.txt
        {ForeignNameEncoding::shift_jis,
         {{"\x91\xE6"
           "1\x98"
           "b.txt",
           "\xE7\xAC\xAC"
           "1\xE8\xA9\xB1.txt"},
          {"\x83\\.txt", "\xE3\x82\xBD.txt"}}},                           // 第1話.txt ソ.txt
        {ForeignNameEncoding::big5, {{"\xA4j.txt", "\xE5\xA4\xA7.txt"}}}, // 大.txt
        {ForeignNameEncoding::big5,
         {{"\xC1"
           "c\xC5\xE9\xA4\xA4\xA4\xE5\xBB\xA1\xA9\xFA.txt",
           "\xE7\xB9\x81\xE9\xAB\x94\xE4\xB8\xAD\xE6\x96\x87\xE8\xAA\xAA\xE6\x98\x8E.txt"},
          {"\xA4p/a.txt", "\xE5\xB0\x8F/a.txt"}}}, // 繁體中文說明.txt 小/a.txt
        {ForeignNameEncoding::gbk,
         {{"\xC4\xA7/\xCB\xB5\xC3\xF7\xCE\xC4\xBC\xFE.txt",
           "\xE9\xAD\x94/\xE8\xAF\xB4\xE6\x98\x8E\xE6\x96\x87\xE4\xBB\xB6.txt"},
          {"\xC4\xA7.txt", "\xE9\xAD\x94.txt"}}}, // 魔/说明文件.txt 魔.txt
        {ForeignNameEncoding::gbk,
         {{"v2\xB0\xE6\xB1\xBE.txt", "v2\xE7\x89\x88\xE6\x9C\xAC.txt"}}}, // v2版本.txt
        {ForeignNameEncoding::euc_kr,
         {{"\xC7\xD1\xB1\xB9\xBE\xEE \xB9\xAE\xBC\xAD.txt",
           "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4 \xEB\xAC\xB8\xEC\x84\x9C.txt"}}}, // 한국어
                                                                                   // 문서.txt
        // One short CJK name whose bytes also look like letters of code page 437.
        {ForeignNameEncoding::big5,
         {{"\xA4jabc.txt", "\xE5\xA4\xA7"
                           "abc.txt"}}},                                              // 大abc.txt
        {ForeignNameEncoding::shift_jis, {{"abc\x95\\.txt", "abc\xE8\xA1\xA8.txt"}}}, // abc表.txt
        {ForeignNameEncoding::shift_jis,
         {{"\x82\xA0"
           "abc.txt",
           "\xE3\x81\x82"
           "abc.txt"}}}, // あabc.txt
        {ForeignNameEncoding::utf8,
         {{"na\xC3\xAFve-\xE4\xB8\xAD\xE6\x96\x87.txt",
           "na\xC3\xAFve-\xE4\xB8\xAD\xE6\x96\x87.txt"}}}, // naïve-中文.txt
    };
    const auto gzipped = [](const std::string &tar) {
        const auto file = work / ("legacy-" + std::to_string(++counter) + ".tar");
        write_file(file, tar);
        auto gz = file;
        gz += ".gz";
        ForeignCreateOptions o;
        o.format = ForeignLayers{ForeignFormat::gzip, std::nullopt};
        check(create_foreign_archive(std::vector<fs::path>{file}, gz, o).has_value(), "gzip a tar");
        return std::pair{file, gz};
    };
    for (const auto &c : cases) {
        const auto label = std::string{foreign_name_encoding_label(c.encoding)} + " tar, " +
                           c.names.front().second;
        std::vector<std::tuple<std::string, unsigned, std::string>> files;
        // An ASCII name first: a stream has written it before the first legacy name shows up.
        files.emplace_back("first.txt", 0644U, "first");
        std::vector<std::string> expected{"first.txt"};
        for (const auto &[stored, shown] : c.names) {
            files.emplace_back(stored, 0644U, shown);
            expected.push_back(shown);
        }
        // UTF-8 is what tar names are: nothing to report then.
        const auto reported = c.encoding == ForeignNameEncoding::utf8
                                  ? std::optional<ForeignNameEncoding>{}
                                  : std::optional{c.encoding};
        const auto [tar, gz] = gzipped(ustar(files));
        for (const auto &archive : {tar, gz}) {
            const auto which = label + (archive == gz ? " (gz)" : "");
            const auto l = list_foreign_archive(archive, ForeignListOptions{});
            std::vector<std::string> listed;
            if (l) {
                for (const auto &e : l->entries) {
                    listed.push_back(e.path);
                }
            }
            check(l && l->legacy_names == reported, which + ": encoding found");
            check(listed == expected, which + ": names listed");
            const auto target = fresh_target();
            const auto r = extract_foreign_archive(archive, target, {});
            check(r && r->legacy_names == reported && r->files == expected.size(),
                  which + ": extracts");
            if (!r) {
                std::cerr << "  " << r.error().message << '\n';
                continue;
            }
            const auto tree = read_tree(target);
            check(std::ranges::all_of(c.names,
                                      [&tree](const auto &n) {
                                          const auto at = tree.find(n.second);
                                          return at != tree.end() && at->second == n.second;
                                      }),
                  which + ": files named as expected");
        }
    }
    // An encoding asked for is used as it is, and one the names do not decode in refuses them.
    const auto [tar, gz] = gzipped(ustar({{"\xB1\xA8\xB8\xE6.txt", 0644U, "x"}})); // 报告 in GBK
    for (const auto &archive : {tar, gz}) {
        ForeignExtractOptions o;
        o.name_encoding = ForeignNameEncoding::cp437;
        const auto target = fresh_target();
        const auto r = extract_foreign_archive(archive, target, o);
        check(
            r && r->legacy_names == ForeignNameEncoding::cp437 &&
                read_tree(target).contains("\xE2\x96\x92\xC2\xBF\xE2\x95\x95\xC2\xB5.txt"), // ▒¿╕µ
            "a tar read in the encoding asked for");
        o.name_encoding = ForeignNameEncoding::utf8;
        const auto refused_target = fresh_target();
        check(failed_with(extract_foreign_archive(archive, refused_target, o),
                          ErrorCode::unsafe_path) &&
                  !fs::exists(refused_target),
              "a GBK tar asked for as UTF-8: refused, nothing written");
    }
    check(no_temporaries(), "no temporaries after the legacy tar cases");
}

// An archive after other data (FMT-003): an image with an archive appended (图种), a
// self-extractor. The image holds decoys: a zip local header, a 7z signature whose start header
// fails its CRC, RAR 5 and RAR 4 signatures without their headers.
void embedded_tests() {
    std::string image{"\xFF\xD8\xFF\xE0\x00\x10JFIF\x00", 11};
    image += repeat("pixels ", 3000);
    image += std::string{"PK\x03\x04", 4} + "not a zip";
    image += std::string{"7z\xBC\xAF\x27\x1C\x00\x04", 8} + std::string(24, '\x11');
    image += std::string{"Rar!\x1A\x07\x01\x00", 8} + std::string(16, '\x22');
    image += std::string{"Rar!\x1A\x07\x00", 7} + "xy\x10";
    image += "\xFF\xD9";
    const fs::path pictures = work / "pictures";
    fs::create_directories(pictures);

    struct Case {
        std::string_view fixture;
        ForeignFormat format;
    };
    for (const auto &c :
         {Case{"tree.zip", ForeignFormat::zip}, Case{"tree.7z", ForeignFormat::seven_zip},
          Case{"tree.rar", ForeignFormat::rar}}) {
        const std::string name{c.fixture};
        const auto picture = pictures / (name + ".jpg");
        write_file(picture, image + read_file(fixtures / c.fixture));
        const auto d = detect_foreign_archive(picture);
        check(d && *d && (*d)->outer == c.format && !(*d)->inner,
              name + " after an image: detected");
        const auto plain = list_foreign_archive(fixtures / c.fixture);
        const auto l = list_foreign_archive(picture);
        check(l && plain && l->archive_offset == image.size() &&
                  l->entries.size() == plain->entries.size(),
              name + " after an image: listed, with its offset");
        check(plain && plain->archive_offset == 0, name + ": no offset on its own");
        const auto target = fresh_target();
        const auto r = extract_foreign_archive(picture, target, {});
        check(r && r->archive_offset == image.size() && read_tree(target) == expected_tree &&
                  std::ranges::any_of(r->warnings,
                                      [](const std::string &w) {
                                          return w.find("starts at byte") != std::string::npos;
                                      }),
              name + " after an image: extracts the tree and says where it started");
        if (!r) {
            std::cerr << "  " << r.error().message << '\n';
        }
        // The 7z and RAR are looked for within max_prefix_bytes; a zip, from its end, always.
        ForeignLimits short_scan;
        short_scan.max_prefix_bytes = image.size() - 1;
        const auto s = list_foreign_archive(picture, short_scan);
        check(c.format == ForeignFormat::zip ? s.has_value()
                                             : failed_with(s, ErrorCode::unsupported_feature),
              name + " after an image: the scan limit holds");
    }

    // A zip made here, appended twice over to different data (the offsets count from the zip).
    {
        const auto source = work / "embedded-source";
        fs::create_directories(source);
        write_file(source / "note.txt", "inside the picture\n");
        const auto zip = work / "embedded.zip";
        ForeignCreateOptions o;
        o.format = ForeignLayers{ForeignFormat::zip, std::nullopt};
        check(
            create_foreign_archive(std::vector<fs::path>{source / "note.txt"}, zip, o).has_value(),
            "zip to embed");
        const auto picture = pictures / "made.png";
        write_file(picture,
                   std::string("\x89PNG\r\n\x1A\n", 8) + repeat("IDAT", 20000) + read_file(zip));
        const auto target = fresh_target();
        const auto r = extract_foreign_archive(picture, target, {});
        check(r && read_file(target / "note.txt") == "inside the picture\n",
              "a zip made here, after a PNG, extracts");
    }

    // Decoys alone are no archive; nor is a 7z inside a SeedArc archive, which is not searched.
    {
        const auto decoys = pictures / "decoys.jpg";
        write_file(decoys, image);
        const auto d = detect_foreign_archive(decoys);
        check(d && !*d, "an image with decoys only: not an archive");
        check(failed_with(list_foreign_archive(decoys), ErrorCode::unsupported_feature),
              "an image with decoys only: listing refused");
        const auto sarc = pictures / "inside.sarc";
        write_file(sarc, std::string{"SEEDARC1"} + image + read_file(fixtures / "tree.7z"));
        const auto s = detect_foreign_archive(sarc);
        check(s && !*s, "a SeedArc archive is not searched for others");
    }

    // A RAR 4 main header after an image is found; what follows it here is no archive.
    {
        const auto old = pictures / "old.jpg";
        // The start of a real RAR 4: the marker, then the main header (type 0x73, 13 bytes).
        write_file(
            old,
            image +
                std::string{"Rar!\x1A\x07\x00\xCF\x90\x73\x00\x00\x0D\x00\x00\x00\x00\x00\x00\x00",
                            20} +
                std::string(64, '\0'));
        const auto d = detect_foreign_archive(old);
        check(d && *d && (*d)->outer == ForeignFormat::rar, "RAR 4 after an image: detected");
        const auto target = fresh_target();
        check(failed_with(extract_foreign_archive(old, target, {}), ErrorCode::malformed_archive) &&
                  !fs::exists(target),
              "RAR 4 after an image: refused, nothing written");
    }
    check(no_temporaries(), "no temporaries after the embedded cases");
}
// ForeignExtractOptions::paths: only what is asked for, from every kind of reader.
Tree part_of(const std::vector<std::string> &paths) {
    Tree t;
    for (const auto &[path, contents] : expected_tree) {
        for (const auto &p : paths) {
            if (path == p || path.starts_with(p + "/")) {
                t[path] = contents;
                for (auto at = path.find('/'); at != std::string::npos;
                     at = path.find('/', at + 1)) {
                    t[path.substr(0, at)] = std::nullopt; // the directories above it
                }
            }
        }
    }
    return t;
}

void selection_tests() {
    const std::string zi = "dir/\xE5\xAD\x90.txt";
    const std::string e_nfc = "\xC3\xA9.txt";
    const std::vector<std::vector<std::string>> selections{
        {"a.txt"}, {zi}, {e_nfc}, {"dir"}, {"dir/sub/empty"}, {"a.txt", "dir", zi}};
    for (const auto *fixture :
         {"tree.tar", "tree.tar.gz", "tree.tar.bz2", "tree.tar.xz", "tree.tar.zst", "tree.zip",
          "tree.7z", "tree.rar", "vol.part1.rar", "store.rar"}) {
        for (const auto &paths : selections) {
            const auto name = std::string{fixture} + " (" + paths.front() + ")";
            ForeignExtractOptions o;
            o.paths = paths;
            std::uint64_t last_done = 0;
            std::uint64_t last_total = 0;
            o.on_progress = [&](const Progress &x) {
                if (x.phase == ProgressPhase::decoding) {
                    last_done = x.done;
                    last_total = x.total;
                }
            };
            const auto target = fresh_target();
            const auto r = extract(fixture, target, o);
            check(r.has_value(), name + ": extracts" + (r ? "" : ": " + r.error().message));
            if (!r) {
                continue;
            }
            const auto want = part_of(paths);
            check(read_tree(target) == want, name + ": only what was asked for");
            const auto files = std::ranges::count_if(
                want, [](const auto &item) { return item.second.has_value(); });
            check(r->files == static_cast<std::uint64_t>(files) &&
                      r->directories == want.size() - static_cast<std::uint64_t>(files),
                  name + ": files and directories counted");
            check(r->skipped.empty(), name + ": links not asked for are not reported");
            check(last_done == last_total, name + ": progress reaches its total");
        }
        // Whatever names nothing refuses the whole request.
        for (const auto &bad : {std::vector<std::string>{"nope"},
                                {"a.txt", "dir/nope"},
                                {"a.tx"},
                                {"a.txt/x"},
                                {""},
                                {"."},
                                {"\xFF"}}) {
            ForeignExtractOptions o;
            o.paths = bad;
            refused(fixture, ErrorCode::invalid_argument, o);
        }
    }
    // As a listing gives the paths, "./" and a decomposed letter included.
    for (const auto *fixture : {"tree.tar.gz", "tree.zip", "tree.7z", "tree.rar"}) {
        const auto l = list_foreign_archive(fixtures / fixture);
        check(l.has_value(), std::string{fixture} + ": lists");
        for (const auto &e : l ? l->entries : std::vector<ForeignEntry>{}) {
            if (e.kind != ForeignEntryKind::file) {
                continue;
            }
            ForeignExtractOptions o;
            o.paths = {e.path};
            const auto r = extract(fixture, fresh_target(), o);
            check(r && r->files == 1 && r->bytes == e.size,
                  std::string{fixture} + ": one listed file: " + e.path);
        }
    }
    // A link that is asked for is reported.
    ForeignExtractOptions link;
    link.paths = {"link"};
    const auto linked = extract("tree.tar.gz", fresh_target(), link);
    check(linked && linked->files == 0 && linked->skipped.size() == 1,
          "a selected link is skipped and listed");
    // One stream, one name.
    ForeignExtractOptions one;
    one.paths = {"single.txt"};
    check(extract("single.txt.gz", fresh_target(), one).has_value(), "single.txt.gz by its name");
    one.paths = {"other.txt"};
    refused("single.txt.gz", ErrorCode::invalid_argument, one);
    // The output limit counts what is written, not what is decoded on the way.
    for (const auto *fixture : {"tree.7z", "tree.rar", "tree.tar.xz"}) {
        ForeignExtractOptions o;
        o.paths = {"a.txt", e_nfc};
        o.limits.max_output_bytes = 15;
        check(extract(fixture, fresh_target(), o).has_value(),
              std::string{fixture} + ": 15 bytes fit a limit of 15");
        o.limits.max_output_bytes = 14;
        refused(fixture, ErrorCode::resource_limit, o);
    }
    // Names in a legacy encoding, as they are listed.
    ForeignExtractOptions legacy;
    legacy.paths = {"\xE6\x8A\xA5\xE5\x91\x8A.txt"}; // 报告.txt
    const auto target = fresh_target();
    check(extract("gbk.zip", target, legacy).has_value() && read_tree(target).size() == 1,
          "gbk.zip: one file by its decoded name");
    // An encrypted file still needs the password.
    ForeignExtractOptions secret;
    const auto locked = list_foreign_archive(fixtures / "enc-aes.zip");
    check(locked && !locked->entries.empty(), "enc-aes.zip lists");
    if (locked && !locked->entries.empty()) {
        secret.paths = {locked->entries.front().path};
        const auto r = extract("enc-aes.zip", fresh_target(), secret);
        check(!r && r.error().message == foreign_password_needed,
              "enc-aes.zip: a selected file asks for the password");
        secret.password = "pw";
        check(extract("enc-aes.zip", fresh_target(), secret).has_value(),
              "enc-aes.zip: a selected file with the password");
    }
    // A bad name refuses the archive only when it is asked for.
    for (const auto *fixture : {"dotdot.tar", "dotdot.rar"}) {
        const auto l = list_foreign_archive(fixtures / fixture);
        check(l && !l->entries.empty(), std::string{fixture} + ": lists");
        for (const auto &e : l ? l->entries : std::vector<ForeignEntry>{}) {
            ForeignExtractOptions o;
            o.paths = {e.path};
            if (e.path.find("..") != std::string::npos) {
                refused(fixture, ErrorCode::unsafe_path, o);
            } else {
                check(extract(fixture, fresh_target(), o).has_value(),
                      std::string{fixture} + ": a good name next to a bad one");
            }
        }
    }
    // Two entries of one name are both asked for: refused as in the whole archive.
    const auto dup = list_foreign_archive(fixtures / "dup.zip");
    check(dup && !dup->entries.empty(), "dup.zip lists");
    if (dup && !dup->entries.empty()) {
        ForeignExtractOptions o;
        o.paths = {dup->entries.front().path};
        check(!extract("dup.zip", fresh_target(), o), "dup.zip: refused");
    }
    check(no_temporaries(), "no temporaries after the selection cases");
}

// ForeignEntry::decode_bytes.
void decode_bytes_tests() {
    const auto cost = [](std::string_view fixture) {
        std::map<std::string, std::uint64_t> out;
        const auto l = list_foreign_archive(fixtures / fixture);
        check(l.has_value(), std::string{fixture} + ": lists");
        for (const auto &e : l ? l->entries : std::vector<ForeignEntry>{}) {
            check(e.kind == ForeignEntryKind::file || e.decode_bytes == 0,
                  std::string{fixture} + ": only files are decoded");
            check(e.kind != ForeignEntryKind::file || e.decode_bytes >= e.size,
                  std::string{fixture} + ": at least the file itself");
            if (e.kind == ForeignEntryKind::file) {
                out[std::to_string(*e.size)] = e.decode_bytes; // 6, 9 and 4000 bytes
            }
        }
        return out;
    };
    const std::map<std::string, std::uint64_t> own{{"6", 6}, {"9", 9}, {"4000", 4000}};
    check(cost("tree.zip") == own && cost("tree.tar") == own && cost("store.rar") == own,
          "decode_bytes: each file by itself");
    check(cost("tree.tar.gz") ==
              std::map<std::string, std::uint64_t>{{"6", 4015}, {"9", 4015}, {"4000", 4015}},
          "decode_bytes: a compressed tar whole");
    for (const auto *fixture : {"tree.7z", "tree.rar"}) { // solid: the last needs all of it
        std::uint64_t most = 0;
        for (const auto &[size, bytes] : cost(fixture)) {
            most = std::max(most, bytes);
        }
        check(most == 4015, std::string{fixture} + ": decode_bytes: a solid block adds up");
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
        selection_tests();
        decode_bytes_tests();
        legacy_name_tests();
        decoder_memory_tests();
        sevenzip_header_memory_tests();
        progress_tests();
        refusal_tests();
        password_tests();
        rar_tests();
        rar4_tests();
        create_tests();
        create_progress_tests();
        encryption_tests();
        metadata_tests();
        embedded_tests();
        legacy_tar_tests();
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
