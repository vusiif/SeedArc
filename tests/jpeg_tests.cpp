// SPDX-License-Identifier: GPL-3.0-or-later
// The photo codec (ADR-0038): round trips, what is stored as it is, the memory rules at their
// limits, the patches of third_party/brunsli at every buffer size, and damaged streams. In memory
// only, under a hard memory limit. Usage: seedarc_jpeg_tests <fixtures directory>
// [<directory for the seeds of fuzz/jpeg_fuzz.cpp>]
#include "codec/jpeg.hpp"
#include "memory_cap.hpp"
#include "seedarc/crc32c.hpp"

#include <brunsli/brunsli_encode.h>
#include <brunsli/jpeg_data_reader.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using seedarc::ErrorCode;
using namespace seedarc::experimental;

namespace {
int failures = 0;

void check(bool condition, const std::string &what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

using Bytes = std::vector<std::byte>;

Bytes read(const std::filesystem::path &path) {
    std::ifstream f(path, std::ios::binary);
    const std::string s{std::istreambuf_iterator<char>(f), {}};
    const auto *p = reinterpret_cast<const std::byte *>(s.data());
    return {p, p + s.size()};
}

struct Expected {
    std::uint32_t blocks; // 0: stored as it is
    std::size_t size;
    std::uint32_t crc; // of the stream: the same with every compiler and on every system
};
const std::map<std::string, Expected> expected{
#include "jpeg/expected.inc"
};

codec::JpegStream stream_of(const Bytes &file) {
    auto r = codec::compress_jpeg(file);
    if (!r || !*r) {
        throw std::runtime_error("a fixture did not compress");
    }
    return std::move(**r);
}

bool refused(const Bytes &stream, std::size_t raw, std::uint32_t blocks) {
    Bytes out(raw);
    const auto r = codec::decompress_jpeg(stream, out, blocks);
    return !r && r.error().code == ErrorCode::integrity_error;
}

void test_round_trips(const std::map<std::string, Bytes> &files) {
    check(files.size() == expected.size(), "every fixture has its values");
    for (const auto &[name, file] : files) {
        int asked = 0;
        const auto r = codec::compress_jpeg(file, {}, [&](std::uint64_t) { ++asked; });
        if (!r) {
            check(false, name + ": " + r.error().message);
            continue;
        }
        const Expected got = *r ? Expected{(*r)->blocks, (*r)->bytes.size(), crc32c((*r)->bytes)}
                                : Expected{0, 0, 0};
        const auto want = expected.find(name);
        if (want == expected.end() || got.blocks != want->second.blocks ||
            got.size != want->second.size || got.crc != want->second.crc) {
            check(false, name + " gives other bytes");
            std::cerr << "    {\"" << name << "\", {" << got.blocks << ", " << got.size << ", "
                      << got.crc << "U}},\n";
        }
        if (*r) {
            check(asked == 1, name + ": the memory is told once");
            Bytes out(file.size());
            check(codec::decompress_jpeg((*r)->bytes, out, (*r)->blocks).has_value() && out == file,
                  name + " is restored");
        }
    }
    check(codec::compress_jpeg({}).value() == std::nullopt, "an empty file is stored as it is");
}

void test_limits(const Bytes &file) {
    std::uint64_t encode = 0;
    const auto all = codec::compress_jpeg(file, {}, [&](std::uint64_t m) { encode = m; });
    check(all && *all, "the photo compresses");
    if (!all || !*all) {
        return;
    }
    const auto &s = **all;
    const auto decode = codec::jpeg_decoder_memory(file.size(), s.bytes.size(), s.blocks);
    check(decode == s.bytes.size() + 2 * file.size() + 131ULL * s.blocks + (16ULL << 20),
          "the decoder's memory");
    const codec::JpegLimits exact{decode, encode};
    const auto at = codec::compress_jpeg(file, exact);
    check(at && *at && (**at).bytes == s.bytes, "both limits exactly reached");
    const auto over_decode = codec::compress_jpeg(file, {decode - 1, encode});
    check(over_decode && !*over_decode, "one byte over the decoder's limit is stored as it is");
    const auto over_encode = codec::compress_jpeg(file, {decode, encode - 1});
    check(over_encode && !*over_encode, "one byte over the encoder's limit is stored as it is");
    const auto before = codec::jpeg_decoder_memory(file.size(), 0, s.blocks);
    bool told = false;
    const auto early =
        codec::compress_jpeg(file, {before - 1, encode}, [&](std::uint64_t) { told = true; });
    check(early && !*early && !told, "too large by its dimensions alone");
    Bytes out(file.size());
    check(codec::decompress_jpeg(s.bytes, out, s.blocks, exact).has_value(), "read at the limit");
    check(!codec::decompress_jpeg(s.bytes, out, s.blocks, {decode - 1, encode}),
          "read over the limit");
    // The rule itself (ADR-0038 section 5): enough words, one below, and grown.
    const auto fixed = 3ULL * 1000 + 131ULL * 10 + (16ULL << 20);
    check(codec::jpeg_encoder_memory(1000, 10, 4326, 100) == fixed + 8 * (4326 + 30 + 128),
          "words that are enough");
    check(codec::jpeg_encoder_memory(1000, 10, 4325, 100) == fixed + 8 * (9517 + 30 + 128),
          "words that grow");
}

// third_party/brunsli/patches/0001: a buffer of any size gives a stream that restores the file, or
// a failure; upstream aborted, or claimed success without the data.
void test_buffers(const std::string &name, const Bytes &file) {
    brunsli::JPEGData jpg;
    const auto *in = reinterpret_cast<const std::uint8_t *>(file.data());
    if (!brunsli::ReadJpeg(in, file.size(), brunsli::JPEG_READ_ALL, &jpg)) {
        check(false, name + " is read");
        return;
    }
    const auto s = stream_of(file);
    std::vector<std::size_t> sizes;
    for (std::size_t n = 0; n < 400; ++n) {
        sizes.push_back(n);
    }
    for (std::size_t n = 400; n < s.bytes.size() + 600; n += 37) {
        sizes.push_back(n);
    }
    for (std::size_t n = s.bytes.size() - 40; n < s.bytes.size() + 40; ++n) {
        sizes.push_back(n);
    }
    std::size_t good = 0, bad = 0;
    for (const auto n : sizes) {
        Bytes out(n + 64, std::byte{0xa5}); // a border the library must not touch
        auto size = n;
        const bool ok =
            brunsli::BrunsliEncodeJpeg(jpg, reinterpret_cast<std::uint8_t *>(out.data()), &size);
        check(std::ranges::all_of(out.begin() + static_cast<std::ptrdiff_t>(n), out.end(),
                                  [](std::byte b) { return b == std::byte{0xa5}; }),
              name + ": nothing written past a buffer of " + std::to_string(n));
        if (!ok) {
            ++bad;
            continue;
        }
        ++good;
        Bytes back(file.size());
        check(size <= n && codec::decompress_jpeg(std::span{out}.first(size), back, s.blocks) &&
                  back == file,
              name + ": success with a buffer of " + std::to_string(n) + " restores the file");
    }
    check(good > 0 && bad > 400, name + ": both outcomes were seen");
}

void test_damage(const std::string &name, const Bytes &file) {
    const auto s = stream_of(file);
    const auto raw = file.size();
    check(refused(s.bytes, raw, s.blocks + 1) && refused(s.bytes, raw, s.blocks - 1) &&
              refused(s.bytes, raw, 0),
          name + ": another block count");
    check(refused(s.bytes, raw + 1, s.blocks) && refused(s.bytes, raw - 1, s.blocks),
          name + ": another file size");
    auto longer = s.bytes;
    longer.push_back(std::byte{0});
    check(refused(longer, raw, s.blocks), name + ": a byte after the stream");
    for (std::size_t n = 0; n < s.bytes.size(); n += 1 + s.bytes.size() / 300) {
        check(refused({s.bytes.begin(), s.bytes.begin() + static_cast<std::ptrdiff_t>(n)}, raw,
                      s.blocks),
              name + ": cut at " + std::to_string(n));
    }
    // The header: signature (6), its marker and size, then marker and value four times.
    const auto version = static_cast<std::size_t>(
        std::ranges::find(s.bytes.begin() + 8, s.bytes.end(), std::byte{0x18}) - s.bytes.begin());
    for (const unsigned v : {0U, 1U, 3U, 4U, 6U}) {
        auto other = s.bytes;
        other[version + 1] = (other[version + 1] & std::byte{3}) | static_cast<std::byte>(v << 2);
        check(refused(other, raw, s.blocks), name + ": version " + std::to_string(v));
    }
    // Any byte changed: refused or restored to something of the same size, but never more.
    for (std::size_t at = 0; at < s.bytes.size(); at += 1 + s.bytes.size() / 1500) {
        for (const unsigned flip : {0x01U, 0x80U, 0xffU}) {
            auto other = s.bytes;
            other[at] ^= static_cast<std::byte>(flip);
            Bytes out(raw);
            const auto r = codec::decompress_jpeg(other, out, s.blocks);
            check(r || r.error().code == ErrorCode::integrity_error,
                  name + ": a changed byte at " + std::to_string(at));
        }
    }
}

// The JPEG kept as it is inside a stream (the library's fallback) is refused.
void test_bypass(const Bytes &file) {
    Bytes out(brunsli::GetBrunsliBypassSize(file.size()));
    auto size = out.size();
    check(brunsli::BrunsliEncodeJpegBypass(reinterpret_cast<const std::uint8_t *>(file.data()),
                                           file.size(),
                                           reinterpret_cast<std::uint8_t *>(out.data()), &size),
          "a bypass stream is written");
    out.resize(size);
    check(refused(out, file.size(), stream_of(file).blocks), "a bypass stream is refused");
}

// A structure section larger than allowed, and one with no end of its markers.
void test_structure(const Bytes &file) {
    const auto s = stream_of(file);
    const auto header = 8 + std::to_integer<std::size_t>(s.bytes[7]);
    check(s.bytes[header] == std::byte{0x22}, "the structure follows the header");
    for (const std::size_t size : {std::size_t{12000}, codec::max_jpeg_structure + 1}) {
        Bytes other(s.bytes.begin(), s.bytes.begin() + static_cast<std::ptrdiff_t>(header) + 1);
        for (auto left = size;; left >>= 7) {
            other.push_back(static_cast<std::byte>((left & 0x7f) | (left > 0x7f ? 0x80 : 0)));
            if (left <= 0x7f) {
                break;
            }
        }
        other.insert(other.end(), size, std::byte{0});
        check(refused(other, file.size(), s.blocks), "a structure of " + std::to_string(size));
    }
}

void write_seeds(const std::map<std::string, Bytes> &files, const std::filesystem::path &to) {
    std::filesystem::create_directories(to);
    const auto write = [&](const std::string &name, const Bytes &head, const Bytes &body) {
        std::ofstream out(to / name, std::ios::binary);
        out.write(reinterpret_cast<const char *>(head.data()),
                  static_cast<std::streamsize>(head.size()));
        out.write(reinterpret_cast<const char *>(body.data()),
                  static_cast<std::streamsize>(body.size()));
    };
    for (const auto &[name, file] : files) {
        write(name + ".file", {std::byte{1}}, file);
        if (const auto r = codec::compress_jpeg(file); r && *r) {
            Bytes head(8, std::byte{0});
            for (std::size_t i = 0; i < 3; ++i) {
                head[1 + i] = static_cast<std::byte>(file.size() >> (8 * i) & 0xff);
            }
            for (std::size_t i = 0; i < 4; ++i) {
                head[4 + i] = static_cast<std::byte>((*r)->blocks >> (8 * i) & 0xff);
            }
            write(name + ".stream", head, (*r)->bytes);
        }
    }
}

int run(int argc, char **argv) {
    if (argc != 2 && argc != 3) {
        std::cerr << "usage: seedarc_jpeg_tests <fixtures directory> [<seeds directory>]\n";
        return 2;
    }
    check(cap_memory(std::uint64_t{1} << 30), "the memory limit is in place");
    std::map<std::string, Bytes> files;
    for (const auto &e : std::filesystem::directory_iterator(argv[1])) {
        files[e.path().filename().string()] = read(e.path());
    }
    if (argc == 3) { // not a test
        write_seeds(files, argv[2]);
        return 0;
    }
    test_round_trips(files);
    test_limits(files.at("baseline-420.jpg"));
    test_limits(files.at("metadata.jpg"));
    for (const auto *name : {"baseline-420.jpg", "progressive.jpg", "metadata.jpg", "gray.jpg"}) {
        test_buffers(name, files.at(name));
        test_damage(name, files.at(name));
    }
    test_bypass(files.at("baseline-444.jpg"));
    test_structure(files.at("baseline-420.jpg"));
    return failures == 0 ? 0 : 1;
}
} // namespace

int main(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception &e) {
        std::cerr << "unexpected exception: " << e.what() << '\n';
        return 3;
    }
}
