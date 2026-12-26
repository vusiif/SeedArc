// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Reading a solid recipe archive from a file (port plan P2, from research append4_decode.hpp):
// the index first (every check of container.hpp), then frames one at a time, each file checked
// against its CRC32C. One frame is held at a time, or a bounded few when frames are decoded in
// parallel (DecodeOptions). Internal to libseedarc.

#include "seedarc/error.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/progress.hpp"
#include "solid/volumes.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::solid {
// An archive read from a file, or from bytes in memory (the fuzz target; `memory` must outlive it).
struct ArchiveFile {
    std::ifstream stream;
    std::span<const std::byte> memory;
    bool in_memory = false;
    std::optional<VolumeSet> volumes; // instead of the two (ADR-0031): the archive they hold
    ReadAt other;                     // instead of all three: whatever gives the bytes (repair)
    // Of `other`: ranges that are missing and read as zeros, in order (salvage).
    std::vector<std::pair<std::uint64_t, std::uint64_t>> holes{};
    std::uint64_t size = 0;
    std::uint64_t unfinished = 0; // bytes behind `size` of an append in place that is not finished
    Index index;
};
// A version 2 archive whose end does not check, with the marker of an append in place beside it, is
// read as it was before that append (ADR-0030 section 6.2); the file is not changed.
[[nodiscard]] std::expected<ArchiveFile, Error> open_archive(const std::filesystem::path &path);
// Any volume of an archive in volumes stands for all of them.
// The file alone, its index neither read nor needed (salvage). Volumes may be missing or damaged
// then: what is not there reads as zeros. It may be encrypted.
[[nodiscard]] std::expected<ArchiveFile, Error>
open_without_index(const std::filesystem::path &path);
// The same undamaged; `count` as for open_volumes.
[[nodiscard]] std::expected<ArchiveFile, Error>
open_outer(const std::filesystem::path &path, std::optional<std::uint32_t> count = std::nullopt);
[[nodiscard]] std::expected<bool, Error> holds_encrypted(ArchiveFile &archive);
[[nodiscard]] ArchiveFile bytes_without_index(std::span<const std::byte> bytes);
// An archive of `size` bytes that `read` gives; one thread at a time calls it.
[[nodiscard]] std::expected<ArchiveFile, Error> open_archive_read(ReadAt read, std::uint64_t size);
[[nodiscard]] std::expected<ArchiveFile, Error>
open_archive_bytes(std::span<const std::byte> bytes);
[[nodiscard]] std::expected<ArchiveFile, Error>
open_volume_bytes(std::span<const std::span<const std::byte>> volumes);
// As open_without_index: volumes may be missing.
[[nodiscard]] std::expected<ArchiveFile, Error>
volume_bytes_without_index(std::span<const std::span<const std::byte>> volumes);
// Reads ranges of the archive, which must outlive it. Not while other threads read frames.
// Whether `path` is a file of an archive in volumes; false when it cannot be read.
[[nodiscard]] bool is_in_volumes(const std::filesystem::path &path);
// The archive in volumes 1 to `count` (default: all there are), whatever a marker says.
[[nodiscard]] std::expected<ArchiveFile, Error>
open_volumes(const std::filesystem::path &path, std::optional<std::uint32_t> count = std::nullopt);
[[nodiscard]] ReadAt reader_of(ArchiveFile &archive);
// For going through an archive `step` bytes at a time: `base`, or where the next block with
// anything in it starts when the whole one at `base` lies in one of the `gaps` (ascending). A
// volume's head can claim any place, so the gaps may be too large to go through.
[[nodiscard]] std::uint64_t past_gap(std::span<const std::pair<std::uint64_t, std::uint64_t>> gaps,
                                     std::uint64_t base, std::uint64_t step);
// What there is of the range, which need not lie in the archive; zeros for what is missing or
// cannot be read, sector by sector. Throws std::bad_alloc.
[[nodiscard]] std::vector<std::byte> read_or_zeros(ArchiveFile &archive, std::uint64_t offset,
                                                   std::uint64_t size);
// How many of the `size` bytes at `offset` there are before the archive's end or a missing volume.
[[nodiscard]] std::uint64_t bytes_there(const ArchiveFile &archive, std::uint64_t offset,
                                        std::uint64_t size);

// Where a call's bytes lie in the file: most files come whole in one call; a split file comes in
// one call per frame, in order. `last` marks the final call of a file, made only after the file's
// CRC32C has been checked over all of its bytes.
struct Piece {
    std::uint64_t offset = 0;
    bool last = true;
    // The decoded frame the bytes lie in. A caller may keep it to use the bytes after `each`
    // returns (parallel extraction writes them on other threads, DES-003 P2).
    std::shared_ptr<const std::vector<std::byte>> frame;
};
// Every frame in order, decoded; every file in it checked. `each` sees each entry with its bytes
// (aliases included, in archive order within the frame). A split file's earlier pieces reach
// `each` before its checksum can be checked: a caller writing them must not publish the file
// until the last piece arrives.
using VisitFile =
    std::function<std::expected<void, Error>(const Entry &, std::span<const std::byte>, Piece)>;
// Optional: called once per frame, in order, with the frame's stored bytes, after the frame has
// decoded and `each` has seen its files (append copies old frames this way, P7). As with `each`,
// a split file's checksum is known only at its last frame.
using VisitStored =
    std::function<std::expected<void, Error>(std::size_t frame, std::span<const std::byte> stored)>;
// How many frames visit_files decodes at once (DES-003 P1). With jobs = 1 it reads, decodes and
// hands over one frame at a time. With more, one thread at a time reads frames in order, up to
// `jobs` threads decode them and hash their whole files, and `each` / `on_stored` still run on
// the calling thread strictly in frame order: the calls, their order and the first error reported
// are the same for every thread count. `memory_budget`, when set, bounds the frames held at once
// (stored plus raw bytes of the largest wanted frame, per frame); a small budget means fewer
// threads, never a failure.
inline constexpr std::size_t max_decode_jobs = 16;
struct DecodeOptions {
    std::size_t jobs = 1; // 1..max_decode_jobs; other values are clamped
    std::optional<std::uint64_t> memory_budget;
    // Shows the files being decoded and counts part of an LZMA2 frame before `each` sees its
    // files; `each` adds the real bytes. The phase's total must be what `each` adds.
    ProgressReporter *progress = nullptr;
    // The entries `each` counts; unset: all of them. Called on any thread.
    std::function<bool(const Entry &)> counted;
};
// `jobs` and `budget` as the public options give them: an unset budget with more than one job
// becomes half of the memory this process may use (none when that is unknown).
[[nodiscard]] DecodeOptions decode_options(std::size_t jobs, std::optional<std::uint64_t> budget);
// The decoding threads visit_files uses for the frames `order`: options.jobs, at most one per
// frame, and with a memory budget only as many as fit, each frame counted with its decoder's
// own state (codec::solid_decoder_memory).
[[nodiscard]] std::size_t decode_workers(const Index &m, const std::vector<std::size_t> &order,
                                         const DecodeOptions &options);
// `wanted`, when not empty, has one flag per frame: frames whose flag is 0 are neither read nor
// decoded (a split file's frames must be all wanted or all not).
[[nodiscard]] std::expected<void, Error> visit_files(ArchiveFile &archive, const VisitFile &each,
                                                     std::stop_token stop,
                                                     const VisitStored &on_stored = {},
                                                     std::span<const char> wanted = {},
                                                     const DecodeOptions &options = {});
// Salvage: every frame read and decoded by itself, whatever the others do. Returns one flag per
// entry: 1 when all its bytes are there and check. A split file with `piece_crc` for its frames
// (one per frame of the index) is checked piece by piece instead, and its entry gets the CRC32C of
// the whole. Fails only when cancelled or out of memory.
[[nodiscard]] std::expected<std::vector<char>, Error>
check_entries_alone(ArchiveFile &archive, std::span<const std::optional<std::uint32_t>> piece_crc,
                    const std::stop_token &stop);
// On-demand single-frame decoder (reuses visit_files' SHA-256, x86 unfiltering, and single-frame
// CRC32C checks). Holds no decoded frames itself, letting callers bound peak memory explicitly.
class FrameDecoder {
  public:
    explicit FrameDecoder(ArchiveFile &archive);
    [[nodiscard]] std::expected<std::shared_ptr<const std::vector<std::byte>>, Error>
    decode(std::size_t frame, const std::stop_token &stop);

  private:
    ArchiveFile &archive_;
    std::vector<std::vector<const Entry *>> members_;
    std::vector<std::uint32_t> owner_;
};

// Every frame as visit_files does, then the front tables of a format version 2 archive against
// the index: the whole archive checked.
[[nodiscard]] std::expected<void, Error> visit_archive(ArchiveFile &archive, const VisitFile &each,
                                                       std::stop_token stop,
                                                       const VisitStored &on_stored = {},
                                                       const DecodeOptions &options = {});
} // namespace seedarc::experimental::solid
