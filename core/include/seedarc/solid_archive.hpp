// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Solid recipe archives (docs/core-port-plan.md). EXPERIMENTAL and not frozen: SeedArc format
// version 1 (ADR-0014, plan step P6), with seed mapping revision 4 (ADR-0015; the recipes of
// ADR-0006 and its amendments), one generation, compressed trailer (ADR-0010). The header carries
// an "experimental" flag; nothing here is a compatibility promise yet. Every 32-bit Seed names a
// recipe; archives record the canonical (smallest) Seed of theirs.

#include "seedarc/error.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

namespace seedarc::experimental {
// File-count bounds (P6): packing refuses more files than PackOptions::max_files (by default
// default_max_files, at most max_archive_files); reading refuses archives listing more than
// max_archive_files files or empty directories. The total size has no bound of its own: files
// go through one frame at a time and every sum is checked against overflow.
inline constexpr std::uint64_t default_max_files = 2'000'000;
inline constexpr std::uint64_t max_archive_files = 4'000'000;

// ADR-0013 amendment 1: a preference tier names a recipe (recorded in the archive) and a run
// default (never recorded, never changes the bytes). The archive records only the recipe; the
// recipe also fixes the trailer's Zstandard level (part of the seed mapping, ADR-0006 §7 / ADR-0015),
// so one Seed gives one archive and nothing outside it changes the bytes.
struct Tier {
    std::string_view name;
    std::string_view recipe;
    // --jobs auto memory budget in percent of the physical memory.
    std::uint32_t memory_budget_percent;
};
[[nodiscard]] std::span<const Tier> tiers() noexcept;
// The tier of that exact name. Unknown names fail with invalid_argument; the retired names
// small / middle / fast fail too, with the new name in the message (never mapped silently).
[[nodiscard]] std::expected<Tier, Error> find_tier(std::string_view name);
// The tier used when neither a tier nor a recipe is given.
inline constexpr std::string_view default_tier = "medium";

struct PackOptions {
    std::string recipe; // canonical recipe text or a "0x" Seed value
    // Frame encoder workers, 1-16. Unset: chosen from the memory budget (ADR-0009).
    std::optional<unsigned> jobs;
    // Budget for the automatic choice. Unset: memory_budget_percent of the physical memory.
    std::optional<std::uint64_t> memory_budget;
    std::uint32_t memory_budget_percent = 50;
    // Files (empty directories counted too) above this fail with resource_limit before anything
    // is read; 1 to max_archive_files.
    std::uint64_t max_files = default_max_files;
};

struct JobsReport {
    bool automatic = false;
    std::size_t workers = 1;      // workers that encoded frames
    std::string limited_by;       // automatic: memory, memory_over_budget, frames, cores or cap
    std::uint64_t budget_bytes = 0;
    std::uint64_t resident_bytes = 0;
    std::uint64_t per_worker_bytes = 0;
    std::uint64_t hardware_cores = 0;
    std::uint64_t cores = 0;      // cores counted for the recipe's encoder
    std::size_t window = 0;       // frames in flight past the first one not yet written
};

struct PackSummary {
    std::string recipe;           // canonical text
    std::uint32_t recipe_seed = 0; // canonical, as recorded
    // The Seed value PackOptions::recipe gave, when it gave one ("0x..."); recipe_seed is the
    // canonical Seed of the same recipe, equal to it only if the given value was canonical.
    std::optional<std::uint32_t> given_seed;
    std::uint64_t files = 0;
    std::uint64_t empty_directories = 0;
    std::uint64_t split_files = 0; // larger than a frame, stored over frames of their own
    std::uint64_t input_bytes = 0;
    std::uint64_t archive_bytes = 0;
    std::uint64_t frames = 0;
    std::uint64_t max_frame_raw_bytes = 0;
    JobsReport jobs;
};

// Packs the regular files below the directory `input` into a new archive `output` (never
// replaced), with each file's modification time; directories with nothing below them are
// recorded, other directories follow from the file paths. Symbolic links, junctions and other
// reparse points are refused. Every frame is decoded and compared with its input right
// after it is encoded, the index is checked with the reader's own checks, and the file is re-read
// against its checksum before it is published; any failure leaves no output.
[[nodiscard]] std::expected<PackSummary, Error>
pack_tree(const std::filesystem::path &input, const std::filesystem::path &output,
          const PackOptions &options, std::stop_token stop = {});

struct ArchiveDescription {
    std::uint64_t archive_bytes = 0;
    std::uint64_t files = 0;
    std::uint64_t empty_directories = 0;
    std::uint64_t split_files = 0;
    std::uint32_t format_version = 0;
    bool experimental = false;    // the header's flag; every version-1 archive has it
    std::uint32_t trailer_level = 0;
    std::string recipe;           // canonical text
    std::uint32_t recipe_seed = 0;
    std::uint64_t frames = 0;
    std::uint64_t max_frame_raw_bytes = 0;
    std::uint64_t raw_bytes = 0;  // sum of the frames' raw sizes
    std::uint64_t alias_files = 0; // ADR-0008 duplicates stored once
    std::uint64_t alias_bytes = 0;
    std::uint64_t trailer_stored_bytes = 0;
    std::uint64_t trailer_raw_bytes = 0;
};
// Reads only the header, the generation record and the index; every index check applies, the
// frames are not decoded.
[[nodiscard]] std::expected<ArchiveDescription, Error>
describe_archive(const std::filesystem::path &archive);

struct VerifySummary {
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::uint64_t frames = 0;
};
// Every index check, then every frame decoded and every file checked against its CRC32C. Needs
// no source directory.
[[nodiscard]] std::expected<VerifySummary, Error>
verify_archive(const std::filesystem::path &archive, std::stop_token stop = {});

struct ExtractSummary {
    std::uint64_t files = 0;
    std::uint64_t directories = 0; // every directory created, recorded empty ones included
    std::uint64_t bytes = 0;
    std::uint64_t frames = 0;
};
// Writes every file and recorded empty directory of the archive below a new directory
// `new_directory` (it must not exist; its parent must); files get their recorded modification
// time. Everything goes through safe output: a staging directory next to the target,
// files written exclusively and re-read against their CRC32C, the whole staged tree checked again
// (exact children, identities, sizes, checksums), then one rename without replacement. Any
// failure or cancellation removes what this run created and publishes nothing.
[[nodiscard]] std::expected<ExtractSummary, Error>
extract_archive(const std::filesystem::path &archive, const std::filesystem::path &new_directory,
                std::stop_token stop = {});
} // namespace seedarc::experimental
