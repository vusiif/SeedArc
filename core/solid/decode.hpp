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

// Every frame in order, decoded; every file in it checked. `each` sees each entry with its bytes
// (aliases included, in archive order within the frame).
using VisitFile = std::function<std::expected<void, Error>(const Entry &, std::span<const std::byte>)>;
[[nodiscard]] std::expected<void, Error> visit_files(ArchiveFile &archive, const VisitFile &each,
                                                     std::stop_token stop);
} // namespace seedarc::experimental::solid
