// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Reading a solid recipe archive from a file (port plan P2, from research append4_decode.hpp):
// the index first (every check of container.hpp), then frames one at a time, each file checked
// against its CRC32C. Only one frame is held at a time. Internal to libseedarc.

#include "seedarc/error.hpp"
#include "solid/container.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <span>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::solid {
// An archive read from a file, or from bytes in memory (the fuzz target; `memory` must outlive it).
struct ArchiveFile {
    std::ifstream stream;
    std::span<const std::byte> memory;
    bool in_memory = false;
    std::uint64_t size = 0;
    Index index;
};
[[nodiscard]] std::expected<ArchiveFile, Error> open_archive(const std::filesystem::path &path);
[[nodiscard]] std::expected<ArchiveFile, Error> open_archive_bytes(std::span<const std::byte> bytes);

// Where a call's bytes lie in the file: most files come whole in one call; a split file comes in
// one call per frame, in order. `last` marks the final call of a file, made only after the file's
// CRC32C has been checked over all of its bytes.
struct Piece {
    std::uint64_t offset = 0;
    bool last = true;
};
// Every frame in order, decoded; every file in it checked. `each` sees each entry with its bytes
// (aliases included, in archive order within the frame). A split file's earlier pieces reach
// `each` before its checksum can be checked: a caller writing them must not publish the file
// until the last piece arrives.
using VisitFile =
    std::function<std::expected<void, Error>(const Entry &, std::span<const std::byte>, Piece)>;
[[nodiscard]] std::expected<void, Error> visit_files(ArchiveFile &archive, const VisitFile &each,
                                                     std::stop_token stop);
} // namespace seedarc::experimental::solid
