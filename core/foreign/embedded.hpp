// SPDX-License-Identifier: GPL-3.0-or-later
// An archive that does not start at the first byte of its file (ADR-0023, FMT-003): an image with
// an archive appended (图种, "copy /b picture.jpg + files.zip"), a self-extractor, other data in
// front. Nothing here includes 7-Zip or unrarun: the caller reads the file.
#pragma once

#include "seedarc/error.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>

namespace seedarc::experimental::foreign {
struct Embedded {
    enum class Kind { zip, seven_zip, rar5, rar_old };
    Kind kind = Kind::zip;
    // The first byte of the archive; the bytes before it are not part of it.
    std::uint64_t start = 0;
};

// Reads up to out.size() bytes at an offset of the file (fewer only at its end).
using ReadAt =
    std::function<std::expected<std::size_t, Error>(std::uint64_t, std::span<std::byte>)>;

// Where the archive of a file of `size` bytes starts, when none starts at byte 0 (`head` is the
// file's first bytes, as the format check saw them). In order:
//  - zip: from the end-of-central-directory record, which must end the file; the archive starts
//    where its own offsets say, and a local header must be there. No limit on the prefix: only
//    the last 64 KiB and a few headers are read.
//  - 7z, RAR 5, older RAR: the first signature in the first `max_prefix` bytes that also passes a
//    header check (7z: the start header's CRC and an end inside the file; RAR 5: the main
//    header's CRC; older RAR: a main header after the marker). Read once, in 1 MiB pieces.
// A SeedArc archive is never searched: its contents may hold other archives.
[[nodiscard]] std::expected<std::optional<Embedded>, Error>
find_embedded(const ReadAt &read_at, std::uint64_t size, std::span<const std::byte> head,
              std::uint64_t max_prefix, std::stop_token stop);
} // namespace seedarc::experimental::foreign
