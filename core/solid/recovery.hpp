// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Recovery data of a version 2 archive (ADR-0033). EXPERIMENTAL like the version itself. A segment
// between an addition's additional record and its footer holds Reed-Solomon parity of everything
// from the addition's start (addition 0: the archive's) to the end of the additional record:
//
//   segment  table | parity | table                          for a percentage
//            table | parity / n | table | ... | table        for n volumes: n + 1 tables
//   table    "SARCRCV2" | its own offset (8) | which copy (2) | copies (2) | content length (4) |
//            CRC32C of the 24 bytes before (4) | the content, each 4096 bytes of it (the last ones:
//            what is left) with their CRC32C (4) behind
//   content  protected start (8), length (8) | block (4) | rows (4) | k (2) | m (2) | the footer
//            (44) | per block, data then parity, the first 16 bytes of its SHA-256
//
// Data block i is in slice i / rows and column i mod rows, parity block p in slice k + p / rows and
// column p mod rows; the last data block counts as filled up with zeros. A column survives the loss
// of any m of its k + m blocks. Internal to libseedarc.

#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::solid {
struct ArchiveSink;
struct ArchiveFile;

// How the bytes of an addition are cut. Sums stay far below 2^63: see max_protected_bytes.
inline constexpr std::uint64_t max_protected_bytes = std::uint64_t{1} << 50;
struct RecoveryLayout {
    std::uint64_t start = 0; // of what is protected
    std::uint64_t length = 0;
    std::uint32_t block = 0; // bytes
    std::uint32_t rows = 0;  // blocks of a slice, and so columns
    std::uint32_t k = 0;     // data slices
    std::uint32_t m = 0;     // parity slices
    std::uint32_t copies = 0;
    bool operator==(const RecoveryLayout &) const = default;

    [[nodiscard]] std::uint64_t data_blocks() const { return (length - 1) / block + 1; }
    [[nodiscard]] std::uint64_t parity_blocks() const { return std::uint64_t{m} * rows; }
    [[nodiscard]] std::uint64_t blocks() const { return data_blocks() + parity_blocks(); }
    [[nodiscard]] std::uint64_t content_bytes() const;
    [[nodiscard]] std::uint64_t table_bytes() const;
    // The parity blocks before table `copy`.
    [[nodiscard]] std::uint64_t parity_before(std::uint32_t copy) const {
        return parity_blocks() * copy / (copies - 1);
    }
    [[nodiscard]] std::uint64_t table_at(std::uint32_t copy) const {
        return start + length + copy * table_bytes() + parity_before(copy) * block;
    }
    [[nodiscard]] std::uint64_t segment_bytes() const {
        return copies * table_bytes() + parity_blocks() * block;
    }
    [[nodiscard]] std::uint64_t footer_at() const { return start + length + segment_bytes(); }
    // Blocks counted data first, then parity: where one is, how much of it there is (the last data
    // block may be short).
    [[nodiscard]] std::uint64_t block_at(std::uint64_t i) const;
    [[nodiscard]] std::uint32_t bytes_of(std::uint64_t i) const;
    // Whether recovery_layout() makes blocks this large only for as much data or parity.
    [[nodiscard]] bool plausible_block() const;
};
// For what lies in [start, start + length); the same on every machine. Fails for a setting that is
// out of range and for more than max_protected_bytes.
[[nodiscard]] std::expected<RecoveryLayout, Error>
recovery_layout(const RecoverySetting &setting, std::uint64_t start, std::uint64_t length);
// Of addition g, whose records have their places. Its setting must not be `none`.
[[nodiscard]] std::expected<RecoveryLayout, Error> layout_of(const Index &index, std::size_t g);

// The setting of a new addition: `wanted`, or `before` when there is none. For volumes the size is
// that of the volumes written, if any.
[[nodiscard]] std::expected<RecoverySetting, Error>
choose_recovery(const std::optional<Recovery> &wanted, const RecoverySetting &before,
                std::optional<std::uint64_t> volume_bytes);

// Parity and repaired blocks at hand: in memory, or in a file that is never published.
using Scratch = std::function<std::expected<SafeOutputFile, Error>()>;
inline constexpr std::uint64_t recovery_memory = std::uint64_t{256} << 20;
class Spill {
  public:
    // For `total` bytes; a file when they are more than `memory` and `scratch` is set.
    [[nodiscard]] static std::expected<Spill, Error> make(std::uint64_t total, std::uint64_t memory,
                                                          const Scratch &scratch);
    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    [[nodiscard]] std::expected<void, Error> append(std::span<const std::byte> bytes);
    [[nodiscard]] std::expected<void, Error> read(std::uint64_t offset, std::span<std::byte> to);

  private:
    std::uint64_t size_ = 0;
    std::vector<std::byte> bytes_;
    std::optional<SafeOutputFile> file_;
};

using BlockHash = std::array<std::byte, 16>;
// Of a block, filled up with zeros to `whole` bytes.
[[nodiscard]] BlockHash block_hash(std::span<const std::byte> bytes, std::uint32_t whole);

// The tables. The content without its check values; a table with them.
[[nodiscard]] std::vector<std::byte> table_content(const RecoveryLayout &l,
                                                   std::span<const std::byte> footer,
                                                   std::span<const BlockHash> hashes);
[[nodiscard]] std::vector<std::byte> table(const RecoveryLayout &l, std::uint32_t copy,
                                           std::span<const std::byte> content);
inline constexpr std::size_t table_head_bytes = 28;
inline constexpr std::size_t table_page_bytes = 4096;
inline constexpr std::size_t content_head_bytes = 72;
struct TableHead {
    std::uint32_t copy = 0;
    std::uint32_t copies = 0;
    std::uint64_t content_bytes = 0;
};
// A head that checks and says it lies at `offset`.
[[nodiscard]] std::optional<TableHead> read_table_head(std::span<const std::byte> head,
                                                       std::uint64_t offset);
// What the front of a content says, if it can be.
[[nodiscard]] std::optional<RecoveryLayout> read_content_head(std::span<const std::byte> content,
                                                              std::uint32_t copies);

// Writes the segment of `layout`, whose protected bytes `out` has written last; `footer` is what
// will follow it.
[[nodiscard]] std::expected<void, Error> write_recovery(const ArchiveSink &out,
                                                        const RecoveryLayout &layout,
                                                        std::span<const std::byte> footer,
                                                        const std::stop_token &stop,
                                                        std::uint64_t memory = recovery_memory);
// The segment of `layout`: the tables against each other and the archive, every block against its
// hash.
[[nodiscard]] std::expected<void, Error>
check_recovery(const ReadAt &read, const RecoveryLayout &layout, const std::stop_token &stop);

// Everything of index's last addition behind its frames: records, recovery data if its setting says
// so, footer; then ArchiveSink::end_addition. index.trailer_offset is set to where the archive ends
// now. In an archive that goes out encrypted the addition itself gets no recovery data: that comes
// around what is sealed.
[[nodiscard]] std::expected<void, Error> write_addition_end(const ArchiveSink &out, Index &index,
                                                            const std::stop_token &stop,
                                                            std::uint64_t memory = recovery_memory);

// The recovery data of every addition: the tables against each other and the archive, every block
// against its hash. Says nothing about the files, which visit_archive checks.
[[nodiscard]] std::expected<void, Error> check_recovery_data(ArchiveFile &archive,
                                                             const std::stop_token &stop);
} // namespace seedarc::experimental::solid
