// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: photo frames (ADR-0038) by themselves. Input: byte 0 even: bytes 1-3 the size of the
// original file and bytes 4-7 the frame table's block count (little endian), the rest is the
// stream. Byte 0 odd: the rest is a JPEG file to pack; what comes out must restore it. The seeds
// are written by "seedarc_jpeg_tests <fixtures> <directory>". The limits are far below the
// format's, so that inputs run fast and a few hundred MiB are enough for the process.
#include "codec/jpeg.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

using namespace seedarc::experimental;

namespace {
void require(bool condition) {
    if (!condition) {
        std::abort();
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    if (size < 8) {
        return 0;
    }
    codec::JpegLimits limits;
    limits.decode_memory = std::uint64_t{64} << 20;
    limits.encode_memory = std::uint64_t{128} << 20;
    const auto bytes = std::as_bytes(std::span{data, size});
    if (data[0] % 2 != 0) {
        const auto file = bytes.subspan(1);
        const auto packed = codec::compress_jpeg(file, limits);
        require(packed.has_value()); // an error only when memory runs out
        if (*packed) {
            std::vector<std::byte> restored(file.size());
            require((*packed)->bytes.size() < file.size() && (*packed)->blocks != 0);
            require(codec::decompress_jpeg((*packed)->bytes, restored, (*packed)->blocks, limits)
                        .has_value());
            require(std::ranges::equal(restored, file));
        }
        return 0;
    }
    const auto raw = data[1] | (std::size_t{data[2]} << 8) | (std::size_t{data[3]} << 16);
    const auto blocks = data[4] | (std::uint32_t{data[5]} << 8) | (std::uint32_t{data[6]} << 16) |
                        (std::uint32_t{data[7]} << 24);
    std::vector<std::byte> output(raw);
    const auto r = codec::decompress_jpeg(bytes.subspan(8), output, blocks, limits);
    require(r || r.error().code == seedarc::ErrorCode::integrity_error);
    return 0;
}
