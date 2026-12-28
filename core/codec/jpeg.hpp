// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// ADR-0038 (seed mapping revision 9): one JPEG file as a Brunsli stream, restored byte for byte.
// Part of the codec boundary (ADR-0003): only jpeg.cpp includes the headers of third_party/brunsli.
// The pinned library with its patches, the size of the output buffer, the memory rules and the
// limits below decide the bytes written; changing any of them is a new mapping revision.

#include "seedarc/error.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace seedarc::experimental::codec {
// The codec value of such a frame in the frame table of format version 2.
inline constexpr std::uint8_t frame_codec_jpeg = 3;

struct JpegLimits {
    std::uint64_t decode_memory = std::uint64_t{512} << 20;
    std::uint64_t encode_memory = std::uint64_t{1} << 30;
};
// What describes the image inside a stream (scans, padding, data between markers) may expand many
// times over in memory: a stream may hold at most this much of it, and this many markers.
inline constexpr std::size_t max_jpeg_structure = std::size_t{128} << 10;
inline constexpr std::size_t max_jpeg_markers = 16384;

// Bytes restoring a stream of `stored` bytes takes, both buffers included. `blocks`: the 8 x 8
// blocks of every component, padded to whole MCUs.
[[nodiscard]] constexpr std::uint64_t jpeg_decoder_memory(std::uint64_t raw, std::uint64_t stored,
                                                          std::uint32_t blocks) noexcept {
    return stored + 2 * raw + std::uint64_t{131} * blocks + (std::uint64_t{16} << 20);
}
// Bytes packing takes, the input included. `words`: the sum over the components of
// 2 g + 1024 + 3 b; `nonzero`: the AC coefficients that are not zero (ADR-0038 section 5).
[[nodiscard]] constexpr std::uint64_t jpeg_encoder_memory(std::uint64_t raw, std::uint32_t blocks,
                                                          std::uint64_t words,
                                                          std::uint64_t nonzero) noexcept {
    const auto needed = 2 * nonzero + std::uint64_t{3} * blocks + 4096;
    if (needed > words) {
        words = 11 * needed / 5;
    }
    return 3 * raw + std::uint64_t{131} * blocks + 8 * (words + std::uint64_t{3} * blocks + 128) +
           (std::uint64_t{16} << 20);
}

struct JpegStream {
    std::vector<std::byte> bytes; // smaller than the file
    std::uint32_t blocks = 0;     // at least 1
};
// The stream of a whole file, restored and compared; none when the file is to be stored as it is
// (no JPEG the library reads, over a limit, not smaller, or restored differently). An error only
// for what does not follow from the file: out of memory. `memory`, when set, is called once with
// the memory the rest takes, before it is taken.
[[nodiscard]] std::expected<std::optional<JpegStream>, Error>
compress_jpeg(std::span<const std::byte> file, const JpegLimits &limits = {},
              const std::function<void(std::uint64_t)> &memory = {});

// Fills `output`, which must be exactly the file's size. `blocks` is what the frame table says; the
// stream is compared with it before anything large is allocated.
[[nodiscard]] std::expected<void, Error> decompress_jpeg(std::span<const std::byte> stream,
                                                         std::span<std::byte> output,
                                                         std::uint32_t blocks,
                                                         const JpegLimits &limits = {});
} // namespace seedarc::experimental::codec
