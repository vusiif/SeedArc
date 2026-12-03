// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The bytes of a solid recipe archive: the research tool's container v4, revision 5, restricted
// to what its recipe-pack writes (port plan P2, ported byte for byte from
// research/tools/append4_container.hpp):
//
//   header (32) | GEN record | frame 0 | frame 1 | ... | trailer | footer (24)
//
//   header   "SADXR004", then u32 LE: revision 5, 65536, 9, flags 7 (seed | solid | zstd
//            trailer), redundancy 0, checkpoint bytes 0
//   record   tag (8) | body length (4) | body | CRC32C(body) (4); the body starts with the
//            record's own offset (8)
//   GEN body offset (8) | index 0 (4) | first file 0 (4) | mapping revision 3 (2) | 4 (2) |
//            Seed (4) | key count (4) | keys: text, group id (1) | group count (4) |
//            per group 16 zero bytes (no dictionaries)
//   trailer  u64 raw length | one Zstandard level-19 frame of the raw trailer (ADR-0010)
//   raw      CRC32C(header) (4) | files (4) | generations 1 (4) | GEN offset (8) | files (4) |
//            body length (4) | GEN body | per file: text path, size (8), frame (4), offset in
//            frame (8), CRC32C (4) | frames (4) | per frame: offset (8), stored (8), raw (8),
//            generation 0 (4), group (1)
//   footer   trailer offset (8) | trailer size (4) | CRC32C(trailer) (4) | "SADXEND4"
//
// Text: u16 LE length, then the bytes. Integers are little-endian. The reader accepts exactly
// this shape: other revisions, flags, redundancy levels, several generations, gaps between the
// frames or anything after them are refused. Internal to libseedarc.

#include "seedarc/error.hpp"
#include "solid/recipe.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::experimental::solid {
inline constexpr std::size_t header_bytes = 32;
inline constexpr std::size_t footer_bytes = 24;
inline constexpr std::size_t record_overhead = 16;
inline constexpr std::size_t max_record_body = std::size_t{1} << 24;
inline constexpr std::size_t max_path_bytes = 4096;
inline constexpr std::uint64_t max_frame_raw = std::uint64_t{1} << 30;
inline constexpr std::uint64_t max_trailer_raw = std::uint64_t{256} << 20;
inline constexpr std::uint32_t trailer_zstd_level = 19;

// A frame's stored size never exceeds this for its raw size (both codecs store incompressible
// data with little framing); the reader refuses more before it allocates anything.
[[nodiscard]] constexpr std::uint64_t max_frame_stored(std::uint64_t raw) noexcept {
    return raw + raw / 16 + (std::uint64_t{1} << 20);
}
// The largest stored trailer the reader reads (the compressed form of max_trailer_raw bytes).
inline constexpr std::uint64_t max_trailer_stored = max_trailer_raw + max_trailer_raw / 128 + (1U << 20);

// ---- little-endian fields ------------------------------------------------------------------
inline void put(std::vector<std::byte> &out, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xff));
    }
}
struct Reader {
    std::span<const std::byte> bytes;
    std::size_t at = 0;
    std::optional<std::uint64_t> get(int n) {
        if (bytes.size() - at < static_cast<std::size_t>(n)) {
            return std::nullopt;
        }
        std::uint64_t v = 0;
        for (int i = 0; i < n; ++i) {
            v |= std::uint64_t{std::to_integer<unsigned>(bytes[at + static_cast<std::size_t>(i)])}
                 << (8 * i);
        }
        at += static_cast<std::size_t>(n);
        return v;
    }
};

// ---- the model ------------------------------------------------------------------------------
struct Entry {
    std::string path; // canonical archive path
    std::uint64_t size = 0;
    std::uint32_t frame = 0;
    std::uint64_t frame_offset = 0;
    std::uint32_t crc = 0;
    std::uint8_t group = 0;
    bool operator==(const Entry &) const = default;
};
struct Frame {
    std::uint64_t offset = 0;
    std::uint64_t stored = 0;
    std::uint64_t raw = 0;
    std::uint8_t group = 0;
    bool operator==(const Frame &) const = default;
};
struct Index {
    Recipe recipe;
    Grouping grouping;
    std::vector<Entry> entries; // archive order
    std::vector<Frame> frames;  // by offset, back to back
    std::uint64_t data_start = 0;
    std::uint64_t trailer_offset = 0;
    std::uint64_t trailer_stored_bytes = 0;
    std::uint64_t trailer_raw_bytes = 0;
};

// ---- writing --------------------------------------------------------------------------------
// The 32 header bytes.
[[nodiscard]] std::array<std::byte, header_bytes> header();
// The GEN record body for the archive's only generation, and the whole record (at offset 32).
[[nodiscard]] std::vector<std::byte> gen_body(const Recipe &recipe, const Grouping &grouping);
[[nodiscard]] std::vector<std::byte> gen_record(std::span<const std::byte> body);
// Trailer and footer for `index` (frames and entries complete, frame offsets absolute);
// `index.trailer_offset` must be where the tail starts.
[[nodiscard]] std::expected<std::vector<std::byte>, Error> tail(const Index &index,
                                                                std::span<const std::byte> gen);

// ---- reading --------------------------------------------------------------------------------
[[nodiscard]] std::expected<void, Error> check_header(std::span<const std::byte> bytes);
struct Footer {
    std::uint64_t trailer_offset = 0;
    std::uint64_t trailer_size = 0;
    std::uint32_t trailer_crc = 0;
};
[[nodiscard]] std::expected<Footer, Error> parse_footer(std::span<const std::byte> footer,
                                                        std::uint64_t archive_size);
// The raw trailer from its stored bytes (whose CRC32C the caller has checked).
[[nodiscard]] std::expected<std::vector<std::byte>, Error>
decode_trailer(std::span<const std::byte> stored);
// The GEN body length the raw trailer records (to read the record before parse_index).
[[nodiscard]] std::expected<std::size_t, Error> gen_body_length(std::span<const std::byte> raw);
// `record`: the bytes of the GEN record read at offset 32 (record_overhead + body length).
// Checks everything the index says against itself, the GEN record and the recipe's frame rule.
[[nodiscard]] std::expected<Index, Error> parse_index(std::span<const std::byte> header_bytes_read,
                                                      std::span<const std::byte> record,
                                                      std::span<const std::byte> raw_trailer,
                                                      const Footer &footer);

[[nodiscard]] Error malformed(std::string_view what);
} // namespace seedarc::experimental::solid
