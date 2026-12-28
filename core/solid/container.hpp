// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The bytes of a SeedArc solid archive, format version 1 (port plan P6, ADR-0014; generations
// P7, ADR-0016). FROZEN with seed mapping revision 4 (ADR-0017): every frozen version-1 archive
// must stay decodable (tests/golden/v1); changing what any byte below means, or narrowing the
// reader limits below, needs a new format version and the owner's approval (AGENTS section 3,
// level C). It keeps the shape of the research tool's container
// v4 revision 5 (P2) with its own magic, files larger than a frame split over frames of their
// own, file modification times, empty directories and appended generations:
//
//   header (32) | GEN 0 | its frames | GEN 1 | its frames | ... | trailer | footer (24)
//
//   header   "SEEDARC1", then u32 LE: format version 1, flags 0 (frozen; flag 1 marked the
//            pre-freeze experimental archives, now refused), trailer Zstandard level, then three
//            reserved zero u32
//   record   "SARCGEN1" | body length (4) | body | CRC32C(body) (4); the body starts with the
//            record's own offset (8)
//   GEN body offset (8) | generation index (4) | its first file (4) | mapping revision 4/5/6 (2) |
//            4 (2) | canonical Seed (4) | key count (4) | keys: text, group id (1) | group count
//            (4) | per group 16 zero bytes (no dictionaries)
//   trailer  u64 raw length | one Zstandard frame of the raw trailer (ADR-0010)
//   raw      CRC32C(header) (4) | files (4) | generations G (4) | per generation: GEN offset
//            (8), files up to and including it (4), body length (4), GEN body | per file: text
//            path, size (8), first frame (4), offset in frame (8), frame count (4), CRC32C (4),
//            modified (8, signed nanoseconds since 1970 UTC) | frames (4) | per frame: offset
//            (8), stored (8), raw (8), generation (4), group (1) | empty directories (4) | per
//            directory: text path
//   footer   trailer offset (8) | trailer size (4) | CRC32C(trailer) (4) | "SARCEND1"
//
// Text: u16 LE length, then the bytes. Integers are little-endian. Each generation has its own
// recipe and grouping and holds the files from its first file up to the next generation's; its
// frames follow its GEN record back to back, and the next GEN record (or the trailer) follows
// its last frame. Generations after the first add at least one file; a path appears once in the
// whole archive; dedup aliases stay inside one generation. A file larger than the generation's
// frame limit closes the open frame of its group and fills frame-limit-sized frames of its own
// (the last one shorter); every other file has a frame count of 1. Only directories with
// nothing below them are listed, in byte order, for the whole archive. The header's trailer
// level is the last generation's. The reader accepts exactly this shape: other versions, flags,
// gaps between records and frames or anything after them are refused. The reader limits below
// are the smallest range every later reader must accept (ADR-0017 item 4): they may grow, never
// shrink. The model below (Index) also holds a format version 2 archive (ADR-0030), whose bytes
// container_v2.hpp defines. Internal to libseedarc.

#include "codec/sha256.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/recipe.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::experimental::solid {
inline constexpr std::uint32_t format_version = 1;
inline constexpr std::size_t header_bytes = 32;
inline constexpr std::size_t footer_bytes = 24;
inline constexpr std::size_t record_overhead = 16;
inline constexpr std::size_t max_record_body = std::size_t{1} << 24;
inline constexpr std::size_t max_path_bytes = 4096;
inline constexpr std::uint64_t max_frame_raw = std::uint64_t{1} << 30;
inline constexpr std::uint64_t max_trailer_raw = std::uint64_t{256} << 20;
// Trailer levels: the writer takes the recipe's level (solid::trailer_level, part of the seed
// mapping); the reader takes any level 1-22 from the header, and decoding does not
// depend on it.
inline constexpr std::uint32_t trailer_zstd_level = default_trailer_level;
inline constexpr std::uint32_t max_trailer_level = 22;
inline constexpr std::uint32_t max_generations = 1024;
// ADR-0022 (mapping revision 6): reserved frame and entry group id for uncompressed store frames.
// Sits outside the GEN record's 0..max_groups-1 compressed group table.
inline constexpr std::uint8_t store_group = 0xff;
// ADR-0038 (mapping revision 9, version 2 only): the frames of single photos, outside the table
// too.
inline constexpr std::uint8_t jpeg_group = 0xfe;

// A frame's stored size never exceeds this for its raw size (both codecs store incompressible
// data with little framing); the reader refuses more before it allocates anything.
[[nodiscard]] constexpr std::uint64_t max_frame_stored(std::uint64_t raw) noexcept {
    return raw + raw / 16 + (std::uint64_t{1} << 20);
}
// The largest stored trailer the reader reads (the compressed form of max_trailer_raw bytes).
inline constexpr std::uint64_t max_trailer_stored =
    max_trailer_raw + max_trailer_raw / 128 + (1U << 20);

// ---- little-endian fields ------------------------------------------------------------------
inline void put(std::vector<std::byte> &out, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xff));
    }
}
struct Reader {
    std::span<const std::byte> bytes;
    std::size_t at = 0;
    std::optional<std::uint64_t> get(int n) {
        if (bytes.size() - at < static_cast<std::size_t>(n)) {
            return std::nullopt;
        }
        std::uint64_t v = 0;
        for (int i = 0; i < n; ++i) {
            v |= std::uint64_t{std::to_integer<unsigned>(bytes[at + static_cast<std::size_t>(i)])}
                 << (8 * i);
        }
        at += static_cast<std::size_t>(n);
        return v;
    }
};

// ---- the model ------------------------------------------------------------------------------
struct Entry {
    std::string path; // canonical archive path
    std::uint64_t size = 0;
    std::uint32_t frame = 0; // the first frame holding it
    std::uint64_t frame_offset = 0;
    std::uint32_t frames = 1; // above 1: a large file over frames of its own, from offset 0
    std::uint32_t crc = 0;
    std::int64_t modified = 0; // nanoseconds since 1970-01-01 UTC
    std::uint8_t group = 0;
    bool operator==(const Entry &) const = default;
};
struct Frame {
    std::uint64_t offset = 0;
    std::uint64_t stored = 0;
    std::uint64_t raw = 0;
    std::uint8_t group =
        0; // in its generation's grouping, or store_group (revision 6), jpeg_group (9)
    std::uint32_t generation = 0;
    bool operator==(const Frame &) const = default;
};
struct Generation {
    Recipe recipe;
    Grouping grouping;
    std::vector<std::byte> body; // the GEN record body, as in the file and in the trailer
    std::uint64_t record_offset = header_bytes;
    std::uint32_t first_file = 0; // its entries: [first_file, end_file)
    std::uint32_t end_file = 0;
    std::uint32_t first_frame = 0; // its frames: [first_frame, end_frame)
    std::uint32_t end_frame = 0;
    // Version 2 has no GEN record (an empty body): the generation starts with its data.
    [[nodiscard]] std::uint64_t data_start() const noexcept {
        return body.empty() ? record_offset : record_offset + record_overhead + body.size();
    }
    bool operator==(const Generation &) const = default;
};
// Version 2 only: what the content index says about a frame besides Frame.
struct FrameFacts {
    std::uint8_t codec = 0; // 0 stored, 1 Zstandard, 2 LZMA2, 3 photo (ADR-0038)
    std::uint8_t filter = filter_none;
    std::uint32_t dictionary = 0; // the furthest a decoder must look back; codec 3: 8 x 8 blocks
    codec::Sha256Digest sha256{}; // of the stored bytes
    bool operator==(const FrameFacts &) const = default;
};
// Version 2 only: what an addition (a generation) has besides Generation. It starts at the
// generation's record_offset.
// ADR-0033, as recorded; volume_bytes only for Kind::volumes.
struct RecoverySetting {
    Recovery::Kind kind = Recovery::Kind::none;
    std::uint16_t value = 0;
    std::uint64_t volume_bytes = 0;
    bool operator==(const RecoverySetting &) const = default;
};
// History archives (ADR-0035, H3): a whole-file reference to a real stored Entry in a strictly
// earlier generation. Never chains to another CrossRef.
struct CrossRef {
    std::string path;          // canonical archive path
    std::int64_t modified = 0; // nanoseconds since 1970-01-01 UTC
    std::uint32_t target_gen = 0;
    std::uint32_t target_entry = 0; // 0-based index into generations[target_gen]'s stored entries
    std::uint64_t size = 0;
    std::uint32_t crc = 0;
    bool operator==(const CrossRef &) const = default;
};
// Plain format version 2 archives (ADR-0037, item type 4 in SARCAUX2).
struct ChangeLog {
    std::uint32_t removed_files_from_here = 0;
    std::uint32_t omitted_entries = 0;
    std::vector<ChangeLogEntry> entries;
    [[nodiscard]] bool empty() const noexcept {
        return removed_files_from_here == 0 && omitted_entries == 0 && entries.empty();
    }
    bool operator==(const ChangeLog &) const = default;
};
struct Addition {
    std::vector<std::string> directories; // the empty directories it brought, byte order
    std::uint64_t index_offset = 0;       // its content index record
    std::uint32_t index_bytes = 0;
    std::uint64_t aux_offset = 0; // its additional record, right behind
    std::uint32_t aux_bytes = 0;
    codec::Sha256Digest fingerprint{};      // of the content up to and including it
    std::vector<std::uint32_t> table_bytes; // per frame its front table's record; empty: none
    std::optional<std::int64_t> added_time; // nanoseconds since 1970-01-01 UTC
    std::string note;                       // empty: none
    RecoverySetting recovery;
    std::uint64_t recovery_bytes = 0; // between the additional record and the footer
    // Plain format version 2 archives (ADR-0037, item type 4 in SARCAUX2):
    ChangeLog change_log;
    // History archives (ADR-0035, content_flags == 1):
    std::vector<std::string> deleted_files; // byte order
    std::vector<std::string> deleted_dirs;  // byte order
    std::vector<CrossRef> refs;             // by path, byte order
    bool operator==(const Addition &) const = default;
};
struct Index {
    std::uint32_t format = format_version;
    bool history = false;                 // format version 2, feature_history (ADR-0035)
    std::vector<Generation> generations;  // at least one
    std::vector<Entry> entries;           // archive order, generation by generation
    std::vector<Frame> frames;            // by offset, generation by generation
    std::vector<std::string> directories; // empty directories, byte order
    std::uint32_t trailer_level = trailer_zstd_level;
    std::uint64_t trailer_offset = 0;
    std::uint64_t trailer_stored_bytes = 0;
    std::uint64_t trailer_raw_bytes = 0;
    std::vector<FrameFacts> facts;   // version 2: one per frame
    std::vector<Addition> additions; // version 2: one per generation
    // Put together by salvage: of a frame that is damaged or not all there, the front is decoded,
    // for the files in it that are whole.
    bool salvaged = false;
    [[nodiscard]] const Generation &generation_of(const Frame &f) const {
        return generations[f.generation];
    }
    bool operator==(const Index &) const = default;
};

// ---- writing --------------------------------------------------------------------------------
// The number of frames a file of `size` bytes takes under `limit`: 1 up to the limit, else one
// per started limit-sized piece.
[[nodiscard]] constexpr std::uint64_t frames_for(std::uint64_t size, std::uint64_t limit) noexcept {
    return size <= limit ? 1 : size / limit + (size % limit != 0 ? 1 : 0);
}

// The 32 header bytes.
[[nodiscard]] std::array<std::byte, header_bytes> header(std::uint32_t trailer_level);
// A GEN record body (defaults: the first generation, at offset 32), and the whole record.
[[nodiscard]] std::vector<std::byte> gen_body(const Recipe &recipe, const Grouping &grouping,
                                              std::uint64_t record_offset = header_bytes,
                                              std::uint32_t generation = 0,
                                              std::uint32_t first_file = 0);
[[nodiscard]] std::vector<std::byte> gen_record(std::span<const std::byte> body);
// Trailer and footer for `index` (generations with their bodies and file ranges, frames and
// entries complete, frame offsets absolute); `index.trailer_offset` must be where the tail starts.
[[nodiscard]] std::expected<std::vector<std::byte>, Error> tail(const Index &index);
// The raw trailer tail() would write for `index`, in bytes, without building it.
[[nodiscard]] std::uint64_t trailer_raw_bytes(const Index &index) noexcept;
// The limits a reader applies to the index as a whole, checked before anything is written
// (review 2026-12-14 R12): the files' sizes add up within 2^64, and the raw trailer is at most
// max_trailer_raw. Frames not yet in `index` are not counted.
[[nodiscard]] std::expected<void, Error> check_index_limits(const Index &index);

// ---- reading --------------------------------------------------------------------------------
// The header's trailer level when the header is valid.
[[nodiscard]] std::expected<std::uint32_t, Error> check_header(std::span<const std::byte> bytes);
struct Footer {
    std::uint64_t trailer_offset = 0;
    std::uint64_t trailer_size = 0;
    std::uint32_t trailer_crc = 0;
};
[[nodiscard]] std::expected<Footer, Error> parse_footer(std::span<const std::byte> footer,
                                                        std::uint64_t archive_size);
// The raw trailer from its stored bytes (whose CRC32C the caller has checked).
[[nodiscard]] std::expected<std::vector<std::byte>, Error>
decode_trailer(std::span<const std::byte> stored);
// Where the raw trailer says the GEN records are (to read them before parse_index): offsets
// increasing from 32, each record before the next one and all before the trailer.
struct RecordAt {
    std::uint64_t offset = 0;
    std::uint64_t size = 0; // record_overhead + body length
};
[[nodiscard]] std::expected<std::vector<RecordAt>, Error>
gen_records(std::span<const std::byte> raw, std::uint64_t trailer_offset);
// `records`: the bytes read at each place gen_records gave, in order. Checks everything the
// index says against itself, the GEN records and each generation's frame rule.
[[nodiscard]] std::expected<Index, Error>
parse_index(std::span<const std::byte> header_bytes_read,
            std::span<const std::vector<std::byte>> records, std::span<const std::byte> raw_trailer,
            const Footer &footer);

// The path checks parse_index makes over the whole archive (ADR-0005 manifest rules over files,
// implied and empty directories; listed directories really empty), for a writer to run before it
// writes anything.
[[nodiscard]] std::expected<void, Error> check_paths(const Index &index);

// The rest is shared with container_v2.cpp.
// The entries against their generations, frames and recipes (sets each entry's group).
[[nodiscard]] std::expected<void, Error> check_entries(Index &index);
// Key count, keys, group count.
void put_grouping(std::vector<std::byte> &out, const Grouping &grouping);
[[nodiscard]] std::expected<Grouping, Error> read_grouping(Reader &r, const Recipe &recipe);

[[nodiscard]] Error malformed(std::string_view what);
} // namespace seedarc::experimental::solid
