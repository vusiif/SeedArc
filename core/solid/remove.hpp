// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Pure planning logic for remove_from_archive / check_remove (ADR-0021): selection matching, D2
// deepest-only empty directory preservation, D4 empty-archive refusal and D1 per-generation
// copy/rebuild/drop classification. Exposed internally so unit tests can exercise D2 and planning
// invariants directly on in-memory indexes.

#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace seedarc::experimental::solid {

struct RemovalSelection {
    std::vector<PlanIssue> issues;
    std::vector<char> removed_files; // size == index.entries.size()
    std::vector<char> removed_dirs;  // size == index.directories.size()
    std::vector<std::string> new_directories;
    // Version 2: per old generation, the empty directories its addition brings in the new archive.
    std::vector<std::vector<std::string>> addition_directories;
    std::vector<RemoveGenerationPlan> generations;
    std::uint64_t removed_file_count = 0;
    std::uint64_t removed_bytes = 0;
    std::uint64_t removed_empty_directories = 0;
    std::uint64_t added_empty_directories = 0;
    std::uint64_t kept_files = 0;
    std::uint64_t kept_bytes = 0;
    std::uint64_t staging_bytes = 0;
    std::uint64_t copied_frame_bytes = 0;
};

[[nodiscard]] RemovalSelection plan_removal(const Index &index, std::span<const std::string> paths);

} // namespace seedarc::experimental::solid
