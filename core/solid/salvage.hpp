// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Finding what is left of a damaged version 2 archive (ADR-0030 section 7). Internal to libseedarc
// and the fuzz target.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/decode.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace seedarc::experimental::solid {
struct SalvagePlan {
    std::vector<LostFile> lost;
    std::uint64_t unexplained_bytes = 0;
    bool history = false;
    std::uint32_t snapshot_generation = 0;
    bool tail_uncertain = false;
    bool later_snapshot_unrecognized = false;
    std::vector<LostFile> possibly_stale;
    std::vector<std::string> undetermined_records;
};
// Fills archive.index with just what can be read: entries that were decoded and checked, their
// frames and recipes, and the empty directories; the paths pass every check extraction relies on.
// The index is not one the format would accept. Frames larger than `max_raw` count as damaged.
[[nodiscard]] std::expected<SalvagePlan, Error>
plan_salvage(ArchiveFile &archive, const std::stop_token &stop,
             std::uint64_t max_raw = max_frame_raw,
             std::optional<std::uint32_t> at_generation = std::nullopt);
} // namespace seedarc::experimental::solid
