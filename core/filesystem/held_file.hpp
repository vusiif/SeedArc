// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Internal; without <windows.h>, for sources that set their own Windows version (7-Zip's).

#ifdef _WIN32
#include "seedarc/error.hpp"

#include <expected>
#include <filesystem>
#include <memory>

namespace seedarc::experimental::internal {
struct CloseHeld {
    void operator()(void *handle) const noexcept;
};
using HeldFile = std::unique_ptr<void, CloseHeld>;

// Opens the archive `path` for reading if it is a file on a disk, not a pipe or another device
// (std::filesystem takes a pipe for a regular file). Nobody can rename, replace or delete the file
// while it is held, so a stream opened meanwhile reads the file that was checked.
[[nodiscard]] std::expected<HeldFile, Error> hold_archive_file(const std::filesystem::path &path);
} // namespace seedarc::experimental::internal
#endif
