// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Internal helpers shared between archive_path.cpp and solid/history.cpp so that incremental
// per-generation path validation reuses the exact ADR-0005 Unicode case-folding and neighbor
// clash rules without duplicating them. Internal to libseedarc.

#include "seedarc/archive_path.hpp"
#include "seedarc/error.hpp"

#include <expected>
#include <string>
#include <string_view>

namespace seedarc::experimental::internal {
struct OrderedPath {
    std::string key;
    std::string_view path;
    bool directory = false;
};

// Simple-case-folded manifest key of a single archive path after full ADR-0005 validation
// (UTF-8, assigned Unicode code points, NFC, prohibited chars, reserved names, byte & depth caps).
[[nodiscard]] std::expected<std::string, Error>
folded_archive_path_key(std::string_view path, const PathLimits &limits = {});

// True when `anc_key` is a strict directory ancestor of `child_key` (both folded keys).
[[nodiscard]] inline bool is_strict_ancestor_key(std::string_view anc_key,
                                                 std::string_view child_key) noexcept {
    return child_key.size() > anc_key.size() && child_key.starts_with(anc_key) &&
           child_key[anc_key.size()] == '/';
}

// Neighbor check in archive order (`archive_path_less(a.key, b.key)` or `a.key == b.key`):
// rejects duplicate/case-colliding paths, a file used as a directory prefix, and any shared
// ancestor spelled differently in `a.path` vs `b.path`.
[[nodiscard]] std::expected<void, Error> check_adjacent_paths(const OrderedPath &a,
                                                              const OrderedPath &b);
} // namespace seedarc::experimental::internal
