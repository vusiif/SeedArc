// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// What extract's selection and list compute from a checked index, apart from any file: kept
// here so the fuzz target reaches them with in-memory archives (REV-002 3.3 item 9). Internal to
// libseedarc.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"

#include <expected>
#include <span>
#include <string>
#include <vector>

namespace seedarc::experimental::solid {
// What a selection picks: one flag per entry, per recorded empty directory and per frame.
struct Pick {
    std::vector<char> files;
    std::vector<char> directories;
    std::vector<char> frames;
};
// Every path in `paths` must name an entry, an empty directory, or a directory above some
// (trailing '/' ignored); none picks everything.
[[nodiscard]] std::expected<Pick, Error> pick(const Index &index,
                                              std::span<const std::string> paths);

// The files and empty directories of `index`, as list_archive reports them. For a history archive,
// defaults to the latest snapshot unless `at_generation` is given.
[[nodiscard]] std::expected<ArchiveListing, Error>
listing_of(const Index &index, std::optional<std::uint32_t> at_generation = std::nullopt);
} // namespace seedarc::experimental::solid
