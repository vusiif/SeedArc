// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Finding what is left of a damaged version 2 archive (ADR-0030 section 7). Internal to libseedarc
// and the fuzz target.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/decode.hpp"

#include <cstdint>
#include <expected>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::solid {
struct SalvagePlan {
    std::vector<LostFile> lost;
    std::uint64_t unexplained_bytes = 0;
};
// Fills archive.index with just what can be read: entries that were decoded and checked, their
// frames and recipes, and the empty directories; the paths pass every check extraction relies on.
// The index is not one the format would accept. Frames larger than `max_raw` count as damaged.
[[nodiscard]] std::expected<SalvagePlan, Error> plan_salvage(ArchiveFile &archive,
                                                             const std::stop_token &stop,
                                                             std::uint64_t max_raw = max_frame_raw);
} // namespace seedarc::experimental::solid
