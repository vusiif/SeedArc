// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "seedarc/error.hpp"

#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::experimental {
struct PathLimits {
    std::size_t max_path_bytes = 4096;
    std::size_t max_components = 64;
    std::size_t max_entries = 100000;
    std::size_t max_metadata_bytes = 16 * 1024 * 1024;
};

struct PathEntry {
    std::string path;
    bool directory = false;
};

// Archive path profile (ADR-0001, Unicode rules per ADR-0005): strict UTF-8 whose code points are
// all assigned in the pinned Unicode version and already NFC; same result on every platform.
// Components are UTF-16 on Windows and UTF-32 elsewhere.
[[nodiscard]] std::expected<std::vector<std::wstring>, Error>
validate_archive_path(std::string_view path, const PathLimits &limits = {});

// Every path checked as above, then the manifest as a whole: no duplicate or case collision, no
// file used as a directory, and every directory the paths imply (their ancestors) spelled the same
// way wherever it appears. Time and memory grow with the paths' total bytes, not with the
// ancestors they imply.
[[nodiscard]] std::expected<void, Error> validate_manifest_paths(std::span<const PathEntry> entries,
                                                                 const PathLimits &limits = {});

// Canonical entry order: paths compared component by component, each component by UTF-8 bytes
// (equivalently: byte order with '/' sorting before every other byte). This is a depth-first
// pre-order, so a directory is immediately followed by its whole subtree. Note: the research
// tool's solid recipes sort by plain UTF-8 byte order instead (docs/core-port-plan.md 9.2).
[[nodiscard]] bool archive_path_less(std::string_view left, std::string_view right) noexcept;
} // namespace seedarc::experimental
