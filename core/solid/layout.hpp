// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Frame layout of a solid recipe generation (research encode_solid step 1, port plan P2 / P6):
// per group, files in archive order; a frame closes before a file that does not fit the recipe's
// frame limit. A file larger than the limit closes the group's open frame and is split over
// limit-sized frames of its own, the last one shorter (ADR-0014, plan 9.5 way A).
// With small blocks (ADR-0032) files share a frame only up to shared_limit(recipe) together, and
// every larger file has frames of its own, one when it is within the frame limit.
// ADR-0008 dedup: a non-empty file equal to an earlier file of the same group (same size and
// CRC32C, then byte for byte) becomes an alias of the first copy and adds no frame bytes, but
// still counts towards the frame budget (a split file closes the open frame either way).
// Internal to libseedarc.
//
// Only files that can be aliases are read during layout (port plan P5): with dedup, the non-empty
// files whose size another file of the same group shares. Every other CRC32C is computed by the
// encoder from the bytes it joins, so most files are read once.

#include "seedarc/error.hpp"
#include "solid/container.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::solid {
// Where the file data comes from. crc() and same() read whole files. append() adds `length`
// bytes of file i from `offset` to a frame being joined and returns their CRC32C; with
// `expected` set (whole files only) it fails when they no longer have the CRC32C the layout
// recorded. crc() may be called from several threads at once, and so may append().
class FileSource {
  public:
    virtual ~FileSource() = default;
    [[nodiscard]] virtual std::uint64_t size(std::size_t i) const = 0;
    [[nodiscard]] virtual std::expected<std::uint32_t, Error> crc(std::size_t i) const = 0;
    [[nodiscard]] virtual std::expected<bool, Error> same(std::size_t i, std::size_t j) const = 0;
    [[nodiscard]] virtual std::expected<std::uint32_t, Error>
    append(std::size_t i, std::uint64_t offset, std::uint64_t length,
           std::optional<std::uint32_t> expected, std::vector<std::byte> &joined) const = 0;
};

struct FramePlan {
    std::uint8_t group = 0;
    std::vector<std::size_t> members; // file indices in frame order (aliases excluded)
    std::vector<char> crc_known;      // per member: its CRC32C was read during layout
    std::uint64_t raw = 0;            // joined bytes; the frame itself holds max(raw, 1)
    // A piece of a split file: members holds that file alone and the frame is its `raw` bytes
    // from `source_offset`.
    bool segment = false;
    std::uint64_t source_offset = 0;
};

// Fills frame, frame_offset and frames of every entry (whose group is already set), and crc of
// the entries read during layout (the members marked crc_known, and every alias); returns the
// frames in archive order. Up to `threads` threads read the CRC32C values; the result does not
// depend on their number.
[[nodiscard]] std::expected<std::vector<FramePlan>, Error>
plan_frames(std::span<Entry> entries, const FileSource &files, std::size_t groups,
            const RecipeFields &recipe, std::size_t threads, std::stop_token stop);
} // namespace seedarc::experimental::solid
