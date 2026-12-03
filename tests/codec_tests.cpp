// SPDX-License-Identifier: GPL-3.0-or-later
// Codec boundary tests: hostile and truncated streams, parameters, size mismatches, library
// versions. In memory only, every platform. (The M3 archive half was removed with the M3
// container on 2026-12-02; docs/core-port-plan.md 9.1.)
#include "codec/codec.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <expected>
#include <initializer_list>
#include <iostream>
#include <span>
#include <string>
#include <utility>
#include <vector>

using seedarc::ErrorCode;
using namespace seedarc::experimental;

namespace {
int failures = 0;

void check(bool condition, const std::string &description) {
    if (!condition) {
        std::cerr << "FAIL: " << description << '\n';
        ++failures;
    }
}

template <class T>
void check_code(const std::expected<T, seedarc::Error> &result, ErrorCode code,
                const std::string &description) {
    const bool matches = !result && result.error().code == code;
    if (!matches) {
        std::cerr << "FAIL: " << description << " (got "
                  << (result ? std::string{"success"} : result.error().message) << ")\n";
        ++failures;
    }
}

// Deterministic test data (SplitMix64); `alphabet` < 256 makes it compressible.
std::vector<std::byte> make_data(std::size_t size, std::uint64_t seed, unsigned alphabet = 256) {
    std::vector<std::byte> bytes(size);
    for (auto &value : bytes) {
        seed += 0x9e3779b97f4a7c15ULL;
        auto z = seed;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        z ^= z >> 31;
        value = static_cast<std::byte>(z % alphabet);
    }
    return bytes;
}

std::vector<std::byte> text_data(std::size_t size) {
    constexpr std::string_view line = "SeedArc compresses fixed chunks; every block is checked.\n";
    std::vector<std::byte> bytes(size);
    for (std::size_t i = 0; i < size; ++i) {
        bytes[i] = static_cast<std::byte>(line[i % line.size()]);
    }
    return bytes;
}

// --- the codec boundary ------------------------------------------------------------------------

std::vector<std::byte> encoded(std::uint32_t id, std::uint32_t config,
                               std::span<const std::byte> input) {
    auto encoder = codec::Encoder::create(id, config);
    if (!encoder) {
        return {};
    }
    std::vector<std::byte> output(input.size() - 1);
    const auto size = encoder->encode(input, output);
    output.resize(size ? *size : 0);
    return output;
}

std::vector<std::byte> bytes_of(std::initializer_list<unsigned> values) {
    std::vector<std::byte> bytes;
    for (const auto value : values) {
        bytes.push_back(static_cast<std::byte>(value));
    }
    return bytes;
}

void codec_boundary_tests() {
    check(codec::library_versions().find("zstd 1.5.7") != std::string::npos &&
              codec::library_versions().find("liblzma 5.8.4") != std::string::npos,
          "linked library versions match the vcpkg manifest");
    for (const auto &[id, config] : std::array<std::pair<std::uint32_t, std::uint32_t>, 6>{
             {{0, 0}, {1, 0}, {1, 20}, {2, 10}, {3, 0}, {0, 1}}}) {
        check_code(codec::Encoder::create(id, config), ErrorCode::invalid_argument,
                   "encoder rejects codec " + std::to_string(id) + " config " +
                       std::to_string(config));
    }
    const auto input = text_data(100'000);
    codec::Decoder decoder;
    for (const auto &[id, config, name] :
         std::array<std::tuple<std::uint32_t, std::uint32_t, std::string_view>, 4>{
             {{codec::zstd_id, 1, "zstd 1"},
              {codec::zstd_id, 19, "zstd 19"},
              {codec::lzma2_id, 0, "lzma2 0"},
              {codec::lzma2_id, 9, "lzma2 9"}}}) {
        const std::string label{name};
        const auto packed = encoded(id, config, input);
        check(!packed.empty() && packed.size() < input.size() / 10, label + ": compresses text");
        std::vector<std::byte> output(input.size());
        check(decoder.decode(id, packed, output).has_value() && output == input,
              label + ": decodes exactly");
        check(packed == encoded(id, config, input), label + ": encoding is deterministic");

        // Truncation, trailing bytes and output size mismatches all fail as corrupt data.
        auto truncated = packed;
        truncated.pop_back();
        check_code(decoder.decode(id, truncated, output), ErrorCode::integrity_error,
                   label + ": truncated stream rejected");
        auto trailing = packed;
        trailing.push_back(std::byte{0});
        check_code(decoder.decode(id, trailing, output), ErrorCode::integrity_error,
                   label + ": trailing byte rejected");
        std::vector<std::byte> shorter(input.size() - 1);
        check_code(decoder.decode(id, packed, shorter), ErrorCode::integrity_error,
                   label + ": output shorter than the stream rejected");
        std::vector<std::byte> longer(input.size() + 1);
        check_code(decoder.decode(id, packed, longer), ErrorCode::integrity_error,
                   label + ": output longer than the stream rejected");
        check_code(decoder.decode(id, {}, output), ErrorCode::integrity_error,
                   label + ": empty input rejected");
        auto flipped = packed;
        flipped[flipped.size() / 2] ^= std::byte{0x5a};
        const auto damaged = decoder.decode(id, flipped, output);
        // A flipped byte may still decode to the right length; the block CRC32C then catches it.
        check(damaged ? output != input : damaged.error().code == ErrorCode::integrity_error,
              label + ": damaged stream fails or decodes to different bytes");
    }
    // Incompressible input never yields a "compressed" form that is not smaller.
    const auto noise = make_data(4096, 7);
    for (const auto id : {codec::zstd_id, codec::lzma2_id}) {
        check(encoded(id, id == codec::zstd_id ? 3 : 6, noise).empty(),
              "codec " + std::to_string(id) + ": random data reports not smaller");
    }
    auto encoder = codec::Encoder::create(codec::zstd_id, 3);
    std::vector<std::byte> none;
    const auto empty_capacity =
        encoder ? encoder->encode(input, none) : std::expected<std::size_t, seedarc::Error>{1};
    check(empty_capacity && *empty_capacity == 0, "zero output capacity reports not smaller");
    std::vector<std::byte> same(input.size());
    check_code(encoder->encode(input, same), ErrorCode::invalid_argument,
               "output capacity must be smaller than the input");

    // Hand-made Zstandard frames (RFC 8878): magic, frame header, one raw block of 300 bytes.
    const auto raw_block = [](std::vector<std::byte> frame) {
        constexpr auto header = (300U << 3) | 1U; // last block, raw, 300 bytes
        for (const auto b : bytes_of({header & 0xffU, (header >> 8) & 0xffU, header >> 16})) {
            frame.push_back(b);
        }
        frame.resize(frame.size() + 300, std::byte{'x'});
        return frame;
    };
    std::vector<std::byte> output(300);
    // Single segment, 2-byte content size 300 (stored as 300 - 256): valid.
    const auto valid = raw_block(bytes_of({0x28, 0xb5, 0x2f, 0xfd, 0x60, 44, 0}));
    check(decoder.decode(codec::zstd_id, valid, output).has_value() &&
              std::ranges::all_of(output, [](std::byte b) { return b == std::byte{'x'}; }),
          "hand-made zstd frame decodes");
    // No content size: rejected even though the data itself is fine.
    check_code(
        decoder.decode(codec::zstd_id, raw_block(bytes_of({0x28, 0xb5, 0x2f, 0xfd, 0, 0})), output),
        ErrorCode::integrity_error, "zstd frame without a content size rejected");
    // Declared window of 1 GiB for a 300-byte block: refused before decoding.
    check_code(decoder.decode(codec::zstd_id,
                              raw_block(bytes_of({0x28, 0xb5, 0x2f, 0xfd, 0x40, 0xa0, 44, 0})),
                              output),
               ErrorCode::resource_limit, "zstd window larger than the block rejected");
    // Two frames back to back.
    auto twice = valid;
    twice.insert(twice.end(), valid.begin(), valid.end());
    std::vector<std::byte> double_output(600);
    check_code(decoder.decode(codec::zstd_id, twice, double_output), ErrorCode::integrity_error,
               "two concatenated zstd frames rejected");
    // A skippable frame carries no content.
    auto skippable = bytes_of({0x50, 0x2a, 0x4d, 0x18, 4, 0, 0, 0, 1, 2, 3, 4});
    check_code(decoder.decode(codec::zstd_id, skippable, output), ErrorCode::integrity_error,
               "zstd skippable frame rejected");
    // Raw LZMA2: one uncompressed chunk (0x01, size - 1 big-endian) without the end marker.
    auto lzma = bytes_of({0x01, 0x01, 0x2b});
    lzma.resize(lzma.size() + 300, std::byte{'y'});
    check_code(decoder.decode(codec::lzma2_id, lzma, output), ErrorCode::integrity_error,
               "LZMA2 stream without end marker rejected");
    lzma.push_back(std::byte{0});
    check(decoder.decode(codec::lzma2_id, lzma, output).has_value(),
          "LZMA2 stream with end marker decodes");
    check_code(decoder.decode(9, valid, output), ErrorCode::unsupported_feature,
               "unknown codec id rejected by the decoder");
}

} // namespace

int main() {
    try {
        codec_boundary_tests();
    } catch (const std::exception &error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        ++failures;
    }
    std::cout << (failures == 0 ? "all codec boundary checks passed" : "codec boundary checks failed")
              << '\n';
    return failures == 0 ? 0 : 1;
}
