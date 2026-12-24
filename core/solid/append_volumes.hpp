// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// append_in_place, recover_append and undo_append for an archive in volumes (ADR-0031 section 6).
// The volumes there are never changed: an append writes new ones behind them, and taking it back
// removes those. Internal to libseedarc.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

#include <expected>
#include <filesystem>
#include <span>
#include <stop_token>

namespace seedarc::experimental::solid {
// `archive`: the absolute path of any of the volumes.
[[nodiscard]] std::expected<AppendSummary, Error>
append_volumes(const std::filesystem::path &archive, std::span<const std::filesystem::path> inputs,
               const PackOptions &options, std::stop_token stop);
[[nodiscard]] std::expected<RecoverSummary, Error>
recover_volumes(const std::filesystem::path &archive);
[[nodiscard]] std::expected<void, Error> undo_volumes(const std::filesystem::path &archive,
                                                      const AppendUndo &undo);
} // namespace seedarc::experimental::solid
