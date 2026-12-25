// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The index of an archive made of whole generations of other archives (ADR-0020), apart from any
// file, so the fuzz target reaches it with in-memory archives. Internal to libseedarc.

#include "seedarc/error.hpp"
#include "solid/container.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace seedarc::experimental::solid {
// One generation of a checked index (parse_index accepted it).
struct GenerationRef {
    const Index *index = nullptr;
    std::uint32_t generation = 0;
};
// The new archive's generations, entries and frames, laid out from the header on in the order
// given and renumbered from 0: each GEN body keeps every byte but its first 16 (its offset,
// index and first file, rewritten); each frame keeps its stored and raw sizes and group and moves
// with its generation; each entry keeps everything but its first frame's number. Sets
// trailer_offset (where the trailer will start) and trailer_level (the last generation's
// recipe's). Leaves the empty directories to the caller. Refuses (resource_limit) more files
// than max_archive_files or more frames than a u32 counts; sums of offsets are checked.
// Version 2 (all parts must be of one version): there are no bodies, facts and additions move
// too, each with the empty directories it brought, and offsets count the frames only, since what
// lies between them is made anew when written; `directories` is set.
[[nodiscard]] std::expected<Index, Error> moved_index(std::span<const GenerationRef> parts);

// Version 2, additions of several archives put together: takes from each addition the empty
// directories that are recorded before it or have something below them by then, and sets
// `directories`. Returns the additions after the first that are left with nothing at all.
[[nodiscard]] std::vector<std::uint32_t> settle_directories(Index &moved);

// ADR-0020 item 5, some generations of one archive chosen: of the `recorded` empty directories,
// those not at the top level whose top-level directory holds a file of `moved`.
[[nodiscard]] std::vector<std::string> split_directories(const Index &moved,
                                                         std::span<const std::string> recorded);

// Every addition of an archive of version 2 as it is, its recovery data included, encrypted with
// another password or not at all: for encrypt_archive and decrypt_archive, since recovery data
// lies inside an archive that is not encrypted and outside what is sealed.
struct Resealing {
    std::optional<std::string_view> password; // unset: not encrypted
    std::optional<bool> padding;              // unset: as each addition has it
    EncryptWith with;
};
[[nodiscard]] std::expected<GenerationsSummary, Error>
reseal_archive(const std::filesystem::path &archive, const std::filesystem::path &output,
               const std::optional<std::string> &password, const Resealing &to,
               const ProgressCallback &on_progress, std::stop_token stop);

// Overwrites the first 16 bytes of a GEN body: its own offset, generation index and first file.
void patch_body(std::vector<std::byte> &body, std::uint64_t offset, std::uint32_t generation,
                std::uint32_t first_file);
} // namespace seedarc::experimental::solid
