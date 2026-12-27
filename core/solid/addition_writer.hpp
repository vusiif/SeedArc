// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Writing a version 2 archive of several additions in one go (ADR-0030): additions of other
// archives copied without recompressing (splice, split, remove), new ones in between (remove).
// Internal to libseedarc and the fuzz target.

#include "seedarc/error.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/pack.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <stop_token>
#include <string>
#include <vector>

namespace seedarc::experimental::solid {
// One addition of an archive to copy, and the empty directories it brings in the new one.
struct AdditionCopy {
    std::uint32_t generation = 0;
    std::vector<std::string> directories;
    bool content_only = false;  // without its note, time, front tables and change log
    RecoverySetting recovery{}; // of the copy, whatever the addition had
    bool padded = false;        // when the new archive is encrypted
    // Plain format version 2 archives (ADR-0037): default false so split/splice/strip drop logs.
    bool keep_change_log = false;
    bool drop_added_time = false; // strip --only-log: drop item 1 and item 4, keep note/tables
    std::optional<ChangeLog> override_change_log{}; // remove: write planned change log
    // History archives (ADR-0035): when true, override deleted_files / deleted_dirs / refs instead
    // of copying the source addition's lists verbatim (used by consolidate --keep-last N & erase).
    bool override_history = false;
    std::vector<std::string> deleted_files{};
    std::vector<std::string> deleted_dirs{};
    std::vector<CrossRef> refs{};
};

class AdditionWriter {
  public:
    // `out` holds the header, which belongs to the first addition: what it is to be
    // sealed with, `out` was told before the header. `index` (version 2, no generation yet)
    // describes what is written. Both must outlive this object.
    AdditionWriter(ArchiveSink out, Index &index) : out_(std::move(out)), index_(index) {}

    // Writes the end of the last addition of the index, if there is one: call before adding a
    // generation to the index by other means. finish_archive writes the end of the last one.
    [[nodiscard]] std::expected<void, Error> next(const std::stop_token &stop = {});

    // The additions `parts` (ascending) of `from`, one after the other: stored bytes as they are
    // once each frame has decoded and its files have checked (each also goes to `each`), notes and
    // times kept, front tables written again for the new places where there were some (none of the
    // three for a part that is content_only).
    [[nodiscard]] std::expected<void, Error>
    copy(ArchiveFile &from, std::vector<AdditionCopy> parts, const VisitFile &each,
         const std::stop_token &stop, const DecodeOptions &options);

  private:
    [[nodiscard]] std::expected<void, Error> begin(const Index &from, AdditionCopy part,
                                                   const std::stop_token &stop);

    ArchiveSink out_;
    Index &index_;
};
} // namespace seedarc::experimental::solid
