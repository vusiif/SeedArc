// SPDX-License-Identifier: GPL-3.0-or-later
// Codec boundary tests: hostile and truncated streams, parameters, size mismatches, library
// versions. In memory only, every platform. (The M3 archive half was removed with the M3
// container on 2026-12-02; docs/core-port-plan.md 9.1.)
#include "codec/codec.hpp"
#include "codec/lzma_sdk.hpp"
#include "codec/reed_solomon.hpp"
#include "codec/solid.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <expected>
#include <initializer_list>
#include <iostream>
#include <span>
#include <stop_token>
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

// --- solid frames (solid.hpp, lzma_sdk.hpp) ---------------------------------------------------

void solid_frame_tests() {
    // Zstandard solid frames (DEV-017): round trip; a repeat 200 KiB back is found (beyond one
    // 64 KiB block, inside the window); damaged, truncated and mismatched frames rejected.
    {
        std::vector<std::byte> unit(200 * 1024);
        std::uint64_t x = 12345;
        for (auto &b : unit) {
            x = x * 6364136223846793005ULL + 1442695040888963407ULL;
            b = static_cast<std::byte>(x >> 56);
        }
        std::vector<std::byte> twice = unit;
        twice.insert(twice.end(), unit.begin(), unit.end());
        const auto solid = codec::compress_solid(twice, 9);
        check(solid.has_value(), "solid frame encodes");
        check(solid->size() < unit.size() + unit.size() / 10,
              "solid frame finds a repeat 200 KiB back");
        std::vector<std::byte> back(twice.size());
        check(codec::decompress_solid(*solid, back).has_value() && back == twice,
              "solid frame round trips");
        std::vector<std::byte> wrong(twice.size() - 1);
        check_code(codec::decompress_solid(*solid, wrong), ErrorCode::integrity_error,
                   "solid content size mismatch rejected");
        check_code(codec::decompress_solid(std::span{*solid}.first(solid->size() - 1), back),
                   ErrorCode::integrity_error, "truncated solid frame rejected");
        auto damaged = *solid;
        damaged[damaged.size() / 2] ^= std::byte{0x40};
        const auto damaged_result = codec::decompress_solid(damaged, back);
        check(damaged_result ? back != twice
                             : damaged_result.error().code == ErrorCode::integrity_error,
              "damaged solid frame does not restore silently");
        auto extra = *solid;
        extra.push_back(std::byte{0});
        check_code(codec::decompress_solid(extra, back), ErrorCode::integrity_error,
                   "trailing bytes after the frame rejected");
        // Review 2026-12-14 R1: the same blocks under a rewritten header that declares a window of
        // 2^(10 + e) and a 4-byte content size. Single-shot zstd decodes it whatever the window;
        // the reader refuses windows above 2^27, as the format says.
        const auto reheaded = [&](unsigned e) {
            const auto fhd = std::to_integer<unsigned>((*solid)[4]);
            const bool single = ((fhd >> 5) & 1U) != 0;
            const std::size_t dict_bytes[] = {0, 1, 2, 4};
            const std::size_t fcs_bytes[] = {single ? 1U : 0U, 2, 4, 8};
            const auto header =
                4 + 1 + (single ? 0 : 1) + dict_bytes[fhd & 3U] + fcs_bytes[fhd >> 6];
            std::vector<std::byte> out(solid->begin(), solid->begin() + 4); // the magic number
            out.push_back(std::byte{0x80}); // 4-byte content size, a window descriptor, no checksum
            out.push_back(static_cast<std::byte>(e << 3));
            for (int i = 0; i < 4; ++i) {
                out.push_back(static_cast<std::byte>((twice.size() >> (8 * i)) & 0xFF));
            }
            out.insert(out.end(), solid->begin() + static_cast<std::ptrdiff_t>(header),
                       solid->end());
            return out;
        };
        std::ranges::fill(back, std::byte{0});
        check(codec::decompress_solid(reheaded(17), back).has_value() && back == twice,
              "a frame with a 2^27 window decodes");
        const auto wide = codec::decompress_solid(reheaded(18), back);
        check(!wide && wide.error().code == ErrorCode::resource_limit,
              "a frame with a 2^28 window is refused");
        auto skippable = *solid;
        skippable[0] = std::byte{0x50}; // 0x184D2A50: a skippable frame's magic number
        skippable[1] = std::byte{0x2A};
        skippable[2] = std::byte{0x4D};
        skippable[3] = std::byte{0x18};
        check_code(codec::decompress_solid(skippable, back), ErrorCode::integrity_error,
                   "a skippable frame is refused");
        check_code(codec::compress_solid({}, 9), ErrorCode::invalid_argument,
                   "empty input rejected");
        check_code(codec::compress_solid(twice, 0), ErrorCode::invalid_argument,
                   "bad level rejected");
        // Truncated frames (partial recovery): every produced byte is a correct prefix.
        std::vector<std::byte> part(twice.size());
        const auto all = codec::decompress_solid_prefix(*solid, part);
        check(all && *all == twice.size() && part == twice, "whole frame decodes as a prefix");
        const auto half =
            codec::decompress_solid_prefix(std::span{*solid}.first(solid->size() / 2), part);
        check(half && *half > 0 && *half < twice.size() &&
                  std::equal(part.begin(), part.begin() + static_cast<std::ptrdiff_t>(*half),
                             twice.begin()),
              "half a frame yields a correct leading part");
        std::vector<std::byte> small(1000);
        const auto capped = codec::decompress_solid_prefix(*solid, small);
        check(capped && *capped == small.size() &&
                  std::equal(small.begin(), small.end(), twice.begin()),
              "prefix decoding stops at the output size");
        check_code(codec::decompress_solid_prefix({}, part), ErrorCode::integrity_error,
                   "empty prefix rejected");
    }

    // Every recipe codec through the dispatching interface: round trip, determinism, and the
    // strict decoder (wrong size, truncation, trailing bytes, unknown codec).
    // Numbered lines: compressible, but not so regular that a frame is a few bytes, so half a
    // frame still decodes to a strict leading part.
    std::vector<std::byte> text;
    for (std::uint64_t i = 0; text.size() < 300'000; ++i) {
        const auto line =
            "solid frame line " + std::to_string(i * 7919 % 100'003) + " of SeedArc\n";
        for (const char ch : line) {
            text.push_back(static_cast<std::byte>(ch));
        }
    }
    struct Case {
        std::uint32_t codec, level;
        bool extreme;
        std::uint32_t dict_size;
        std::string_view name;
    };
    for (const auto &[id, level, extreme, dict_size, name] : std::array<Case, 5>{
             {{codec::solid_zstd, 3, false, 0, "solid zstd 3"},
              {codec::solid_zstd, 19, false, 0, "solid zstd 19"},
              {codec::solid_lzma2, 6, false, 0, "solid lzma2 6"},
              {codec::solid_lzma2, 9, true, 0, "solid lzma2 9e"},
              {codec::solid_lzma2, 1, false, 1U << 20, "solid lzma2 1 dict 1 MiB"}}}) {
        const std::string label{name};
        const auto frame = codec::compress_solid_codec(id, level, text, extreme, dict_size);
        check(frame && frame->size() < text.size() / 3, label + ": encodes and compresses");
        if (!frame) {
            continue;
        }
        const auto again = codec::compress_solid_codec(id, level, text, extreme, dict_size);
        check(again && *again == *frame, label + ": encoding is deterministic");
        std::vector<std::byte> back(text.size());
        check(codec::decompress_solid_codec(id, *frame, back).has_value() && back == text,
              label + ": round trips");
        std::vector<std::byte> shorter(text.size() - 1);
        check_code(codec::decompress_solid_codec(id, *frame, shorter), ErrorCode::integrity_error,
                   label + ": size mismatch rejected");
        check_code(
            codec::decompress_solid_codec(id, std::span{*frame}.first(frame->size() - 1), back),
            ErrorCode::integrity_error, label + ": truncated frame rejected");
        auto extra = *frame;
        extra.push_back(std::byte{0});
        check_code(codec::decompress_solid_codec(id, extra, back), ErrorCode::integrity_error,
                   label + ": trailing bytes rejected");
        std::vector<std::byte> part(text.size());
        const auto half = codec::decompress_solid_prefix_codec(
            id, std::span{*frame}.first(frame->size() / 2), part);
        check(half && *half > 0 && *half < text.size() &&
                  std::equal(part.begin(), part.begin() + static_cast<std::ptrdiff_t>(*half),
                             text.begin()),
              label + ": half a frame yields a correct leading part");
        const auto memory = codec::solid_encoder_memory(id, level, text.size(), extreme, dict_size);
        check(memory && *memory > text.size() / 2, label + ": encoder memory estimate");
    }
    std::vector<std::byte> out(text.size());
    const auto zstd_frame = codec::compress_solid_codec(codec::solid_zstd, 3, text);
    check(zstd_frame.has_value(), "zstd frame for the decoder checks");
    if (zstd_frame) { // checked before it is dereferenced (REV-002 4.2 item 9)
        check_code(codec::decompress_solid_codec(2, *zstd_frame, out), ErrorCode::integrity_error,
                   "unknown solid codec rejected by the decoder");
        check_code(codec::decompress_solid_prefix_codec(2, *zstd_frame, out),
                   ErrorCode::integrity_error,
                   "unknown solid codec rejected by the prefix decoder");
        check_code(codec::decompress_solid_codec(codec::solid_lzma2, *zstd_frame, out),
                   ErrorCode::integrity_error, "a zstd frame is not accepted as LZMA2");
    }
    check_code(codec::compress_solid_codec(codec::solid_zstd, 3, text, true),
               ErrorCode::invalid_argument, "extreme is LZMA2 only");
    check_code(codec::compress_solid_codec(codec::solid_zstd, 3, text, false, 1U << 20),
               ErrorCode::invalid_argument, "a dictionary size is LZMA2 only");
    check_code(codec::compress_solid_codec(codec::solid_lzma2, 10, text),
               ErrorCode::invalid_argument, "LZMA2 preset 10 rejected");
    check_code(codec::compress_solid_codec(2, 3, text), ErrorCode::invalid_argument,
               "unknown solid codec rejected by the encoder");
    check(codec::valid_solid_dictionary(codec::solid_lzma2, 0) &&
              !codec::valid_solid_dictionary(codec::solid_lzma2, 1) &&
              !codec::valid_solid_dictionary(
                  codec::solid_lzma2, static_cast<std::uint32_t>(codec::max_solid_bytes) + 1),
          "LZMA2 dictionary sizes are range checked");
    check(codec::solid_lzma2_dictionary(1) == codec::solid_lzma2_dictionary(4096) &&
              codec::solid_lzma2_dictionary(1U << 20) == (1U << 20) &&
              codec::solid_lzma2_dictionary(codec::max_solid_bytes * 2) == codec::max_solid_bytes,
          "the LZMA2 decoder dictionary is the output size, clamped");

    // The LZMA SDK encoder (ADR-0012): a raw LZMA2 stream that liblzma decodes; deterministic;
    // different bytes from liblzma's; preset 0 (HC3 match finder) unsupported.
    const auto sdk = codec::compress_lzma2_sdk(6, false, 0, text);
    check(sdk && sdk->size() < text.size() / 3, "SDK encodes and compresses");
    if (sdk) {
        const auto again = codec::compress_lzma2_sdk(6, false, 0, text);
        check(again && *again == *sdk, "SDK encoding is deterministic");
        check(codec::decompress_solid_codec(codec::solid_lzma2, *sdk, out).has_value() &&
                  out == text,
              "SDK frame decodes with liblzma");
        const auto liblzma = codec::compress_solid_codec(codec::solid_lzma2, 6, text);
        check(liblzma && *sdk != *liblzma, "SDK and liblzma write different bytes");
    }
    const auto sdk_extreme = codec::compress_lzma2_sdk(9, true, 1U << 20, text);
    check(sdk_extreme && codec::decompress_solid_codec(codec::solid_lzma2, *sdk_extreme, out) &&
              out == text,
          "SDK 9e with a 1 MiB dictionary round trips");
    check(!codec::lzma2_sdk_supports(0, false) && codec::lzma2_sdk_supports(1, false) &&
              codec::lzma2_sdk_supports(9, true),
          "SDK supports every preset except 0");
    check_code(codec::compress_lzma2_sdk(0, false, 0, text), ErrorCode::unsupported_feature,
               "SDK preset 0 rejected");
    check_code(codec::compress_lzma2_sdk(6, false, 0, {}), ErrorCode::invalid_argument,
               "SDK rejects empty input");
    // Research-only blocks (block-split-r0): the default is the one-block stream; blocks give a
    // stream liblzma decodes, whose bytes do not depend on the block threads.
    {
        std::vector<std::byte> big;
        for (std::uint32_t i = 0; big.size() < (3U << 20); ++i) {
            const auto line = "line " + std::to_string(i % 5000) + " of a repeated text\n";
            for (const char c : line) {
                big.push_back(static_cast<std::byte>(c));
            }
        }
        std::vector<std::byte> back(big.size());
        const auto one = codec::compress_lzma2_sdk(6, false, 0, big);
        const auto zero = codec::compress_lzma2_sdk(6, false, 0, big, 0, 4);
        const auto b1 = codec::compress_lzma2_sdk(6, false, 0, big, 1U << 20, 1);
        const auto b3 = codec::compress_lzma2_sdk(6, false, 0, big, 1U << 20, 3);
        check(one && zero && *one == *zero, "SDK block threads without blocks change nothing");
        check(b1 && b3 && *b1 == *b3 && one && *b1 != *one,
              "SDK blocks change the bytes, the block threads do not");
        check(b3 && codec::decompress_solid_codec(codec::solid_lzma2, *b3, back) && back == big,
              "SDK block stream decodes with liblzma");
        // LZMA2 output is given out in steps of 1 MiB, with a look for a stop before each.
        for (const std::size_t size : {std::size_t{1} << 20, (std::size_t{1} << 20) + 1,
                                       (std::size_t{2} << 20) - 1, std::size_t{2} << 20}) {
            const std::span input{big.data(), std::min(size, big.size())};
            const auto frame = codec::compress_solid_codec(codec::solid_lzma2, 1, input);
            std::vector<std::byte> whole(input.size());
            check(frame && codec::decompress_solid_codec(codec::solid_lzma2, *frame, whole) &&
                      std::ranges::equal(whole, input),
                  "LZMA2 round trips around the steps");
            if (frame) {
                std::vector<std::byte> longer(input.size() + 1);
                check_code(codec::decompress_solid_codec(codec::solid_lzma2, *frame, longer),
                           ErrorCode::integrity_error, "LZMA2 output too short for its size");
                std::stop_source stop;
                stop.request_stop();
                check_code(codec::decompress_solid_codec(codec::solid_lzma2, *frame, whole,
                                                         stop.get_token()),
                           ErrorCode::cancelled, "LZMA2 decoding stops");
            }
        }
        check_code(codec::compress_lzma2_sdk(6, false, 0, big, 4096, 1),
                   ErrorCode::invalid_argument, "SDK blocks below 1 MiB rejected");
        check_code(codec::compress_lzma2_sdk(6, false, 0, big, 1U << 20, 0),
                   ErrorCode::invalid_argument, "SDK zero block threads rejected");
    }
    const auto sdk_memory = codec::lzma2_sdk_encoder_memory(6, false, 0, text.size());
    check(sdk_memory && *sdk_memory > text.size(), "SDK encoder memory estimate");
}

// liblzma's own bound (lzma_block_buffer_bound) assumes raw LZMA2 chunks of 64 KiB; its encoder
// makes them of about 60.5 KiB, so from about 23 MiB of random bytes on a frame did not fit.
void incompressible_frame_tests() {
    const auto data = make_data(std::size_t{26} << 20, 42);
    const auto frame = codec::compress_solid_codec(codec::solid_lzma2, 1, data);
    check(frame && frame->size() > data.size(),
          "LZMA2 packs 26 MiB of random bytes" + (frame ? "" : ": " + frame.error().message));
    if (!frame) {
        return;
    }
    std::vector<std::byte> back(data.size());
    check(codec::decompress_solid_codec(codec::solid_lzma2, *frame, back).has_value() &&
              back == data,
          "26 MiB of random bytes round trip");
    // The estimates count the whole output buffer, not only what the frame used of it.
    const auto bound = codec::lzma2_frame_bound(data.size());
    const auto encoder = codec::solid_encoder_memory(codec::solid_lzma2, 1, data.size());
    const auto decoder = codec::solid_decoder_memory(codec::solid_lzma2, data.size());
    check(frame->size() <= bound && encoder && *encoder > bound && decoder &&
              *decoder > data.size() + bound,
          "LZMA2 memory estimates cover the frame bound");
}

// Reed-Solomon (ADR-0033): both ways of adding agree; for every k and m the most lost shards come
// back.
void reed_solomon_tests() {
    std::uint32_t state = 1;
    const auto next = [&state](std::uint32_t n) {
        state = state * 1664525U + 1013904223U;
        return (state >> 8) % n;
    };
    // The field: against multiplication bit by bit.
    bool field = true;
    for (unsigned a = 0; a < 256; ++a) {
        for (unsigned b = 0; b < 256; ++b) {
            unsigned product = 0, x = a;
            for (unsigned y = b; y != 0; y >>= 1) {
                product ^= (y & 1) != 0 ? x : 0;
                x = (x << 1) ^ ((x & 0x80) != 0 ? 0x11dU : 0U);
            }
            field = field && codec::gf_multiply(static_cast<std::uint8_t>(a),
                                                static_cast<std::uint8_t>(b)) == product;
        }
    }
    check(field, "GF(256) products");
    std::vector<std::byte> in(200), fast(200), slow(200);
    for (auto &b : in) {
        b = static_cast<std::byte>(next(256));
    }
    bool alike = true;
    for (unsigned factor = 0; factor < 256; ++factor) {
        for (const std::size_t size : {0U, 1U, 15U, 16U, 17U, 31U, 64U, 199U}) {
            for (std::size_t at = 0; at < 2; ++at) {
                fast = slow = in;
                const auto from = std::span{in}.subspan(at, std::min(size, in.size() - at));
                const auto f = static_cast<std::uint8_t>(factor);
                codec::gf_add_scaled(std::span{fast}.first(from.size()), from, f);
                codec::gf_add_scaled(std::span{slow}.first(from.size()), from, f,
                                     codec::GfWay::table);
                alike = alike && fast == slow;
            }
        }
    }
    check(alike, "GF(256): the processor's way and the table agree");
    // x are one byte of every data shard: the matrix is the same for each byte.
    bool back = true;
    for (unsigned k = 1; k < 256; ++k) {
        for (unsigned m = 1; k + m <= 256; m += k < 20 || m < 5 || k + m > 250 ? 1 : 1 + next(23)) {
            const auto n = std::min({k, m, 24U}); // the inverse of all sizes, long ones rarely
            const auto lost_count = next(40) == 0 ? std::min(k, m) : n;
            std::vector<std::uint16_t> data(k), parity(m);
            for (unsigned i = 0; i < k; ++i) {
                data[i] = static_cast<std::uint16_t>(i);
            }
            for (unsigned i = 0; i < m; ++i) {
                parity[i] = static_cast<std::uint16_t>(i);
            }
            for (unsigned i = 0; i < lost_count; ++i) {
                std::swap(data[i], data[i + next(k - i)]);
                std::swap(parity[i], parity[i + next(m - i)]);
            }
            data.resize(lost_count);
            parity.resize(lost_count);
            std::vector<std::uint8_t> x(lost_count), rest(lost_count);
            for (unsigned i = 0; i < lost_count; ++i) {
                x[i] = static_cast<std::uint8_t>(next(256));
            }
            for (unsigned r = 0; r < lost_count; ++r) {
                for (unsigned i = 0; i < lost_count; ++i) {
                    rest[r] ^= codec::gf_multiply(codec::cauchy(k, parity[r], data[i]), x[i]);
                }
            }
            const auto inverse = codec::cauchy_inverse(k, parity, data);
            for (unsigned i = 0; inverse && i < lost_count; ++i) {
                std::uint8_t got = 0;
                for (unsigned r = 0; r < lost_count; ++r) {
                    got ^= codec::gf_multiply((*inverse)[i * lost_count + r], rest[r]);
                }
                back = back && got == x[i];
            }
            back = back && inverse.has_value();
        }
    }
    check(back, "Reed-Solomon: what is lost comes back for every k and m");
    const std::vector<std::uint16_t> one{0}, two{0, 1};
    check(!codec::cauchy_inverse(4, one, two), "Reed-Solomon: lists of two sizes");
}
} // namespace

int main() {
    try {
        codec_boundary_tests();
        solid_frame_tests();
        incompressible_frame_tests();
        reed_solomon_tests();
    } catch (const std::exception &error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        ++failures;
    }
    std::cout << (failures == 0 ? "all codec boundary checks passed"
                                : "codec boundary checks failed")
              << '\n';
    return failures == 0 ? 0 : 1;
}
