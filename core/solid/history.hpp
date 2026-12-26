// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Archive with history (ADR-0035): incremental snapshot state machine validation, bounded-memory
// O(M log N) per-generation path safety & clash checking, snapshot resolution at any generation,
// projection for extraction, and explicit refusal helpers for unsupported operations.
// Internal to libseedarc.

#include "seedarc/error.hpp"
#include "solid/container.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::experimental::solid {
struct ArchiveFile;

// Bounded-memory, frame-batched literal byte-for-byte comparison between archive entries.
// Each query specifies a `target` global entry index and priority-ordered `candidates` (each with
// matching `size > 0` and `crc`). Returns for each query the first candidate whose bytes are
// literally identical to `target`, or std::nullopt if none match.
struct ByteMatchQuery {
    std::uint32_t target = 0;
    std::vector<std::uint32_t> candidates;
};
[[nodiscard]] std::expected<std::vector<std::optional<std::uint32_t>>, Error>
match_archive_entries_batch(ArchiveFile &archive, std::span<const ByteMatchQuery> queries,
                            const std::stop_token &stop);
// One live file in a resolved snapshot. `path` points into the Index that produced the snapshot.
struct LiveFile {
    std::string_view path;
    std::uint64_t size = 0;
    std::int64_t modified = 0;
    std::uint32_t generation = 0;   // snapshot generation that put/updated this path
    std::uint32_t source_gen = 0;   // generation that physically stores the data
    std::uint32_t source_entry = 0; // 0-based index into source_gen's stored entries
    std::uint32_t global_entry = 0; // index into Index::entries
    std::uint32_t crc = 0;
    bool is_ref = false;
};

struct SnapshotView {
    std::uint32_t generation = 0;
    std::vector<LiveFile> files;                // sorted by path (byte order)
    std::vector<std::string> empty_directories; // sorted by path (byte order)
};

// Validates every ADR-0035 section 4.1 & 4.2 invariant over a history archive index:
// - generation 0 has empty deletions & refs; generation > 0 has at least one delta;
// - F_g, R_g, D_g, DelF_g, DelD_g strictly sorted in byte order; F_g ∩ R_g = ∅;
// - every H3 ref points to target_gen < g, target_entry < nfiles(target_gen), matching size & CRC,
//   and is not a no-op ref (same path, same underlying storage source, same modified time);
// - every deletion names a live file / live empty dir, not simultaneously re-put or implicitly
//   emptied by a child;
// - bounded-memory O(M log N) incremental path safety & clash validation over live files and
//   explicit empty directories (never materializing implicit ancestor directories);
// - sets `m.directories` to LiveEmptyDirs(G - 1) in byte order.
[[nodiscard]] std::expected<void, Error> check_history_index(Index &m);

// Resolves the live files and live empty directories at snapshot `at_gen` (0 <= at_gen < G) of a
// validated history archive index.
[[nodiscard]] std::expected<SnapshotView, Error> resolve_snapshot(const Index &m,
                                                                  std::uint32_t at_gen);

// Projects a validated history archive index onto snapshot `at_gen` so extraction (`pick`,
// `Staging`, `visit_files`) decodes only the physical frames needed for live files (including H3
// refs) and writes them at their live paths and modification times.
[[nodiscard]] std::expected<Index, Error> project_snapshot_index(const Index &m,
                                                                 std::uint32_t at_gen);

// Explicit refusal errors for operations that do not accept history archives (ADR-0035 §6.4–6.5).
[[nodiscard]] Error refuse_history_append();
[[nodiscard]] Error refuse_history_remove();
[[nodiscard]] Error refuse_history_splice();
[[nodiscard]] Error refuse_history_split_non_prefix();
[[nodiscard]] Error refuse_history_consolidate();
} // namespace seedarc::experimental::solid
