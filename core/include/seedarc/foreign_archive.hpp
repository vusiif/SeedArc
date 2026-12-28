// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Reading archives of other programs (ADR-0023): zip, 7z, tar, and gzip / bzip2 / xz / zstd
// streams, including tar inside one of those streams (.tar.gz and the like); and RAR 1.5 to 7
// (ADR-0024), multi-volume sets included. The formats are decoded by the 7-Zip subset in
// third_party/7zip and, for RAR, by unrarun in third_party/unrarun; this interface keeps both
// libraries' headers out of every caller. RAR 1.4 is recognised and refused
// (unsupported_feature).
//
// Extraction writes through safe output only: everything goes into a staging directory next to
// the target, every name is checked against the archive path profile (ADR-0001, ADR-0005) after
// the conversions below, and the tree is checked again before it gets its final name. On any
// failure nothing is published and what the run created is removed by identity.
//
// Names, the same on every platform: tar and 7z names and the zip names marked as Unicode are
// UTF-8, and so are RAR 5 names; other zip names, and those of RAR 4 and older without a Unicode
// form, are read in the encoding of ForeignNameEncoding; '\' counts as a
// separator like '/'; leading '/', empty components and '.' are dropped; ".." refuses the
// archive; names are brought to NFC.
// Links, devices, FIFOs, alternate data streams and 7z anti-items are not written: they are
// listed in ExtractSummary::skipped.
// What else is restored: files' and directories' modification times; on Linux, the owner's
// execute bit of files whose recorded Unix mode has it (tar, 7z, zip made on Unix; RAR not),
// within the extracted tree's owner-only permissions (files 0600 or 0700, directories 0700);
// on Windows, the archive's own Zone.Identifier stream (its mark of the web), given to every
// file extracted. Owners, set-id bits, ACLs and Windows attributes are not.
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::experimental {
enum class ForeignFormat { seven_zip, zip, tar, gzip, bzip2, xz, zstd, rar };

// The messages of the two invalid_argument errors that mean "ask the user for a password": the
// archive is encrypted and no password was given, or the password given is wrong. A caller that
// can ask (the GUI) compares Error::message with these; other invalid_argument errors are not
// about passwords. A wrong ZipCrypto password may instead show as integrity_error (its check is
// one byte). The first differs from password_needed, so a front end that can pass a password only
// for these archives does not ask for one it cannot use.
inline constexpr std::string_view foreign_password_needed =
    "archive is encrypted: a password is needed";
inline constexpr std::string_view foreign_wrong_password = wrong_password;

// "7z", "zip", "tar", "gzip", "bzip2", "xz", "zstd", "rar".
[[nodiscard]] std::string_view foreign_format_name(ForeignFormat format) noexcept;

// The container, and for a gzip / bzip2 / xz / zstd stream the tar archive inside it, if any.
struct ForeignLayers {
    ForeignFormat outer = ForeignFormat::zip;
    std::optional<ForeignFormat> inner;

    friend bool operator==(const ForeignLayers &, const ForeignLayers &) = default;
};

enum class ForeignEntryKind { file, directory, symlink, hardlink, special, alternate_stream, anti };

struct ForeignEntry {
    // UTF-8 as the archive gives it, with '/' for every separator; the other name conversions and
    // the path checks come only at extraction. Code units that do not decode show as U+FFFD.
    std::string path;
    ForeignEntryKind kind = ForeignEntryKind::file;
    std::optional<std::uint64_t> size;
    std::optional<std::int64_t> modified; // nanoseconds since 1970-01-01 UTC
    bool encrypted = false;
    // The Unix mode the archive records (type and permission bits), when it records one: tar
    // always, zip and 7z when made on Unix; RAR never (unrarun does not tell).
    std::optional<std::uint32_t> posix_mode;
    // Bytes decoded to extract this file alone (ForeignExtractOptions::paths), from the sizes the
    // archive records: its own; in a solid block (7z, RAR) also what comes before it there; in a
    // compressed tar everything. 0 for what is not a file.
    std::uint64_t decode_bytes = 0;
};

struct ForeignLimits {
    // Refuse (resource_limit) an archive with more entries than this, links and the like
    // included.
    std::size_t max_entries = 1'000'000;
    // Refuse (resource_limit) once the files written would exceed this many bytes.
    std::optional<std::uint64_t> max_output_bytes;
    // Refuse (resource_limit) an archive whose decoder would take a block larger than this: the
    // RAR window (ADR-0024; RAR 7 allows up to 64 GiB), the LZMA / LZMA2 dictionary (7z, zip, xz),
    // the zstd window and the PPMd model (RAR 3 / 4 too, at most 256 MiB there). 1 GiB by default.
    // Also the most that reading the header of a 7z archive may take, all of it together.
    // For the 7-Zip formats the cap is process-wide while a read runs (the last read started sets
    // it).
    std::uint64_t max_dictionary_bytes = std::uint64_t{1} << 30;
    // The 7-Zip formats' decoders together, every thread of a multithreaded LZMA2 / xz decoder
    // included: 2 GiB by default. The decoders are told this and use fewer threads to stay below
    // it; an allocation that would still pass it is refused (resource_limit). Process-wide like
    // max_dictionary_bytes, and shared by reads that run at the same time.
    std::uint64_t max_decoder_memory_bytes = std::uint64_t{2} << 30;
    // An archive need not start at the first byte of its file (an image with an archive appended,
    // a self-extractor): a zip is found from its end, whatever is in front of it; a 7z or RAR is
    // looked for in the first this many bytes, 1 GiB by default (detect_foreign_archive always
    // uses the default).
    std::uint64_t max_prefix_bytes = std::uint64_t{1} << 30;
};

// How to read the names an archive does not mark as Unicode: in a zip, those without the UTF-8
// flag and an Info-ZIP Unicode Path field; in a tar (compressed or not), those without a pax path
// record; in a RAR 4 or older, those without a Unicode form. Names marked as Unicode, and those of
// every other format, are always UTF-8. automatic: UTF-8 when every such name is valid UTF-8,
// otherwise a guess among the legacy code pages below from all those names together (the same guess
// on every platform). The code pages are Windows' CP936, CP950, CP932 and CP949 as unicode.org
// publishes them, and CP437 (western DOS).
enum class ForeignNameEncoding { automatic, utf8, gbk, big5, shift_jis, euc_kr, cp437 };

// "auto", "utf-8", "gbk", "big5", "shift_jis", "euc-kr", "cp437"; the parser takes these in any
// case, with '-' or '_', and "utf8", "cp936", "cp950", "cp932", "sjis", "cp949", "ibm437".
[[nodiscard]] std::string_view foreign_name_encoding_label(ForeignNameEncoding encoding) noexcept;
[[nodiscard]] std::optional<ForeignNameEncoding> parse_foreign_name_encoding(std::string_view name);

struct ForeignListing {
    ForeignLayers layers;
    std::vector<ForeignEntry> entries;
    // Set when the archive has names that it does not mark as Unicode and that are not plain
    // ASCII: the encoding they were read in (the one asked for, or the guess). A name that does
    // not decode in it shows U+FFFD and is refused at extraction. A tar whose names are all valid
    // UTF-8, as tar names normally are, leaves it unset unless an encoding was asked for.
    std::optional<ForeignNameEncoding> legacy_names;
    // Where the archive starts in its file: 0, or the number of bytes in front of it, which are
    // not part of it (ForeignLimits::max_prefix_bytes).
    std::uint64_t archive_offset = 0;
};

struct ForeignListOptions {
    ForeignLimits limits;
    // As in list_foreign_archive below.
    std::optional<std::string> password;
    ForeignNameEncoding name_encoding = ForeignNameEncoding::automatic;
    // Phase decoding, for a compressed stream only (.gz, .tar.xz and the like, which are decoded
    // whole to be listed): done = archive bytes read, total = the archive's size. zip, 7z and RAR
    // list from their headers and report nothing.
    ProgressCallback on_progress;
};

struct ForeignSkipped {
    std::string path;
    ForeignEntryKind kind = ForeignEntryKind::special;
};

struct ForeignExtractOptions {
    ForeignLimits limits;
    // Extract only these; empty: everything. Each is a file, or a directory with everything below
    // it, as listed (ForeignEntry::path; leading '/', empty components and '.' do not matter, nor
    // does the Unicode normal form). They keep their paths inside the archive. One that names
    // nothing in the archive fails with invalid_argument and nothing is written. Entries not asked
    // for are neither written, reported in ForeignExtractSummary::skipped nor refused for their
    // names; what is decoded on the way to those asked for is ForeignEntry::decode_bytes. The
    // time of a directory that is not itself asked for is not restored.
    std::vector<std::string> paths;
    // UTF-8; given only by the user (never stored or logged). Without one an encrypted archive
    // fails with invalid_argument.
    std::optional<std::string> password;
    // Re-read every file against the CRC32C of the bytes written before publication.
    bool recheck_contents = true;
    // Windows: when the archive file has a Zone.Identifier stream (it came from the internet),
    // every file extracted gets a copy, as Explorer does. A stream over 64 KiB is not copied:
    // the files get "[ZoneTransfer] ZoneId=3" (internet) instead. Ignored elsewhere.
    bool propagate_zone_identifier = true;
    ForeignNameEncoding name_encoding = ForeignNameEncoding::automatic;
    // Optional; see ProgressCallback (solid_archive.hpp). Phase decoding: the bytes of the files
    // written, out of the sizes the archive records for them; for a compressed stream (.gz,
    // .tar.xz and the like), whose size is not recorded, the archive's own bytes read out of its
    // size instead. Then checking (with recheck_contents): the files' bytes as each is re-read.
    // A compressed tar with names in a legacy encoding, name_encoding automatic: the names are
    // known only once it is decoded, so it is read again and phase decoding starts over once.
    ProgressCallback on_progress;
    NextName next_name; // as ExtractOptions::next_name
};

struct ForeignExtractSummary {
    ForeignLayers layers;
    std::uint64_t files = 0;
    std::uint64_t directories = 0;
    std::uint64_t bytes = 0;
    // As in ForeignListing.
    std::optional<ForeignNameEncoding> legacy_names;
    // The archive's Zone.Identifier was given to the files (Windows).
    bool zone_identifier = false;
    // As in ForeignListing; a warning says so too.
    std::uint64_t archive_offset = 0;
    std::vector<ForeignSkipped> skipped;
    // Not errors, e.g. data after the end of the archive.
    std::vector<std::string> warnings;
};

// Which format `archive` is, from its first bytes (and, for a compressed stream, the first bytes
// of what it holds), or else a zip, 7z or RAR further in (ForeignLimits::max_prefix_bytes);
// nullopt when it is none of these. A SeedArc archive is not searched.
[[nodiscard]] std::expected<std::optional<ForeignLayers>, Error>
detect_foreign_archive(const std::filesystem::path &archive, std::stop_token stop = {});

// Reads every entry; a compressed tar is decompressed once to do so. An archive whose listing
// itself is encrypted (7z -mhe, RAR -hp) needs `password` (UTF-8, never stored or logged);
// without one it fails with invalid_argument.
[[nodiscard]] std::expected<ForeignListing, Error>
list_foreign_archive(const std::filesystem::path &archive, const ForeignLimits &limits = {},
                     std::stop_token stop = {});
[[nodiscard]] std::expected<ForeignListing, Error>
list_foreign_archive(const std::filesystem::path &archive, const ForeignLimits &limits,
                     const std::optional<std::string> &password, std::stop_token stop = {});
[[nodiscard]] std::expected<ForeignListing, Error>
list_foreign_archive(const std::filesystem::path &archive, const ForeignListOptions &options,
                     std::stop_token stop = {});

// Extracts the archive, or ForeignExtractOptions::paths of it, into `new_directory`, which must not
// exist yet (its parent must). A gzip / bzip2 / xz / zstd stream that holds no tar becomes one file
// in it, named (as gunzip does by default) by the archive's file name without its last extension.
[[nodiscard]] std::expected<ForeignExtractSummary, Error>
extract_foreign_archive(const std::filesystem::path &archive,
                        const std::filesystem::path &new_directory,
                        const ForeignExtractOptions &options = {}, std::stop_token stop = {});

// ---- Writing (ADR-0023 phase 4) ----
//
// Formats written: zip, 7z and tar; gzip, bzip2, xz and zstd around a tar (.tar.gz and the
// like); and gzip, bzip2, xz and zstd around one file. RAR is never written. zstd comes from
// libzstd, the rest from the 7-Zip subset.
//
// The input is read as compress reads it for a SeedArc archive: the same enumeration and names
// (one directory alone as its contents, a file or each of several inputs under its own name),
// symbolic links and junctions refused, every file checked against what was enumerated while it
// is read. Archives hold files and directories with their modification times and fixed
// permissions (0644 files, 0755 directories); names are UTF-8 (zip sets its UTF-8 flag). zip and
// 7z can be encrypted with AES-256 (ForeignCreateOptions::password). The output is written as a
// temporary next to it and renamed without replacing anything; on any failure nothing is left.

// The format `output`'s name asks for, from its last extensions: .zip, .7z, .tar, .tar.gz / .tgz,
// .tar.bz2 / .tbz2 / .tbz, .tar.xz / .txz, .tar.zst / .tzst, .gz, .bz2, .xz, .zst (any case);
// nullopt for any other name.
[[nodiscard]] std::optional<ForeignLayers>
foreign_format_for_name(const std::filesystem::path &output);

// "zip", "7z", "tar", "tar.gz", ..., "gz", "bz2", "xz", "zst": the names foreign_format_for_name
// knows, without the dot; the parser takes the same names and "tgz" and the like.
[[nodiscard]] std::string foreign_format_label(const ForeignLayers &format);
[[nodiscard]] std::optional<ForeignLayers> parse_foreign_format(std::string_view name);

// The format's own level for one of the five SeedArc tier names (smallest .. fastest): 9 7 5 3 1
// for 7z, zip, gzip, bzip2 and xz (7-Zip's -mx), 19 15 9 6 3 for zstd; 0 for a plain tar.
// invalid_argument for a name that is not a tier.
[[nodiscard]] std::expected<int, Error> foreign_level(const ForeignLayers &format,
                                                      std::string_view tier);

struct ForeignCreateOptions {
    ForeignLayers format{ForeignFormat::zip, std::nullopt};
    std::string tier = "medium";
    // Encoder threads (7z, zip, bzip2, xz); nullopt: 7-Zip's choice, every processor thread.
    // 7z and xz split their data by thread, so their bytes depend on this; zip's do not.
    std::optional<unsigned> threads;
    // Files and directories written, at most max_archive_files (solid_archive.hpp).
    std::uint64_t max_files = 2'000'000;
    // Optional; see ProgressCallback (solid_archive.hpp). Phase preparing (listing the input,
    // total 0), then encoding: the input files' bytes read, out of their listed sizes.
    ProgressCallback on_progress;
    NextName next_name; // as PackOptions::next_name
    // zip and 7z only (invalid_argument for the other formats): encrypt with AES-256 under this
    // password (UTF-8, not empty; never stored or logged). zip uses WinZip's AES scheme, which
    // leaves names, sizes and times readable, and takes printable ASCII of at most 99 characters
    // (as 7-Zip does, so that every program derives the same key); 7z encrypts the data, and with
    // encrypt_names its
    // listing too, so that nothing can be listed without the password.
    std::optional<std::string> password;
    bool encrypt_names = false; // 7z with a password only
};

struct ForeignCreateSummary {
    ForeignLayers layers;
    int level = 0;
    bool encrypted = false;
    bool names_encrypted = false;
    std::uint64_t files = 0;
    std::uint64_t directories = 0;
    std::uint64_t input_bytes = 0;
    std::uint64_t archive_bytes = 0;
};

// Writes a new archive `output` (which must not exist; its directory must) from `inputs`.
[[nodiscard]] std::expected<ForeignCreateSummary, Error>
create_foreign_archive(std::span<const std::filesystem::path> inputs,
                       const std::filesystem::path &output,
                       const ForeignCreateOptions &options = {}, std::stop_token stop = {});
} // namespace seedarc::experimental
