// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The listing of an archive of another program (zip, 7z, tar, RAR ...) in the form the file table
// shows.

#include "seedarc/foreign_archive.hpp"
#include "seedarc/solid_archive.hpp"

#include <cstdint>

namespace seedarc::gui {

struct ForeignView {
    seedarc::experimental::ArchiveListing listing;
    std::uint64_t files = 0;
    std::uint64_t directories = 0;
    std::uint64_t skipped = 0; // links, devices and the like: listed, never written
    std::uint64_t encrypted = 0;
    std::uint64_t bytes = 0;
    bool allSizesKnown = true;
};

[[nodiscard]] ForeignView foreignView(const seedarc::experimental::ForeignListing &listing);

} // namespace seedarc::gui
