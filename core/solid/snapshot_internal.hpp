// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Internal test hooks for snapshot_tree (ADR-0035): deterministic clock injection and TOCTOU
// fault injection right before SARCIDX2 / tail commit. Internal to libseedarc & tests.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>

namespace seedarc::experimental::solid {
struct SnapshotHooks {
    // When set, used instead of system_clock::now() for T_now (nanoseconds since 1970-01-01 UTC).
    std::optional<std::int64_t> now_ns;
    // Called after byte-for-byte content verification and frame encoding, right before TOCTOU
    // metadata re-verification and committing SARCIDX2/footer.
    std::function<void()> before_toctou_recheck;
};

[[nodiscard]] std::expected<SnapshotSummary, Error>
snapshot_tree_with(const std::filesystem::path &archive, const std::filesystem::path &folder,
                   const SnapshotOptions &options, const SnapshotHooks &hooks,
                   std::stop_token stop = {});
} // namespace seedarc::experimental::solid
