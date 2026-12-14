// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: the solid frame decoders by themselves (REV-002 3.3 item 9), without the archive
// checks in front of them. Input: byte 0 picks the codec (0 Zstandard, 1 LZMA2, anything else an
// unknown codec), bytes 1-2 the output size in bytes (little endian, at most 64 KiB - 1), the rest
// is the frame. fuzz/make_frame_seeds.py writes the seeds, among them Zstandard frames of several
// blocks and LZMA2 streams of several chunks.
#include "codec/solid.hpp"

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
    if (size < 3) {
        return 0;
    }
    const std::uint32_t codec = data[0] <= 1 ? data[0] : 2;
    const std::size_t output_size = data[1] | (std::size_t{data[2]} << 8);
    const std::span<const std::byte> frame{reinterpret_cast<const std::byte *>(data + 3), size - 3};

    std::vector<std::byte> whole(output_size);
    const auto full = codec::decompress_solid_codec(codec, frame, whole);
    require(codec <= 1 || !full); // an unknown codec never decodes

    // The partial decoder never reports more than its output holds. Where the frame decodes
    // whole, the partial decoder gives the same bytes: it reads the same stream.
    std::vector<std::byte> part(output_size);
    const auto prefix = codec::decompress_solid_prefix_codec(codec, frame, part);
    require(!prefix || *prefix <= part.size());
    if (full) {
        require(prefix && *prefix == whole.size() && part == whole);
    }
    // A cut frame never decodes past the cut into different bytes. Cuts at a quarter, half,
    // three quarters and one byte short land inside later blocks / chunks of a several-block
    // frame (review 2026-12-14 R29).
    if (full && frame.size() > 1) {
        for (const auto at : {frame.size() / 4, frame.size() / 2, frame.size() * 3 / 4,
                              frame.size() - 1}) {
            std::vector<std::byte> cut(output_size);
            const auto got = codec::decompress_solid_prefix_codec(codec, frame.first(at), cut);
            if (!got) {
                continue;
            }
            require(*got <= cut.size() &&
                    std::equal(cut.begin(), cut.begin() + static_cast<std::ptrdiff_t>(*got),
                               whole.begin()));
        }
    }
    return 0;
}
