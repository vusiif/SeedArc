// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Frame layout of a solid recipe generation (research encode_solid step 1, port plan P2): per
// group, files in archive order; a frame closes before a file that does not fit the recipe's
// frame limit; a file above the limit is an error (P6 decides how large files are stored).
// ADR-0008 dedup: a non-empty file equal to an earlier file of the same group (same size and
// CRC32C, then byte for byte) becomes an alias of the first copy and adds no frame bytes, but
// still counts towards the frame budget. Internal to libseedarc.

#include "seedarc/error.hpp"
#include "solid/container.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::solid {
// Where the file data comes from. crc() and same() read the files; append() adds file i to a
// frame being joined and fails if its bytes no longer have the CRC32C the layout recorded.
class FileSource {
  public:
    virtual ~FileSource() = default;
    [[nodiscard]] virtual std::uint64_t size(std::size_t i) const = 0;
    [[nodiscard]] virtual std::expected<std::uint32_t, Error> crc(std::size_t i) const = 0;
    [[nodiscard]] virtual std::expected<bool, Error> same(std::size_t i, std::size_t j) const = 0;
    [[nodiscard]] virtual std::expected<void, Error>
    append(std::size_t i, std::uint32_t crc, std::vector<std::byte> &joined) const = 0;
};

struct FramePlan {
    std::uint8_t group = 0;
    std::vector<std::size_t> members; // file indices in frame order (aliases excluded)
    std::uint64_t raw = 0;            // joined bytes; the frame itself holds max(raw, 1)
};

// Fills crc, frame and frame_offset of every entry (whose group is already set) and returns the
// frames in archive order.
[[nodiscard]] std::expected<std::vector<FramePlan>, Error>
plan_frames(std::vector<Entry> &entries, const FileSource &files, std::size_t groups,
            const RecipeFields &recipe, std::stop_token stop);
} // namespace seedarc::experimental::solid
