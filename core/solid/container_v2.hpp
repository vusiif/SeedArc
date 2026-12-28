// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The bytes of a SeedArc solid archive, format version 2 (ADR-0030). EXPERIMENTAL: not frozen, a
// later build may refuse what this one writes. The frames are those of version 1 for the same
// Seed; only the container around them is new:
//
//   header (32) | addition 0 | addition 1 | ...
//   addition  ([front table record] frame)* | content index record | additional record |
//             [recovery data, solid/recovery.hpp] | footer (44)
//
//   header    "SEEDARC1", then u32 LE: format version 2, flags (bit 0: experimental), three
//             zeros, CRC32C of the 28 bytes before
//   record    tag (8) | its own offset (8) | raw length (4) | stored length (4) | one Zstandard
//             frame | CRC32C of everything before (4). Tags "SARCFTB2", "SARCIDX2", "SARCAUX2".
//   footer    its own offset (8) | the additional record's offset (8) and size (4) | flags (4) |
//             features (8; bit 0: recovery data in this addition or one before) | CRC32C of the
//             32 bytes before (4) | "SARCEND2"
//
// The content index holds only what belongs to its own addition, and no archive offsets. The
// fingerprints chain over the raw content indexes:
//   F(i) = SHA-256("SARCFP02" | F(i - 1), or 32 zero bytes | content(i)).
// Front tables, the time an addition was made and its note are in the other records, so they
// never change a fingerprint. An addition appended to an archive leaves every older byte as it is.
// The model is container.hpp's Index, with `facts` and `additions`. Internal to libseedarc.

#include "codec/sha256.hpp"
#include "seedarc/error.hpp"
#include "solid/container.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <string_view>
#include <vector>

namespace seedarc::experimental::solid {
inline constexpr std::uint32_t format_version_2 = 2;
inline constexpr std::size_t footer_v2_bytes = 44;
inline constexpr std::size_t record_v2_overhead = 28;
inline constexpr std::size_t max_note_bytes = 65536;
// ADR-0037: change log limits (item type 4 in SARCAUX2).
inline constexpr std::size_t max_change_log_targets = 100;
inline constexpr std::size_t max_change_log_target_bytes = std::size_t{16} << 10;
inline constexpr std::size_t max_change_log_entries = 256;
inline constexpr std::size_t max_change_log_addition_bytes = std::size_t{256} << 10;
inline constexpr std::size_t max_change_log_archive_bytes = std::size_t{4} << 20;
// Reader limits (ADR-0030 section 8): the raw content indexes and additional records together,
// and every path written out in full.
inline constexpr std::uint64_t max_metadata_raw = max_trailer_raw;
inline constexpr std::uint64_t max_path_bytes_total = std::uint64_t{256} << 20;
// Front tables by default from this average file size on (ADR-0030 G2).
inline constexpr std::uint64_t front_table_average = 32768;

// `size` bytes at `offset` of the archive.
using ReadAt = std::function<std::expected<std::vector<std::byte>, Error>(std::uint64_t offset,
                                                                          std::uint64_t size)>;

// ---- writing --------------------------------------------------------------------------------
[[nodiscard]] std::array<std::byte, header_bytes> header_v2();
// The same around an encrypted archive (encryption.hpp): flag bit 2.
[[nodiscard]] std::array<std::byte, header_bytes> header_v2_encrypted();
// What the recipe says about a frame (sha256 left zero). It does not say whether a photo was
// recompressed: `jpeg_blocks`, its 8 x 8 blocks, is 0 for one stored as it is (ADR-0038).
[[nodiscard]] FrameFacts frame_facts(const RecipeFields &recipe, std::uint8_t group,
                                     std::uint64_t raw, std::uint32_t jpeg_blocks = 0) noexcept;

// The files in each of a generation's frames, aliases included, in archive order; a split file is
// in every one of its frames. The entries' frame numbers count from `first_frame`. Keeps pointers
// into `entries`.
class FrameFiles {
  public:
    FrameFiles(std::span<const Entry> entries, std::uint32_t first_frame, std::size_t frames);
    [[nodiscard]] std::vector<const Entry *> of(std::size_t frame) const; // 0-based

  private:
    std::uint32_t first_frame_;
    std::vector<std::vector<const Entry *>> at_first_; // each file at its first frame
    std::vector<std::uint32_t> owner_;                 // the first frame of the split file here
};

// The front table record of frame `frame` (0-based) of generation `g`, to lie at `offset`, right
// before the frame. `piece_crc`: the CRC32C of the frame's bytes when it is a piece of a split
// file.
[[nodiscard]] std::expected<std::vector<std::byte>, Error>
front_table_record(std::uint64_t offset, std::uint32_t g, const Recipe &recipe,
                   std::uint32_t first_frame, std::uint32_t frame, const Frame &f,
                   const FrameFacts &facts, std::span<const Entry *const> files,
                   std::uint32_t piece_crc);

// The end of the last generation of `index`: content index, additional record and footer, from
// index.trailer_offset on; recovery data, if the setting asks for it, belongs before the footer
// (write_addition_end, recovery.hpp). Everything else of the generation and its Addition must be
// set; this fills in the addition's places and fingerprint.
[[nodiscard]] std::expected<std::vector<std::byte>, Error> addition_tail(Index &index);

// Whether the content indexes stay within what a reader takes, with `new_frames` frames in the last
// generation, whose own are not in `index` yet. For refusing before anything is compressed; the
// writer checks the finished records again.
[[nodiscard]] std::expected<void, Error> check_content_size(const Index &index,
                                                            std::uint64_t new_frames);

// ---- reading --------------------------------------------------------------------------------
[[nodiscard]] bool is_version_2(std::span<const std::byte> header) noexcept;
// Whether a header whose checksum fits says that the archive is encrypted.
[[nodiscard]] bool is_encrypted(std::span<const std::byte> header) noexcept;
// The refusal of whatever cannot read an encrypted archive.
[[nodiscard]] Error encrypted_not_supported();
// Every addition's records, each checked against itself, its neighbours, the fingerprints and the
// rules version 1 has for entries, frames and paths. Front tables and frames are not read.
[[nodiscard]] std::expected<Index, Error> read_index_v2(const ReadAt &read, std::uint64_t size);
// The raw additional record of an addition read_index_v2 or addition_tail placed.
[[nodiscard]] std::expected<std::vector<std::byte>, Error>
additional_record(const ReadAt &read, const Addition &addition);
// Every front table must say exactly what the index says. `piece_crc`: per frame of the archive
// the CRC32C of its bytes when it is a piece of a split file.
[[nodiscard]] std::expected<void, Error>
check_front_tables(const ReadAt &read, const Index &index, std::span<const std::uint32_t> piece_crc,
                   const std::stop_token &stop);
[[nodiscard]] bool valid_note(std::string_view note);
// Serialized byte sizes of item type 4 payload (0 when log.empty()).
[[nodiscard]] std::uint64_t change_log_entry_bytes(const ChangeLogEntry &entry) noexcept;
[[nodiscard]] std::uint64_t change_log_bytes(const ChangeLog &log) noexcept;

// ---- salvage (ADR-0030 section 7): single records of a damaged archive ----------------------
enum class RecordKind : std::uint8_t { front_table, content_index, additional, footer };
// `head`: the bytes at `offset` of an archive of `size` bytes, record_v2_overhead or more of them.
// A record that says it lies exactly there and fits: its kind and whole length. Nothing else is
// checked yet; footers are not found this way.
struct RecordHead {
    RecordKind kind = RecordKind::front_table;
    std::uint64_t bytes = 0;
};
[[nodiscard]] std::optional<RecordHead> record_head_at(std::span<const std::byte> head,
                                                       std::uint64_t offset, std::uint64_t size);
// The checksum of a whole record found that way.
[[nodiscard]] bool record_intact(std::span<const std::byte> record);
// A valid footer that says it lies at `offset`.
[[nodiscard]] bool footer_intact(std::span<const std::byte> footer, std::uint64_t offset);
// Whether a valid footer at `offset` has feature_history set.
[[nodiscard]] bool footer_has_history(std::span<const std::byte> footer, std::uint64_t offset);
// Additional record place and flags extracted from an intact footer at `offset`.
struct LoneFooterInfo {
    std::uint64_t aux_offset = 0;
    std::uint32_t aux_bytes = 0;
    bool recovery = false;
    bool history = false;
};
[[nodiscard]] std::optional<LoneFooterInfo> read_lone_footer_info(std::span<const std::byte> footer,
                                                                  std::uint64_t offset);

// What salvage may still expand: raw records, paths written out in full, and change logs.
struct SalvageBudget {
    std::uint64_t metadata = max_metadata_raw;
    std::uint64_t paths = max_path_bytes_total;
    std::uint64_t change_log = max_change_log_archive_bytes;
};

// Generation number and prior content-index places extracted from a lone SARCAUX2 record (for
// ADR-0035 §7.2 authoritative generation ID recovery during salvage).
struct LoneAuxInfo {
    std::uint32_t number = 0;
    std::uint64_t index_offset = 0;
    std::uint32_t index_bytes = 0;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> before_indexes; // [g] = {offset, bytes}
};
[[nodiscard]] std::expected<LoneAuxInfo, Error>
read_lone_aux_info(std::span<const std::byte> aux_record, std::uint64_t offset,
                   SalvageBudget &budget);
// A front table by itself. The files' `frame` is the piece this frame holds of them, `frames` how
// many there are, and `crc` the CRC32C of that piece (the whole file when there is one).
struct FrontTable {
    std::uint32_t generation = 0;
    std::uint32_t number = 0; // of the frame in its generation
    Recipe recipe;
    Frame frame; // without offset
    FrameFacts facts;
    std::vector<Entry> files;
};
[[nodiscard]] std::expected<FrontTable, Error>
read_front_table(std::span<const std::byte> record, std::uint64_t offset, SalvageBudget &budget);
// One addition by itself, as an index of one generation. With its additional record (else empty)
// the frames have their offsets and the generation its start; without, the offsets are 0.
[[nodiscard]] std::expected<Index, Error> read_lone_addition(std::span<const std::byte> record,
                                                             std::uint64_t offset,
                                                             std::span<const std::byte> aux_record,
                                                             SalvageBudget &budget);
} // namespace seedarc::experimental::solid
