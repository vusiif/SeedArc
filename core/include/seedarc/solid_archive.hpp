// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Solid recipe archives (port plan P2, docs/core-port-plan.md). EXPERIMENTAL and not frozen: the
// bytes are the research tool's container v4 revision 5 with seed mapping revision 3 (ADR-0006
// and its amendments), one generation, Seed representation, compressed trailer (ADR-0010). The
// format revision of plan step P6 will change them; nothing here is a compatibility promise yet.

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
// Input bounds of this experimental revision (the research tool's): at most max_solid_files
// files and max_solid_input_bytes of file data. P6 makes them configurable.
inline constexpr std::uint64_t max_solid_files = 200'000;
inline constexpr std::uint64_t max_solid_input_bytes = std::uint64_t{1} << 30;

// ADR-0013 amendment 1: a preference tier names a recipe (recorded in the archive) and a run
// default (never recorded, never changes the bytes). The archive records only the recipe.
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
    std::uint32_t recipe_seed = 0;
    std::uint64_t files = 0;
    std::uint64_t input_bytes = 0;
    std::uint64_t archive_bytes = 0;
    std::uint64_t frames = 0;
    std::uint64_t max_frame_raw_bytes = 0;
    JobsReport jobs;
};

// Packs the regular files below the directory `input` into a new archive `output` (never
// replaced). Directories are not recorded (an empty directory is lost); symbolic links, junctions
// and other reparse points are refused. Every frame is decoded and compared with its input right
// after it is encoded, the index is checked with the reader's own checks, and the file is re-read
// against its checksum before it is published; any failure leaves no output.
[[nodiscard]] std::expected<PackSummary, Error>
pack_tree(const std::filesystem::path &input, const std::filesystem::path &output,
          const PackOptions &options, std::stop_token stop = {});

struct ArchiveDescription {
    std::uint64_t archive_bytes = 0;
    std::uint64_t files = 0;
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
    std::uint64_t directories = 0; // created to hold the files (empty ones are not recorded)
    std::uint64_t bytes = 0;
    std::uint64_t frames = 0;
};
// Writes every file of the archive below a new directory `new_directory` (it must not exist; its
// parent must). Everything goes through safe output: a staging directory next to the target,
// files written exclusively and re-read against their CRC32C, the whole staged tree checked again
// (exact children, identities, sizes, checksums), then one rename without replacement. Any
// failure or cancellation removes what this run created and publishes nothing.
[[nodiscard]] std::expected<ExtractSummary, Error>
extract_archive(const std::filesystem::path &archive, const std::filesystem::path &new_directory,
                std::stop_token stop = {});
} // namespace seedarc::experimental
