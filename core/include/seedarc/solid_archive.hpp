// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Solid recipe archives (docs/core-port-plan.md): SeedArc format version 1 (ADR-0014, plan step
// P6), with seed mapping revision 4 (ADR-0015; the recipes of ADR-0006 and its amendments),
// appended generations (ADR-0016, P7), compressed trailer (ADR-0010). The byte format and mapping
// revision 4 are frozen (ADR-0017): every frozen version-1 archive stays decodable; archives with
// the pre-freeze experimental header flag are refused. The C++ API below is not frozen (it stays
// in seedarc::experimental). Every 32-bit Seed names a recipe; archives record the canonical
// (smallest) Seed of each generation's recipe.

#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp" // ObjectId

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::experimental {
// File-count bounds (P6): packing refuses more files than PackOptions::max_files (by default
// default_max_files, at most max_archive_files); reading refuses archives listing more than
// max_archive_files files or empty directories. The total size has no bound of its own: files
// go through one frame at a time and every sum is checked against overflow.
inline constexpr std::uint64_t default_max_files = 2'000'000;
// PackOptions::time_resolution_ns: the default, and the only other value accepted.
inline constexpr std::uint32_t default_time_resolution_ns = 100;
inline constexpr std::uint32_t exact_time_resolution_ns = 1;
inline constexpr std::uint64_t max_archive_files = 4'000'000;

// ADR-0013 amendment 1: a preference tier names a recipe (recorded in the archive) and a run
// default (never recorded, never changes the bytes). The archive records only the recipe; the
// recipe also fixes the trailer's Zstandard level (part of the seed mapping, ADR-0006 §7 /
// ADR-0015), so one Seed gives one archive and nothing outside it changes the bytes.
struct Tier {
    std::string_view name;
    std::string_view recipe;
    // --jobs auto memory budget in percent of the physical memory.
    std::uint32_t memory_budget_percent;
};
[[nodiscard]] std::span<const Tier> tiers() noexcept;
// The tier of that exact name. Unknown names fail with invalid_argument; the retired names
// small / middle / fast fail too, with the new name in the message (never mapped silently).
[[nodiscard]] std::expected<Tier, Error> find_tier(std::string_view name);
// The tier used when neither a tier nor a recipe is given.
inline constexpr std::string_view default_tier = "medium";

// ADR-0013 amendment 2 (preference-search r1 §3): constraints on a tier, all given explicitly
// (never probed while packing), so a tier and its constraints give the same recipe, and the same
// Seed, on every machine. Every estimate uses the recipe's frame limit, not the files packed.
struct Constraints {
    // Z: bytes decoded at most to extract one file (one frame; a file split over frames needs its
    // own frames only). The frame becomes the largest frame limit within Z.
    std::optional<std::uint64_t> max_extract_bytes;
    // D: memory to decode one frame (codec::solid_decoder_memory at the frame limit). The frame
    // is lowered until it fits.
    std::optional<std::uint64_t> max_decode_memory;
    // M: memory the packing process needs with one worker (revision 2: at the frame limit, the
    // joined frame plus the larger of the encoder phase and the check phase, as --jobs auto counts
    // one worker, plus 64 MiB for the process). The LZMA2 dictionary is lowered first, then the
    // frame. Packing also takes it as the worker budget when no other budget is given.
    std::optional<std::uint64_t> max_pack_memory;
    // LZMA2 tiers become the Zstandard recipe nearest in size (medium only); the others have none.
    bool fast_decode = false;
    [[nodiscard]] bool any() const noexcept {
        return max_extract_bytes || max_decode_memory || max_pack_memory || fast_decode;
    }
};
// Revision of the rules below; any change to what a tier and constraints give is a new revision.
// 2 (tier-fix-r1): the pack-memory estimate counts the check phase's decoder and the process.
inline constexpr std::uint32_t constraint_rules_revision = 2;

struct ConstraintChange {
    std::string constraint; // fast-decode, max-extract, max-decode-memory or max-pack-memory
    std::string field;      // codec, frame or dictionary
    std::string from;
    std::string to;
};
struct ConstrainedTier {
    std::string recipe;                    // canonical text
    std::vector<ConstraintChange> changes; // in the order the rules made them
};
// The tier's recipe changed by the rules, in order: fast-decode (codec), max-extract (frame),
// max-decode-memory (frame), the dictionary kept within the frame, max-pack-memory (dictionary,
// then frame). Constraints that cannot all be met fail with invalid_argument naming the one
// that cannot; nothing is relaxed or switched to another tier silently.
[[nodiscard]] std::expected<ConstrainedTier, Error> constrain_tier(const Tier &tier,
                                                                   const Constraints &constraints);
// The two estimates the rules compare, for any recipe (canonical text or Seed value).
[[nodiscard]] std::expected<std::uint64_t, Error> recipe_decode_memory(std::string_view recipe);
[[nodiscard]] std::expected<std::uint64_t, Error> recipe_pack_memory(std::string_view recipe);

// A recipe as packing would record it, without packing: the same parse and canonical form as
// PackOptions::recipe and PackSummary, so a front end never computes the Seed mapping itself
// (user request 2026-12-13, for the GUI's tier / constraint / Seed fields). For a tier, resolve
// find_tier(name)->recipe, or constrain_tier(...)->recipe with constraints.
struct ResolvedRecipe {
    std::string recipe;            // canonical text
    std::uint32_t recipe_seed = 0; // canonical Seed, as an archive records it
    // The Seed value given ("0x..."); recipe_seed is the canonical Seed of the same recipe, equal
    // to it only if the given value was canonical.
    std::optional<std::uint32_t> given_seed;
};
// Canonical recipe text or a "0x" Seed value (lowercase hex, 1-8 digits; every value names a
// recipe). Anything else, the empty string included, fails with invalid_argument. Reads nothing
// and depends on nothing but the text and the archive's format version (1 or 2): only version 2
// has Seed values for small blocks (ADR-0032); in version 1 every value keeps its frozen meaning.
[[nodiscard]] std::expected<ResolvedRecipe, Error> resolve_recipe(std::string_view recipe,
                                                                  std::uint32_t format = 1);

// Progress of pack_tree, extract_archive and verify_archive (GUI-001). append_tree reports the
// encoding of its new generation and the final check; consolidate_archive reports the packing of
// the rebuilt archive (not the extraction before it); splice_archives and split_archive report the
// decoding of the frames they copy and the final check; remove_from_archive reports decoding (for
// copied or extracted generations), preparing and encoding (for rebuilt generations) and the final
// check. Reports never change the bytes written, the results or the errors; cancelling still goes
// through the stop_token.
enum class ProgressPhase : std::uint8_t {
    preparing, // pack: listing the input and laying out the frames (reads files to find
               // duplicates); total 0, not known in advance
    encoding,  // pack: raw bytes of the frames encoded, checked and written; total = all frames
    decoding,  // extract / verify: bytes of the files decoded and checked; total = those files'
               // sizes
    checking,  // pack: the written archive re-read before publication (archive bytes; only its
               // start and end are reported); extract: the staged files re-read (their bytes)
};
// A file being worked on. Several at once when several threads run; a large file that several
// threads decode can be there more than once, each time with one thread's place in it.
struct ProgressFile {
    std::string path;       // as in the archive
    std::uint64_t done = 0; // of its bytes, 0 when only the start is known
    std::uint64_t size = 0; // 0: empty or not known
};
struct Progress {
    ProgressPhase phase = ProgressPhase::preparing;
    std::uint64_t done = 0;
    std::uint64_t total = 0; // 0: not known in advance
    // Files finished in this phase, and how many it has (0: not known in advance). As with done,
    // files_done never decreases and ends at files_total.
    std::uint64_t files_done = 0;
    std::uint64_t files_total = 0;
    // The files in hand, in no particular order; empty at the start and the end of a phase. Valid
    // only during the call.
    std::span<const ProgressFile> files{};
};
// Each phase that runs is reported in the order above, starting with done = 0 and, when the phase
// completes, ending with done = total. In between, done never decreases and never passes total. It
// also counts part of a frame still being encoded or decoded, where the codec tells how far it is
// (LZMA2; a Zstandard frame counts when it is finished). Reports come about every thousandth of
// total (at least 1 MiB), or a tenth of a second after the last one if something changed, so a
// million small files do not mean a million calls. Calls come one at a time but not necessarily on
// the calling thread; the callback must return quickly and must not call back into this library. An
// exception from it is caught, and that operation reports nothing more (it carries on).
using ProgressCallback = std::function<void(const Progress &)>;

// ADR-0032: how small files are put together. Files up to that size share frames of at most that
// size; `file`: every file has a frame of its own. Larger files are not affected.
enum class SmallBlocks : std::uint8_t { none, mib4, mib1, file };

// ADR-0031: an archive of format version 2 may lie in several files.
inline constexpr std::uint32_t max_volumes = 999;
inline constexpr std::uint64_t min_volume_bytes = 65536;
// The name of volume `number` of an archive written to `output` with a volume size.
[[nodiscard]] std::filesystem::path volume_path(const std::filesystem::path &output,
                                                std::uint32_t number);

// ADR-0033: recovery data in the archive, from which repair_archive puts back what was damaged or
// lost, as long as that is no more than it can. `percent`: of the archive's size. `volumes`: any
// `value` volumes may be lost.
struct Recovery {
    enum class Kind : std::uint8_t { none, percent, volumes };
    Kind kind = Kind::none;
    std::uint16_t value = 0; // 1 to 100
    bool operator==(const Recovery &) const = default;
};

// ADR-0035: retention mode for consolidate_archive on a history archive.
enum class HistoryKeep : std::uint8_t { none, latest, last_n };

// ADR-0037: change log of a plain format version 2 archive (item type 4 in SARCAUX2).
enum class ChangeLogKind : std::uint8_t { removed = 1, replaced = 2 };
enum class ChangeLogTargetKind : std::uint8_t { file = 0, directory = 1 };

struct ChangeLogTarget {
    ChangeLogTargetKind kind = ChangeLogTargetKind::file;
    std::uint32_t files = 0; // file: 1; directory: number of removed files inside it
    std::string path;        // canonical archive path (UTF-8, '/' separated)
    bool operator==(const ChangeLogTarget &) const = default;
};

struct ChangeLogEntry {
    ChangeLogKind kind = ChangeLogKind::removed;
    std::optional<std::int64_t> time; // nanoseconds since 1970-01-01 UTC
    std::uint32_t file_count = 0;
    std::uint32_t empty_dir_count = 0;
    std::vector<ChangeLogTarget> targets; // strictly increasing by path (byte order)
    bool operator==(const ChangeLogEntry &) const = default;
};

struct ChangeLogRecord {
    ChangeLogKind kind = ChangeLogKind::removed;
    std::optional<std::int64_t> time; // nanoseconds since 1970-01-01 UTC; unset: no time
    bool operator==(const ChangeLogRecord &) const = default;
};

struct PackOptions {
    // Canonical recipe text or a "0x" Seed value. append_tree and consolidate_archive also take
    // it empty: the archive's last generation's recipe.
    std::string recipe;
    // Frame encoder workers, 1-16. Unset: chosen from the memory budget (ADR-0009).
    std::optional<unsigned> jobs;
    // Budget for the automatic choice. Unset: memory_budget_percent (1 to 100, else
    // invalid_argument) of the physical memory.
    std::optional<std::uint64_t> memory_budget;
    std::uint32_t memory_budget_percent = 50;
    // Files (empty directories counted too) above this fail with resource_limit before anything
    // is read; 1 to max_archive_files.
    std::uint64_t max_files = default_max_files;
    // Modification times of the files read from the input directory are recorded rounded down to
    // a multiple of this many nanoseconds (user decision 2026-12-10, research/ideas/
    // mtime-precision.md): 100 by default, the resolution of NTFS, so the same files copied
    // between Windows and Linux pack to the same bytes; 1 keeps every nanosecond the file system
    // gives. Other values fail with invalid_argument. consolidate_archive ignores this: it keeps
    // the times its archive records.
    std::uint32_t time_resolution_ns = default_time_resolution_ns;
    // pack_tree and append_tree: the archive folder the inputs are stored below, a valid archive
    // path ("photos/2025"); empty: the top (ADR-0025). It need not exist yet; naming a file of the
    // archive is a clash. consolidate_archive refuses it.
    std::string into;
    // Optional; see ProgressCallback.
    ProgressCallback on_progress;
    // Called at most once, before the first frame, when the recipe asks what kind of content each
    // file has (/store or /jpeg): the bytes of the JPEG files that seed mapping revision 9 could
    // recompress, and of all files (ADR-0038). For hints only; it changes nothing.
    std::function<void(std::uint64_t jpeg_bytes, std::uint64_t input_bytes)> on_probed;
    // pack_tree: the archive's format version, 1 or 2. Version 2 (ADR-0030) is EXPERIMENTAL: not
    // frozen, a later build may refuse the archive. append_tree and consolidate_archive keep the
    // archive's own version. The rest, and a recipe with small blocks, applies to version 2
    // only (else invalid_argument); unless said otherwise it changes neither the files'
    // compressed bytes nor the content fingerprint.
    std::uint32_t format = 1;
    // A copy of the file list before every frame, for salvaging a damaged archive. Unset: when the
    // files added average at least 32 KiB.
    std::optional<bool> front_tables;
    // Recorded with what is added now: nanoseconds since 1970-01-01 UTC, and UTF-8 text of at most
    // 65536 bytes (empty: none).
    std::optional<std::int64_t> added_time;
    std::string note;
    // Set: replaces the recipe's own setting. Unset: the recipe's (without a recipe, the last
    // generation's). Changes the files' compressed bytes.
    std::optional<SmallBlocks> small_blocks;
    // The archive in volumes of at most this many bytes (ADR-0031), min_volume_bytes or more:
    // <output without .sarc>.part001.sarc and so on, at most max_volumes. Put together they hold
    // exactly the bytes of the archive in one file. Front tables are then the default.
    std::optional<std::uint64_t> volume_size;
    // Recovery data of what is added now; never changes the files' compressed bytes or a
    // fingerprint. Unset: none for a new archive, else as the archive's last addition has.
    // Kind::volumes needs an archive in volumes, and at least that many volumes' worth of space.
    std::optional<Recovery> recovery;
    // pack_tree, not with volume_size (invalid_argument): the finished archive gets this name when
    // something else took the output's meanwhile. Unset: that is an output_conflict.
    NextName next_name;
    // pack_tree: an input without files or directories gives an empty archive, not an error.
    bool allow_empty = false;
    // pack_tree, format version 2: the archive encrypted with this password (ADR-0034), otherwise
    // the same. append_tree, append_in_place and consolidate_archive: the password of an encrypted
    // archive, which stays encrypted with it; refused (invalid_argument) for others.
    std::optional<std::string> password;
    // As EncryptOptions::padding, of what is added now. Unset: as the archive's last addition has
    // it, none for a new archive.
    std::optional<bool> padding;
    // History archives (ADR-0035): consolidate_archive requires explicit HistoryKeep::latest or
    // HistoryKeep::last_n on a history archive. `drop_history` (with latest) outputs a plain v2
    // archive without feature_history.
    HistoryKeep history_keep = HistoryKeep::none;
    std::uint32_t history_keep_last = 0;
    bool drop_history = false;
};

struct JobsReport {
    bool automatic = false;
    std::size_t workers = 1; // workers that encoded frames
    std::string limited_by;  // automatic: memory, memory_over_budget, frames, cores or cap
    std::uint64_t budget_bytes = 0;
    std::uint64_t resident_bytes = 0;
    std::uint64_t per_worker_bytes = 0;
    std::uint64_t hardware_cores = 0;
    std::uint64_t cores = 0; // cores counted for the recipe's encoder
    std::size_t window = 0;  // frames in flight past the first one not yet written
};

struct PackSummary {
    std::string recipe;            // canonical text
    std::uint32_t recipe_seed = 0; // canonical, as recorded
    // The Seed value PackOptions::recipe gave, when it gave one ("0x..."); recipe_seed is the
    // canonical Seed of the same recipe, equal to it only if the given value was canonical.
    std::optional<std::uint32_t> given_seed;
    std::uint64_t files = 0;
    std::uint64_t empty_directories = 0;
    std::uint64_t split_files = 0; // larger than a frame, stored over frames of their own
    std::uint64_t input_bytes = 0;
    std::uint64_t archive_bytes = 0;
    std::uint64_t frames = 0;
    std::uint64_t max_frame_raw_bytes = 0;
    std::uint64_t front_table_bytes = 0; // of archive_bytes; 0: without front tables
    std::uint64_t recovery_bytes = 0;    // of archive_bytes, of what was added; 0: none
    std::uint32_t volumes = 0;           // files written; 0: one that is no volume
    // The most volumes one frame lies in: losing any of them loses files of all of it.
    std::uint32_t max_frame_volumes = 0;
    JobsReport jobs;
};

// Packs the regular files of `inputs` into a new archive `output` (never replaced), with each
// file's modification time; directories with nothing below them are recorded, other directories
// follow from the file paths. One directory alone is stored as its contents (the paths below
// it). A single file, or each of several inputs (files and directories mixed), is stored under
// its own name: a file as that name, a directory's files below "name/" (an empty one as an empty
// directory). Inputs whose stored paths clash (the same name twice, names differing only in case,
// a path over the limits) are refused (invalid_argument); so is a drive or file system root among
// several inputs, which has no name. The order of `inputs` does not change the bytes. Symbolic
// links, junctions and other reparse points are refused. Every frame is decoded and compared with
// its input right after it is encoded, the index is checked with the reader's own checks, and the
// file is re-read against its checksum before it is published; any failure leaves no output.
[[nodiscard]] std::expected<PackSummary, Error>
pack_tree(std::span<const std::filesystem::path> inputs, const std::filesystem::path &output,
          const PackOptions &options, std::stop_token stop = {});
// One input: a directory (stored as its contents) or a file (stored as its name).
[[nodiscard]] std::expected<PackSummary, Error> pack_tree(const std::filesystem::path &input,
                                                          const std::filesystem::path &output,
                                                          const PackOptions &options,
                                                          std::stop_token stop = {});

struct GenerationDescription {
    std::uint32_t index = 0;
    std::uint64_t files = 0;
    std::uint64_t frames = 0;
    std::uint64_t raw_bytes = 0; // sum of its frames' raw sizes
    std::string recipe;          // canonical text
    std::uint32_t recipe_seed = 0;
    // Format version 2 only: SHA-256 (lower-case hex) of the content up to and including this
    // generation; whether its frames have front tables; when it was added and its note, if
    // recorded. The note is the archive's text: remove control characters before showing it.
    std::string content_fingerprint;
    bool front_tables = false;
    std::optional<std::int64_t> added_time;
    std::string note;
    // Its recovery data (ADR-0033): what was asked for, the size of volumes that goes by, and how
    // many of the archive's bytes it is.
    Recovery recovery;
    std::uint64_t recovery_volume_size = 0;
    std::uint64_t recovery_bytes = 0;
    bool padded = false; // in an encrypted archive: its size rounded up
    // History archives (ADR-0035): per-snapshot reference and deletion counts.
    std::uint64_t ref_files = 0;
    std::uint64_t deleted_files = 0;
    std::uint64_t deleted_dirs = 0;
    // Plain format version 2 archives (ADR-0037): change log of removals after this addition.
    // Remove control characters from target paths before showing them.
    std::uint32_t removed_files_from_here = 0;
    std::uint32_t omitted_change_log_entries = 0;
    std::vector<ChangeLogEntry> change_log;
};

struct ArchiveDescription {
    std::uint64_t archive_bytes = 0;
    std::uint64_t files = 0;
    std::uint64_t empty_directories = 0;
    std::uint64_t split_files = 0;
    std::uint32_t format_version = 0;
    bool experimental =
        false; // the format is not frozen: true for version 2 (ADR-0030), false for version 1
    // History archives (ADR-0035): files/empty_directories/split_files/expanded_bytes describe the
    // latest snapshot; stored_files and ref_files report cumulative stored and reference records.
    bool history = false;
    std::uint64_t stored_files = 0;
    std::uint64_t ref_files = 0;
    std::uint32_t trailer_level = 0;
    std::string recipe; // canonical text, of the last generation (the one append continues)
    std::uint32_t recipe_seed = 0;
    std::vector<GenerationDescription>
        generations; // in order; one for an archive never appended to
    std::uint64_t frames = 0;
    std::uint64_t max_frame_raw_bytes = 0;
    std::uint64_t raw_bytes = 0;   // sum of the frames' raw sizes
    std::uint64_t alias_files = 0; // ADR-0008 duplicates stored once
    std::uint64_t alias_bytes = 0;
    // Sum of every file's size, aliases included: what extracting everything writes (saturating).
    std::uint64_t expanded_bytes = 0;
    std::uint64_t trailer_stored_bytes = 0;
    std::uint64_t trailer_raw_bytes = 0;
    std::uint32_t volumes = 0; // 0: in one file; archive_bytes is without the volumes' heads
    std::uint64_t volume_size = 0;
    // Bytes behind the archive that an append in place left unfinished, or is writing right now:
    // the archive is read as it was before that append (recover_append cuts them off).
    std::uint64_t unfinished_bytes = 0;
    // Encrypted (ADR-0034): archive_bytes is the file's size, decrypted_bytes that of the archive
    // without encryption, which the rest describes.
    bool encrypted = false;
    std::uint64_t decrypted_bytes = 0;
};
// Reads only the header, the generation record and the index; every index check applies, the
// frames are not decoded. Here and below `password` is for an encrypted archive (without it, or
// with a wrong one: invalid_argument, password_needed or wrong_password); others ignore it.
[[nodiscard]] std::expected<ArchiveDescription, Error>
describe_archive(const std::filesystem::path &archive,
                 const std::optional<std::string> &password = std::nullopt);

struct ListedFile {
    std::string path; // archive path, '/' separated, as extract takes it
    std::uint64_t size = 0;
    std::int64_t modified = 0; // nanoseconds since 1970-01-01 UTC, as recorded
    std::uint32_t generation = 0;
    // History archives (ADR-0035): for a cross-generation reference, the generation that actually
    // stores the file's frames; std::nullopt otherwise.
    std::optional<std::uint32_t> source_generation;
    std::uint32_t first_frame = 0;
    std::uint32_t frames = 0; // above 1: a split file
    // Raw bytes decoded to extract this file alone: the whole of every frame holding it.
    std::uint64_t decode_bytes = 0;
    bool alias = false; // ADR-0008: stored once, under an earlier file of the same bytes
};
struct ArchiveListing {
    std::vector<ListedFile> files;              // archive order
    std::vector<std::string> empty_directories; // byte order
    std::uint64_t unfinished_bytes = 0;         // as ArchiveDescription
    bool history = false;                       // ADR-0035 history archive
    std::uint32_t snapshot_generation = 0;      // when history == true: snapshot shown
};
struct ListOptions {
    std::optional<std::string> password;
    // History archives (ADR-0035): list this snapshot (default: latest). Refused on non-history.
    std::optional<std::uint32_t> at_generation;
};
// The archive's files and recorded empty directories. Like describe_archive it reads only the
// header, the generation records and the index (every index check applies); no frame is decoded.
// For a history archive, lists the latest snapshot by default.
[[nodiscard]] std::expected<ArchiveListing, Error>
list_archive(const std::filesystem::path &archive,
             const std::optional<std::string> &password = std::nullopt);
[[nodiscard]] std::expected<ArchiveListing, Error>
list_archive(const std::filesystem::path &archive, const ListOptions &options);

struct VerifySummary {
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::uint64_t frames = 0;
    std::uint64_t unfinished_bytes = 0; // as ArchiveDescription; not checked
    std::uint32_t volumes = 0;          // each checked against its own SHA-256 too
    std::uint64_t recovery_bytes = 0;   // recovery data, checked too
};
// Every index check, then every frame decoded and every file checked against its CRC32C. Needs
// no source directory.
[[nodiscard]] std::expected<VerifySummary, Error>
verify_archive(const std::filesystem::path &archive, std::stop_token stop = {});
// DES-003: how verify_archive decodes; only the speed changes, never the result or the error.
struct VerifyOptions {
    std::size_t jobs = 1; // decoding threads, 1..16 (other values are clamped)
    // Bounds the frames held at once. Unset with jobs above 1: half of the memory this process
    // may use (physical memory, or a Linux cgroup's limit).
    std::optional<std::uint64_t> memory_budget;
    // Optional; see ProgressCallback (phase decoding, total = the archive's expanded bytes).
    ProgressCallback on_progress;
    std::optional<std::string> password; // as for describe_archive
};
[[nodiscard]] std::expected<VerifySummary, Error>
verify_archive(const std::filesystem::path &archive, const VerifyOptions &options,
               std::stop_token stop = {});

struct ExtractSummary {
    std::uint64_t files = 0;
    std::uint64_t directories = 0; // every directory created, recorded empty ones included
    std::uint64_t bytes = 0;
    std::uint64_t frames = 0;
    std::uint64_t unfinished_bytes = 0; // as ArchiveDescription
};
// Writes every file and recorded empty directory of the archive below a new directory
// `new_directory` (it must not exist; its parent must); files get their recorded modification
// time. Everything goes through safe output: a staging directory next to the target,
// files written exclusively and re-read against their CRC32C, the whole staged tree checked again
// (exact children, identities, sizes, checksums), then one rename without replacement. Any
// failure or cancellation removes what this run created and publishes nothing.
[[nodiscard]] std::expected<ExtractSummary, Error>
extract_archive(const std::filesystem::path &archive, const std::filesystem::path &new_directory,
                std::stop_token stop = {});
// The same for a selection (P7): each of `paths` is an archive path ('/' separated, as describe
// and the archive spell it) naming a file, or a directory meaning everything below it. Every path
// must name something in the archive, or nothing is written (invalid_argument). The selected
// files keep their full archive paths below `new_directory`, with the directories above them;
// recorded empty directories below a selected directory come too. Only the frames that hold a
// selected file are read and decoded. An empty selection extracts everything.
[[nodiscard]] std::expected<ExtractSummary, Error>
extract_archive(const std::filesystem::path &archive, const std::filesystem::path &new_directory,
                std::span<const std::string> paths, std::stop_token stop = {});

// Expansion (research/ideas/expansion-limits.md): aliases let a small archive declare far more
// output than it stores. Extraction warns, by the user's choice, and refuses only past an explicit
// limit. Suspicious: at least 1 GiB to write and more than 1000 times the archive's size (real
// archives measured on the holdout-r2 data expand at most 10.4 times).
inline constexpr std::uint64_t expansion_warn_ratio = 1000;
inline constexpr std::uint64_t expansion_warn_min_bytes = std::uint64_t{1} << 30;
[[nodiscard]] constexpr bool expansion_is_suspicious(std::uint64_t output_bytes,
                                                     std::uint64_t archive_bytes) noexcept {
    return output_bytes >= expansion_warn_min_bytes &&
           (archive_bytes == 0 || output_bytes / expansion_warn_ratio > archive_bytes);
}

struct ExtractOptions {
    // Refuse (resource_limit, before anything is created) when the files selected would write
    // more than this many bytes, as the index declares them.
    std::optional<std::uint64_t> max_output_bytes;
    // Called once the selection is known and before anything is created, with the bytes the
    // selected files will write and the archive's size. To refuse the plan, request a stop on
    // the operation's stop_token from here: extraction then fails with cancelled before it opens
    // the target's parent or creates anything (max_output_bytes is checked first).
    std::function<void(std::uint64_t output_bytes, std::uint64_t archive_bytes)> on_plan;
    // DES-003: threads that decode frames and threads that write files, each 1..16 (other values
    // are clamped; 1 and 1 work as before). Only the speed changes: the files written, and the
    // error reported for a damaged archive, are the same for every count. `memory_budget` bounds
    // the frames being decoded (unset with decode_jobs above 1: half of the memory this process may
    // use); the writers hold at most two decoded frames besides. The check before publication
    // uses write_jobs threads.
    std::size_t decode_jobs = 1;
    std::size_t write_jobs = 1;
    std::optional<std::uint64_t> memory_budget;
    // Before the extracted tree gets its final name, every file is checked: its name, identity,
    // single link and size, and (with this true) its contents re-read from disk against the
    // CRC32C. false skips only the content re-read, which can be a quarter to a third of the time
    // (asm-stages, India); the decoded bytes are checked against the CRC32C either way, before
    // they are written. User decision 2026-12-13: optional, on by default.
    bool recheck_contents = true;
    // Optional; see ProgressCallback (phases decoding then checking, total = the bytes on_plan
    // gives).
    ProgressCallback on_progress;
    // extract_archive: as PackOptions::next_name, for the new directory.
    NextName next_name;
    std::optional<std::string> password; // as for describe_archive
    // History archives (ADR-0035): extract or salvage as of this snapshot (default: latest).
    // Refused on non-history archives.
    std::optional<std::uint32_t> at_generation;
};
[[nodiscard]] std::expected<ExtractSummary, Error>
extract_archive(const std::filesystem::path &archive, const std::filesystem::path &new_directory,
                std::span<const std::string> paths, const ExtractOptions &options,
                std::stop_token stop = {});

// Format version 2 only (ADR-0030 section 7): what can still be read of a damaged archive, into a
// new directory. Looks for intact file lists and front tables through the whole file, tests every
// frame by itself, and writes each file whose bytes are all there and check; a file is never
// written in part. Of a frame that is damaged or cut short, the files before the damage can be
// saved. An archive in volumes may have volumes missing. A path with two different contents, or two
// paths that cannot stand side by side, are left out, all of them. The files come from whatever
// records were found, so where they come from is not guaranteed: a stored file can hold bytes made
// to look like a record, which counts only where the archive is damaged around it.
// An encrypted archive needs its password (ExtractOptions::password); of it only blocks whose
// authentication code fits are used.
struct LostFile {
    std::string path; // archive text: remove control characters before showing it
    std::string reason;
};
struct SalvageSummary {
    ExtractSummary extracted;
    std::vector<LostFile> lost; // known by name and not written, by path
    // Bytes of the archive that no intact record accounts for: files whose names are lost, or only
    // damaged records; of an encrypted archive also what is missing at its end. 0 and no lost
    // files: everything was saved.
    std::uint64_t unexplained_bytes = 0;
    // Of an archive in volumes, by number: not there, and there but too damaged to tell where it
    // belongs or of another archive. end_missing: there were more volumes behind the last one.
    std::vector<std::uint32_t> missing_volumes;
    std::vector<std::uint32_t> unusable_volumes;
    bool end_missing = false;
    bool encrypted = false; // false: a password, if one was given, was not used
    // History archives (ADR-0035 §7.2):
    bool history = false;
    std::uint32_t snapshot_generation = 0; // actual snapshot recovered
    bool tail_uncertain = false; // archive tail damaged/truncated; later snapshots unknown
    bool later_snapshot_unrecognized =
        false; // intact end footer proves at least one later snapshot could not be recognized
    // Per-file warnings for files whose source predates a missing middle-generation index and were
    // not rewritten/referenced afterwards ("may not be latest").
    std::vector<LostFile> possibly_stale;
    // Byte ranges of intact SARCIDX2 records whose generation number could not be determined.
    std::vector<std::string> undetermined_records;
    [[nodiscard]] bool complete() const noexcept {
        return lost.empty() && unexplained_bytes == 0 && missing_volumes.empty() &&
               unusable_volumes.empty() && !end_missing && !tail_uncertain &&
               possibly_stale.empty() && undetermined_records.empty();
    }
};
// `options` as for extract_archive. Fails, creating nothing, when no file or directory is found.
[[nodiscard]] std::expected<SalvageSummary, Error>
salvage_archive(const std::filesystem::path &archive, const std::filesystem::path &new_directory,
                const ExtractOptions &options, std::stop_token stop = {});

// ---- appended generations (P7, ADR-0016) ------------------------------------------------------
// What undo_append needs to know that the archive is still what the append left.
struct AppendUndo {
    ObjectId archive;
    std::uint64_t old_bytes = 0;
    std::uint64_t new_bytes = 0;
    std::array<std::byte, 32> old_fingerprint{};
    std::array<std::byte, 32> new_fingerprint{};
    std::uint32_t old_volumes = 0; // of an archive in volumes, whose first one `archive` is
};
struct AppendSummary {
    std::uint32_t generation = 0;  // index of the generation added
    bool recipe_from_last = false; // the recipe is the last generation's, unchanged
    // Of the new generation: recipe, seeds, files, split_files, input_bytes, frames,
    // max_frame_raw_bytes, jobs. Of the whole new archive: archive_bytes, empty_directories.
    PackSummary added;
    std::uint64_t old_archive_bytes = 0;
    // append_in_place only: for undo_append; and, when the archive is complete but the marker
    // beside it could not be removed, what went wrong (the next append removes it).
    std::optional<AppendUndo> undo;
    std::string leftover;
};
// Writes a new archive `output` (never replaced; `archive` is never changed): the archive's
// generations as they are, then one more holding the regular files of `inputs` (stored under
// the paths pack_tree gives them), with their modification times. Without a recipe the new
// generation takes the last generation's recipe and grouping; with one, its own grouping from the
// new files. Every old frame is decoded and its files checked before its bytes are copied; the new
// frames are checked as pack_tree checks them. A path the archive already holds is refused
// (output_conflict), and so is a path that clashes with one (case, or a file where the archive has
// a directory), and so are inputs that clash with each other; the inputs need at least one file.
// Their empty directories are recorded, and recorded ones that now hold a file are dropped from the
// list. PackOptions::max_files bounds the whole new archive. The bytes depend only on the archive,
// the files and the recipe; they are not those of packing everything at once (consolidate_archive
// does that).
[[nodiscard]] std::expected<AppendSummary, Error>
append_tree(const std::filesystem::path &archive, std::span<const std::filesystem::path> inputs,
            const std::filesystem::path &output, const PackOptions &options,
            std::stop_token stop = {});
[[nodiscard]] std::expected<AppendSummary, Error> append_tree(const std::filesystem::path &archive,
                                                              const std::filesystem::path &input,
                                                              const std::filesystem::path &output,
                                                              const PackOptions &options,
                                                              std::stop_token stop = {});

// Format version 2 only (ADR-0030 section 6): the same generation written at the end of `archive`
// itself, giving the bytes append_tree would. The one operation that changes an existing file: no
// byte already there is written to, the file only grows (an encrypted archive: what is added gets a
// key of its own, so the bytes are never those of append_tree). The old frames are not decoded.
// While it runs a marker "<archive>.seedarc-append" lies beside the archive, and readers see the
// archive as it was. Any failure or cancellation cuts the file back to its old size; if even that
// fails, or the process dies, the marker stays, the archive still reads as before, and
// recover_append finishes the job. The archive itself is left out when the inputs hold it. Refused
// with unsupported_feature: version 1 archives, read-only files, links, files with several names,
// drives without what this needs (append_tree works for those). io_error: in use by another
// program. On Linux the lock only keeps out programs that ask for it.
// Of an archive in volumes (`archive` is any of them; all must be there) no volume is changed: new
// ones of the same size are written behind them, and taking them back removes them. The marker is
// then "<name>.seedarc-append", without the volume's number.
[[nodiscard]] std::expected<AppendSummary, Error>
append_in_place(const std::filesystem::path &archive, std::span<const std::filesystem::path> inputs,
                const PackOptions &options, std::stop_token stop = {});

struct RecoverSummary {
    // Nothing was wrong; only the marker of a finished append was left; or the unfinished bytes
    // were cut off.
    enum class Action : std::uint8_t { nothing, marker_removed, cut_back };
    Action action = Action::nothing;
    std::uint64_t archive_bytes = 0; // now
    std::uint64_t removed_bytes = 0;
};
// Clears up after an interrupted append_in_place: removes what that append had written, but only
// if the marker names this very file and the archive before it is intact. Otherwise it changes
// nothing and fails. An encrypted archive needs no password for this, nor for undo_append.
[[nodiscard]] std::expected<RecoverSummary, Error>
recover_append(const std::filesystem::path &archive);

// Takes the last append_in_place back by cutting the archive to its old size. What was added is
// gone from the archive. Refused (output_conflict), changing nothing, unless the archive is the
// same file, with the size and content that append left.
[[nodiscard]] std::expected<void, Error> undo_append(const std::filesystem::path &archive,
                                                     const AppendUndo &undo);

struct ConsolidateSummary {
    std::uint32_t generations_before = 0;
    std::uint32_t generations_after = 1;
    std::uint64_t archive_bytes_before = 0;
    bool recipe_from_last = false; // the recipe is the last generation's, unchanged
    PackSummary packed;            // the new archive, as pack_tree reports it
    // Empty when the staging directory was removed; else what was left behind (the new archive
    // is published and complete either way).
    std::string leftover;
};
// Rebuilds the archive as one generation into a new archive `output` (never replaced): every
// file is extracted (and checked) into a private staging directory next to `output`, the tree is
// packed with the recipe (by default the last generation's), each file keeping its recorded
// modification time, and the result must hold exactly the files, sizes, checksums, times and
// empty directories of the archive before it is published. The bytes equal pack_tree of the
// same tree with the same recipe. Needs free space for the whole extracted tree next to
// `output`; the staging directory is removed afterwards, by identity. The files of an encrypted
// archive never lie there as they are: they go into one temporary file, sealed with a random key.
[[nodiscard]] std::expected<ConsolidateSummary, Error>
consolidate_archive(const std::filesystem::path &archive, const std::filesystem::path &output,
                    const PackOptions &options, std::stop_token stop = {});

// ---- splice and split (ADR-0020) --------------------------------------------------------------
// Both move whole generations into a new archive without recompressing them: each generation's
// frames decode with its own recipe alone (ADR-0020 item 1), so their stored bytes are copied as
// they are, once each frame has decoded and its files have checked. The GEN records, the trailer
// and the header are rewritten for the new places; the result is an ordinary archive of the same
// version. Inputs of version 1 and 2 cannot be joined. Version 2 (ADR-0030): notes, times and front
// tables go along, and each generation keeps the empty directories it brought.

// Where a generation of the new archive comes from.
struct GenerationSource {
    std::uint32_t input = 0;      // index into the archives given (split: always 0)
    std::uint32_t generation = 0; // its generation there
};
// How splice and split decode the frames they copy: only the speed changes, never the bytes
// written or the error reported (as VerifyOptions).
struct GenerationsOptions {
    std::size_t jobs = 1; // decoding threads, 1..16 (other values are clamped)
    std::optional<std::uint64_t> memory_budget;
    // Optional; see ProgressCallback (phases decoding, total = the sizes of the files copied, then
    // checking).
    ProgressCallback on_progress;
    std::optional<std::uint64_t> volume_size; // as PackOptions
    // Of every generation of the new archive. Unset: as each had (strip: always none).
    std::optional<Recovery> recovery;
    // ADR-0034: the password of the encrypted archives among the inputs, the same for all; the new
    // archive is encrypted with it as soon as one of them is. Refused when none is.
    std::optional<std::string> password;
    std::optional<bool> padding; // of every generation; unset: as each had
};
using SpliceOptions = GenerationsOptions;
using SplitOptions = GenerationsOptions;
struct StripOptions : GenerationsOptions {
    // Plain format version 2 archives (ADR-0037): drop only change logs (item type 4) and
    // added times (item type 1), keeping notes, front tables and recovery data.
    bool only_change_log = false;

    StripOptions() = default;
    StripOptions(const GenerationsOptions &base) : GenerationsOptions(base) {}
};

struct GenerationsSummary {
    std::vector<GenerationSource> generations; // one per generation of the new archive, in order
    std::uint64_t files = 0;
    std::uint64_t empty_directories = 0;
    std::uint64_t frames = 0;
    std::uint64_t archive_bytes = 0;
    std::uint64_t input_archive_bytes = 0; // sum of the inputs' sizes
    std::uint32_t volumes = 0;             // as PackSummary
};
using SpliceSummary = GenerationsSummary;
using SplitSummary = GenerationsSummary;
using StripSummary = GenerationsSummary;

// One problem the read-only checks found.
struct PlanIssue {
    ErrorCode code = ErrorCode::invalid_argument;
    std::string message;
    std::optional<std::uint32_t> input; // the input it concerns, when it concerns one
};
// What check_splice / check_split found. With no issues, the numbers describe the new archive.
inline constexpr std::size_t max_listed_conflicts = 100;
struct GenerationsCheck {
    std::vector<PlanIssue> issues;    // empty: the operation can go ahead
    std::uint64_t path_conflicts = 0; // paths held by two inputs (at most
                                      // max_listed_conflicts of them are issues)
    std::vector<GenerationSource> generations;
    std::uint64_t files = 0;
    std::uint64_t empty_directories = 0;
    std::uint64_t frames = 0;
    // The new archive's size less its compressed trailer and footer (header, GEN records, frames);
    // version 2: the header and the frames alone, without what encryption adds.
    std::uint64_t bytes_before_trailer = 0;
    [[nodiscard]] bool ok() const noexcept { return issues.empty(); }
};

// Reads only the header, the GEN records and the index of each input (every index check, no frame
// decoded) and writes nothing. Lists every problem it finds: each input's own error, an existing
// output (an input given as the output included), too few inputs, an input with no files that is
// not first, the generation and file limits, paths held by two inputs, and when there is none of
// those, the first clash of case or of a file where another input has a directory. Damage inside
// frames is found only by the operation, which decodes them. The operations make the same checks
// first, so an archive this accepts is refused later only for damaged frames, a change on disk,
// I/O, memory or cancellation.
[[nodiscard]] GenerationsCheck check_splice(std::span<const std::filesystem::path> archives,
                                            const std::filesystem::path &output,
                                            std::stop_token stop = {},
                                            const std::optional<std::string> &password = {});
// The same for split: also the generation list (not empty, no repeats, every index in range) and
// a result with neither files nor empty directories.
[[nodiscard]] GenerationsCheck check_split(const std::filesystem::path &archive,
                                           std::span<const std::uint32_t> generations,
                                           const std::filesystem::path &output,
                                           std::stop_token stop = {},
                                           const std::optional<std::string> &password = {});

// Writes a new archive `output` (never replaced; the inputs are never changed) holding every
// generation of `archives` (at least two), in the order given, renumbered from 0. A path held by
// two inputs, or clashing in case or as file and directory, is refused (output_conflict) before
// anything is written. Mapping revisions may differ between generations. An input without files
// (empty directories only) may only come first; version 2: one that adds nothing may not come
// later. The empty directory lists are merged, less those
// that now hold a file. At most max_generations generations in all.
[[nodiscard]] std::expected<SpliceSummary, Error>
splice_archives(std::span<const std::filesystem::path> archives,
                const std::filesystem::path &output, const SpliceOptions &options,
                std::stop_token stop = {});
// Writes a new archive `output` (never replaced) holding the chosen generations of `archive`, in
// their original order (the order of `generations` does not matter), renumbered from 0. Only
// their frames are read. Every generation chosen: the empty directory list stays as it is, so the
// new archive has the same bytes. Some chosen: a recorded empty directory stays only when it is
// not at the top level and its top-level directory holds a chosen file (ADR-0020 item 5); version
// 2: each generation takes its own along, so choosing the first ones gives the archive as it was.
[[nodiscard]] std::expected<SplitSummary, Error>
split_archive(const std::filesystem::path &archive, std::span<const std::uint32_t> generations,
              const std::filesystem::path &output, const SplitOptions &options,
              std::stop_token stop = {});

// Writes a new archive `output` (never replaced) with only the content of `archive`, a version 2
// one (version 1: invalid_argument, it is all content): every generation, its frames copied as for
// split, without notes, times and front tables (ADR-0030 section 4). The content fingerprints stay
// the same, and archives with the same fingerprint give the same bytes.
[[nodiscard]] std::expected<StripSummary, Error> strip_archive(const std::filesystem::path &archive,
                                                               const std::filesystem::path &output,
                                                               const StripOptions &options,
                                                               std::stop_token stop = {});
// As check_split.
[[nodiscard]] GenerationsCheck check_strip(const std::filesystem::path &archive,
                                           const std::filesystem::path &output,
                                           std::stop_token stop = {},
                                           const std::optional<std::string> &password = {});
[[nodiscard]] GenerationsCheck check_strip(const std::filesystem::path &archive,
                                           const std::filesystem::path &output,
                                           const StripOptions &options, std::stop_token stop = {});

// ADR-0033: the same archive (format version 2) with the recovery data options.recovery asks for,
// or with Kind::none without any. The compressed bytes and fingerprints stay as they are.
[[nodiscard]] std::expected<GenerationsSummary, Error>
protect_archive(const std::filesystem::path &archive, const std::filesystem::path &output,
                const GenerationsOptions &options, std::stop_token stop = {});
// As check_split.
[[nodiscard]] GenerationsCheck check_protect(const std::filesystem::path &archive,
                                             const std::filesystem::path &output,
                                             std::stop_token stop = {},
                                             const std::optional<std::string> &password = {});

// ADR-0033 section 7: puts a damaged archive back together from its recovery data. The archive is
// only read. For an archive in volumes (`archive` is any one left) `output` is a folder, made when
// it is not there, that gets the missing and the damaged volumes under their names; otherwise it is
// the new archive. Everything written has been decoded and checked like any other archive before it
// gets its name; an archive that needs no repair writes nothing. Fails when there is too little
// recovery data or none.
// Whether `path` looks like something that can have recovery data: an archive of format version 2
// or one of its volumes.
[[nodiscard]] bool may_be_repairable(const std::filesystem::path &path);
struct RepairOptions {
    std::size_t jobs = 1; // as VerifyOptions
    std::optional<std::uint64_t> memory_budget;
    // Repairing an encrypted archive needs no password; with it the contents are checked too.
    // Refused (invalid_argument) for an archive that is not encrypted.
    std::optional<std::string> password;
};
struct RepairSummary {
    std::uint64_t archive_bytes = 0;    // of the whole archive
    std::uint64_t damaged_bytes = 0;    // in blocks that were damaged or missing
    std::uint64_t left_out_bytes = 0;   // at the end, of no generation that can be read
    std::uint32_t unprotected = 0;      // generations without recovery data (checked all the same)
    std::vector<std::uint32_t> volumes; // to be replaced
    std::uint32_t written = 0;          // files
    // check_repair only: too much is damaged to try it without a file. There is enough recovery
    // data; `unprotected` and `volumes` are not filled in.
    bool only_counted = false;
    bool encrypted = false;
    // False for an encrypted archive without its password: only what the recovery data covers is
    // known to be right, by its hashes; damage in a generation without any would go unnoticed.
    bool contents_checked = true;
    [[nodiscard]] bool intact() const noexcept {
        return damaged_bytes == 0 && left_out_bytes == 0 && volumes.empty();
    }
};
[[nodiscard]] std::expected<RepairSummary, Error>
repair_archive(const std::filesystem::path &archive, const std::filesystem::path &output,
               const RepairOptions &options = {}, std::stop_token stop = {});
// Whether that would work, and what it would do; writes nothing.
[[nodiscard]] std::expected<RepairSummary, Error> check_repair(const std::filesystem::path &archive,
                                                               const RepairOptions &options = {},
                                                               std::stop_token stop = {});

// ---- remove files from an archive (ADR-0021) --------------------------------------------------
// Writes a new archive `output` (never replaced; `archive` is never changed) holding the archive
// minus the selected paths, processed per generation (D1): untouched generations have their stored
// frame bytes copied as they are once decoded and checked; generations touched by a removal are
// extracted (kept files only) into a private staging directory next to `output` and repacked with
// their own recipe (D5) and recorded modification times; generations losing all their files are
// dropped and later generations shift down (unless no files remain anywhere and recorded empty
// directories stay, in which case generation 0 stays with 0 files). Emptied parent directories are
// recorded as leaf empty directories (D2); leaving neither files nor empty directories is refused
// with invalid_argument (D4); version 2 writes an empty archive. Version 2 also keeps the notes,
// times and front tables of rebuilt generations.

struct VolumesSummary {
    std::uint64_t archive_bytes = 0; // without the volumes' heads
    std::uint32_t volumes = 0;       // written; 0: one file
    // The archive has recovery data for the loss of volumes smaller than these: losing as many of
    // these may be more than it can repair.
    bool recovery_too_small = false;
};
// ADR-0031: the archive's bytes in volumes of at most `volume_size` bytes, or the bytes in any
// archive's volumes in one file. Nothing is compressed again. slice_archive also takes an archive
// in volumes, for another size. Frames, and for join_archive the volumes, are checked against
// their SHA-256; a failure leaves no output. An encrypted archive is copied without its password:
// checked are its heads, its recovery data if it has any, and for join_archive the volumes.
[[nodiscard]] std::expected<VolumesSummary, Error>
slice_archive(const std::filesystem::path &archive, const std::filesystem::path &output,
              std::uint64_t volume_size, const ProgressCallback &on_progress = {},
              std::stop_token stop = {});
[[nodiscard]] std::expected<VolumesSummary, Error>
join_archive(const std::filesystem::path &archive, const std::filesystem::path &output,
             const ProgressCallback &on_progress = {}, std::stop_token stop = {});

// ADR-0034: an archive of format version 2 encrypted with a password, all of it: contents, names,
// sizes, notes. EXPERIMENTAL like the version. A forgotten password cannot be recovered, and a weak
// one can be guessed. What writes a new archive from an encrypted one writes it encrypted, with the
// same password and a new salt; only decrypt_archive does not. Volumes and recovery data lie around
// what is encrypted: slice_archive, join_archive and repair_archive need no password. A password is
// UTF-8 of 1 to 1024 bytes, taken as it is and never stored or logged; a missing or wrong one is an
// invalid_argument error with the message password_needed or wrong_password (error.hpp).
struct EncryptOptions {
    // The archive's present password, when it is encrypted already: it gets the new one.
    std::optional<std::string> password;
    // Hide the exact size of every addition: up to 64 KiB, then at most 3.1% more. Unset: as the
    // archive has it, without padding when it is not encrypted.
    std::optional<bool> padding;
    ProgressCallback on_progress; // phases encoding (the archive's bytes) and checking
};
struct EncryptSummary {
    std::uint64_t archive_bytes = 0;    // of the archive written
    std::uint64_t plain_bytes = 0;      // of the archive without encryption
    std::uint64_t unfinished_bytes = 0; // as ArchiveDescription; left out
};
[[nodiscard]] std::expected<bool, Error> is_encrypted_archive(const std::filesystem::path &archive);
// Opens the archive with it and reads the index; nothing else. Success when it is not encrypted.
[[nodiscard]] std::expected<void, Error>
check_archive_password(const std::filesystem::path &archive,
                       const std::optional<std::string> &password);
// Writes the archive again as one file, encrypted. Nothing is compressed again; every frame is
// checked against its SHA-256 and the result opened with the password before it gets its name.
// Recovery data is made anew, of the encrypted bytes, with the same settings.
[[nodiscard]] std::expected<EncryptSummary, Error>
encrypt_archive(const std::filesystem::path &archive, const std::filesystem::path &output,
                std::string_view new_password, const EncryptOptions &options = {},
                std::stop_token stop = {});
// Writes the archive that was encrypted, byte for byte (one with recovery data: as this version
// writes it).
[[nodiscard]] std::expected<EncryptSummary, Error>
decrypt_archive(const std::filesystem::path &archive, const std::filesystem::path &output,
                const std::optional<std::string> &password,
                const ProgressCallback &on_progress = {}, std::stop_token stop = {});

enum class RemoveAction : std::uint8_t { copy, rebuild, drop };

struct RemoveOptions {
    // 1..16, or unset for automatic (ADR-0009 for encoding; min(hardware_concurrency, 8) bounded
    // by memory_budget for decoding and staging). Never changes the output bytes or errors.
    std::optional<unsigned> jobs;
    std::optional<std::uint64_t> memory_budget;
    // 1..100 when memory_budget is unset (R18).
    std::uint32_t memory_budget_percent = 50;
    ProgressCallback on_progress;
    std::optional<std::uint64_t> volume_size; // as PackOptions
    std::optional<Recovery> recovery;         // as GenerationsOptions
    std::optional<std::string> password;      // the same
    std::optional<bool> padding;              // the same
    // Plain format version 2 archives (ADR-0037): record this removal in the archive's change
    // log. Unset: record nothing (existing entries are carried along unchanged).
    std::optional<ChangeLogRecord> change_log;
};

struct RemoveGenerationPlan {
    std::uint32_t old_generation = 0;
    std::optional<std::uint32_t> new_generation; // unset when action == drop
    RemoveAction action = RemoveAction::copy;
    std::uint64_t kept_files = 0;
    std::uint64_t removed_files = 0;
    std::uint64_t kept_bytes = 0;    // expanded; for rebuild, staging disk space for this gen
    std::uint64_t removed_bytes = 0; // expanded
    std::string recipe;              // canonical text
};

struct RemovePlan {
    std::vector<PlanIssue> issues;                 // empty: the operation can go ahead
    std::vector<RemoveGenerationPlan> generations; // one per old generation, in order
    std::uint64_t removed_files = 0;
    std::uint64_t removed_bytes = 0; // saturating
    std::uint64_t removed_empty_directories = 0;
    std::uint64_t added_empty_directories = 0; // D2 newly emptied leaf directories
    std::uint64_t kept_files = 0;
    std::uint64_t kept_bytes = 0; // saturating
    std::uint64_t kept_empty_directories = 0;
    // Peak staging disk space needed next to `output`: max(kept_bytes) across rebuilt generations.
    std::uint64_t staging_bytes = 0;
    std::uint64_t copied_frame_bytes = 0; // stored bytes of copied generations
    std::uint64_t input_archive_bytes = 0;
    [[nodiscard]] bool ok() const noexcept { return issues.empty(); }
};

struct RemoveSummary {
    std::vector<RemoveGenerationPlan> generations; // one per old generation, in order
    std::uint64_t removed_files = 0;
    std::uint64_t removed_bytes = 0;
    std::uint64_t removed_empty_directories = 0;
    std::uint64_t added_empty_directories = 0;
    std::uint64_t files = 0;
    std::uint64_t empty_directories = 0;
    std::uint64_t frames = 0;
    std::uint64_t archive_bytes = 0;
    std::uint64_t input_archive_bytes = 0;
    std::uint32_t volumes = 0; // as PackSummary
    // Empty when every staging directory was removed; else what was left behind (the new archive
    // is published and complete either way).
    std::string leftover;
    // ADR-0037: true when options.change_log was set, but the archive-wide 4 MiB change-log limit
    // could not fit the new entry even after omitting older entries; the removal itself succeeded.
    bool change_log_dropped = false;
    // Number of earlier change-log entries omitted to stay within the size or count limits.
    std::uint32_t change_log_omitted = 0;
};

// Reads only the header, GEN records and index of `archive` (every index check, no frame decoded)
// and writes nothing. Lists every problem it finds (empty/invalid/unknown paths, empty result D4,
// existing or invalid output, damaged header/index) and reports which generations would be copied,
// rebuilt or dropped along with estimated staging space.
[[nodiscard]] RemovePlan check_remove(const std::filesystem::path &archive,
                                      std::span<const std::string> paths,
                                      const std::filesystem::path &output,
                                      std::stop_token stop = {},
                                      const std::optional<std::string> &password = {});
[[nodiscard]] RemovePlan check_remove(const std::filesystem::path &archive,
                                      std::span<const std::string> paths,
                                      const std::filesystem::path &output,
                                      const RemoveOptions &options, std::stop_token stop = {});

[[nodiscard]] std::expected<RemoveSummary, Error>
remove_from_archive(const std::filesystem::path &archive, std::span<const std::string> paths,
                    const std::filesystem::path &output, const RemoveOptions &options = {},
                    std::stop_token stop = {});

// ---- archive with history: snapshot (ADR-0035, H1 / H3 / H5) ----------------------------------
enum class SnapshotAddedTimeMode : std::uint8_t { now, explicit_utc, off };

struct SnapshotOptions {
    // Pack settings (recipe empty: default tier for new archive, last generation's for existing).
    // `format` is always 2; `into` must be empty.
    PackOptions pack;
    // Default (A2): record current UTC time in SARCAUX2 so incremental snapshots have T_prev.
    SnapshotAddedTimeMode added_time_mode = SnapshotAddedTimeMode::now;
    std::optional<std::int64_t> explicit_added_time; // when added_time_mode == explicit_utc
    // H1: compare every file with the last snapshot byte for byte. When false, a file whose size
    // and modification time are as recorded (and older than that snapshot) is taken as unchanged
    // without reading it: faster, but it misses changed files that carry a fixed time.
    bool check_content = true;
    bool allow_mass_delete = false; // H2/A5: bypass >50% net deletion guard
};

struct SnapshotSummary {
    bool created = false;   // true on generation 0 creation; false on incremental update
    bool unchanged = false; // A3: no changes detected; archive untouched
    std::uint32_t generation = 0;
    bool recipe_from_last = false;
    // check_content was false, but T_prev missing or T_prev > T_now forced the full check.
    bool clock_fallback = false;
    std::string fallback_reason;
    std::uint64_t stored_files = 0;
    std::uint64_t ref_files = 0;
    std::uint64_t deleted_files = 0;
    std::uint64_t net_deleted_files = 0;
    std::uint64_t added_empty_dirs = 0;
    std::uint64_t deleted_empty_dirs = 0;
    std::uint64_t skipped_self = 0;
    PackSummary added;
    std::uint64_t old_archive_bytes = 0;
    std::optional<AppendUndo> undo;
    std::string leftover;
    std::vector<std::string> warnings;
};

// Creates a new history archive (generation 0) if `archive` does not exist, or appends an
// incremental snapshot in place to an existing history archive. `folder` must be a directory.
[[nodiscard]] std::expected<SnapshotSummary, Error>
snapshot_tree(const std::filesystem::path &archive, const std::filesystem::path &folder,
              const SnapshotOptions &options = {}, std::stop_token stop = {});

// ---- archive with history: erase (ADR-0035, H2) -----------------------------------------------
using EraseOptions = RemoveOptions;

struct EraseGenerationPlan {
    std::uint32_t old_generation = 0;
    std::optional<std::uint32_t> new_generation; // unset when action == drop
    RemoveAction action = RemoveAction::copy;
    std::uint64_t kept_stored_files = 0;
    std::uint64_t erased_stored_files = 0;
    std::uint64_t materialized_files = 0; // H3 refs materialized as real stored entries
    bool has_note = false;
    std::string recipe;
};

struct ErasePlan {
    std::vector<PlanIssue> issues;
    std::vector<EraseGenerationPlan> generations; // one per old generation, in order
    std::uint64_t erased_stored_files = 0;
    std::uint64_t erased_refs = 0;
    std::uint64_t kept_stored_files = 0;
    // Surviving paths in the new archive that still hold byte-identical content to an erased file
    // (via H3 ref, intra-gen alias, or independent copy).
    std::vector<std::string> same_content_survivors;
    // New generation numbers (0-based) of surviving generations that carry a non-empty note.
    std::vector<std::uint32_t> retained_note_generations;
    std::uint64_t input_archive_bytes = 0;
    [[nodiscard]] bool ok() const noexcept { return issues.empty(); }
};

struct EraseSummary {
    std::vector<EraseGenerationPlan> generations;
    std::uint64_t erased_stored_files = 0;
    std::uint64_t erased_refs = 0;
    std::vector<std::string> same_content_survivors;
    std::vector<std::uint32_t> retained_note_generations;
    std::uint64_t files = 0;             // latest snapshot live files
    std::uint64_t empty_directories = 0; // latest snapshot live empty directories
    std::uint64_t stored_files = 0;      // cumulative stored files across surviving generations
    std::uint64_t frames = 0;
    std::uint64_t archive_bytes = 0;
    std::uint64_t input_archive_bytes = 0;
    std::uint32_t volumes = 0;
    std::string leftover;
};

[[nodiscard]] ErasePlan check_erase(const std::filesystem::path &archive,
                                    std::span<const std::string> paths,
                                    const std::filesystem::path &output, std::stop_token stop = {},
                                    const std::optional<std::string> &password = {});

[[nodiscard]] std::expected<EraseSummary, Error>
erase_from_archive(const std::filesystem::path &archive, std::span<const std::string> paths,
                   const std::filesystem::path &output, const EraseOptions &options = {},
                   std::stop_token stop = {});
} // namespace seedarc::experimental
