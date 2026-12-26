// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// History archive consolidation (ADR-0035 §6.3): --keep-latest (with optional --drop-history)
// and --keep-last N, preserving original snapshot added_time, re-homing/materializing H3 refs,
// and copying untouched frames verbatim. Internal to libseedarc.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/encryption.hpp"

#include <expected>
#include <filesystem>
#include <stop_token>

namespace seedarc::experimental::solid {
[[nodiscard]] std::expected<ConsolidateSummary, Error>
consolidate_history_archive(OpenedArchive &opened, const std::filesystem::path &output,
                            const PackOptions &options, std::stop_token stop);
} // namespace seedarc::experimental::solid
