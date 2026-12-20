// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Reading archives of other programs (ADR-0023): zip, 7z, tar, and gzip / bzip2 / xz / zstd
// streams, including tar inside one of those streams (.tar.gz and the like); and RAR 5 / RAR 7
// (ADR-0024), multi-volume sets included. The formats are decoded by the 7-Zip subset in
// third_party/7zip and, for RAR, by unrarun in third_party/unrarun; this interface keeps both
// libraries' headers out of every caller. RAR 4 and older are recognised and refused
// (unsupported_feature); RAR self-extractors and zip files with a prefix are not recognised.
//
// Extraction writes through safe output only: everything goes into a staging directory next to
// the target, every name is checked against the archive path profile (ADR-0001, ADR-0005) after
// the conversions below, and the tree is checked again before it gets its final name. On any
// failure nothing is published and what the run created is removed by identity.
//
// Names, the same on every platform: zip and tar names are decoded as UTF-8 (names in legacy
// code pages are refused, not guessed); '\' counts as a separator like '/'; leading '/', empty
// components and '.' are dropped; ".." refuses the archive; names are brought to NFC.
// Links, devices, FIFOs, alternate data streams and 7z anti-items are not written: they are
// listed in ExtractSummary::skipped. File permissions, directory times and the Windows
// Zone.Identifier stream are not restored yet (FMT-001 open items).
#include "seedarc/error.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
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
// one byte).
inline constexpr std::string_view foreign_password_needed =
    "archive is encrypted: a password is needed";
inline constexpr std::string_view foreign_wrong_password = "wrong password";

// "7z", "zip", "tar", "gzip", "bzip2", "xz", "zstd", "rar".
[[nodiscard]] std::string_view foreign_format_name(ForeignFormat format) noexcept;

// The container, and for a gzip / bzip2 / xz / zstd stream the tar archive inside it, if any.
struct ForeignLayers {
    ForeignFormat outer = ForeignFormat::zip;
    std::optional<ForeignFormat> inner;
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
};

struct ForeignLimits {
    // Refuse (resource_limit) an archive with more entries than this, links and the like
    // included.
    std::size_t max_entries = 1'000'000;
    // Refuse (resource_limit) once the files written would exceed this many bytes.
    std::optional<std::uint64_t> max_output_bytes;
    // Refuse (resource_limit) a RAR archive whose decoding window is larger than this; the
    // window is allocated whole (ADR-0024: 1 GiB by default, RAR 7 allows up to 64 GiB). The
    // 7-Zip formats have no such check yet (FMT-001 open item).
    std::uint64_t max_dictionary_bytes = std::uint64_t{1} << 30;
};

struct ForeignListing {
    ForeignLayers layers;
    std::vector<ForeignEntry> entries;
};

struct ForeignSkipped {
    std::string path;
    ForeignEntryKind kind = ForeignEntryKind::special;
};

struct ForeignExtractOptions {
    ForeignLimits limits;
    // UTF-8; given only by the user (never stored or logged). Without one an encrypted archive
    // fails with invalid_argument.
    std::optional<std::string> password;
    // Re-read every file against the CRC32C of the bytes written before publication.
    bool recheck_contents = true;
};

struct ForeignExtractSummary {
    ForeignLayers layers;
    std::uint64_t files = 0;
    std::uint64_t directories = 0;
    std::uint64_t bytes = 0;
    std::vector<ForeignSkipped> skipped;
    // Not errors, e.g. data after the end of the archive.
    std::vector<std::string> warnings;
};

// Which format `archive` is, from its first bytes (and, for a compressed stream, the first bytes
// of what it holds); nullopt when it is none of the formats above.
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

// Extracts the whole archive into `new_directory`, which must not exist yet (its parent must).
// A gzip / bzip2 / xz / zstd stream that holds no tar becomes one file in it, named (as gunzip
// does by default) by the archive's file name without its last extension.
[[nodiscard]] std::expected<ForeignExtractSummary, Error>
extract_foreign_archive(const std::filesystem::path &archive,
                        const std::filesystem::path &new_directory,
                        const ForeignExtractOptions &options = {}, std::stop_token stop = {});
} // namespace seedarc::experimental
