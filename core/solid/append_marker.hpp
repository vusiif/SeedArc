// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The marker beside an archive that is being appended to in place (ADR-0030 section 6): which file
// it is and where it ended before, so that an interrupted append can be read past and cut back.
//
//   <archive name>.seedarc-append, 76 bytes, little-endian:
//   "SARCAPN1" | volume (8) | file identifier (16) | size before (8) | fingerprint before (32) |
//   CRC32C of the 72 bytes before (4)
//
// Beside volumes (ADR-0031 section 6), <name>.seedarc-append, 80 bytes: the same with "SARCAPN2",
// volume 1 as the file, and before the CRC32C the number of volumes before (4).
//
// It is only meaningful on the machine that wrote it and is no part of the archive format.
// Internal to libseedarc.

#include "codec/sha256.hpp"
#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/container.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <vector>

namespace seedarc::experimental::solid {
struct AppendMarker {
    ObjectId archive;
    std::uint64_t size = 0;
    codec::Sha256Digest fingerprint{};
    std::uint32_t volumes = 0; // 0: one file
    bool operator==(const AppendMarker &) const = default;
};
[[nodiscard]] std::filesystem::path marker_path(const std::filesystem::path &archive);
[[nodiscard]] std::vector<std::byte> marker_bytes(const AppendMarker &marker);
// The marker beside `archive`; nullopt when there is none. One that does not check is an error.
[[nodiscard]] std::expected<std::optional<AppendMarker>, Error>
read_marker(const std::filesystem::path &archive);
// The same for an archive in volumes, of which `volume` is any.
[[nodiscard]] std::filesystem::path volume_marker_path(const std::filesystem::path &volume);
[[nodiscard]] std::expected<std::optional<AppendMarker>, Error>
read_volume_marker(const std::filesystem::path &volume);
// `path`: what one of the two functions above gives. Written: flushed, then named, never replacing
// anything.
[[nodiscard]] std::expected<void, Error> write_marker(const std::filesystem::path &path,
                                                      const AppendMarker &marker);
[[nodiscard]] std::expected<void, Error> remove_marker(const std::filesystem::path &path);
// Whether an addition of `index` ends exactly where, and with the content that, the marker says.
[[nodiscard]] bool marker_fits(const AppendMarker &marker, const Index &index);
} // namespace seedarc::experimental::solid
