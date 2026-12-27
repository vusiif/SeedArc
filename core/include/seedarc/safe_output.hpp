// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "seedarc/error.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

namespace seedarc::experimental {
// Candidate cumulative budgets for any object reachable through SafeOutputDirectory, counted from
// the drive root ("C:\" is depth 0; on Linux "/" is depth 0). Path units are UTF-16 code units of
// the equivalent DOS path with one separator per component; they stay below the 32767-unit NT
// path ceiling so that the output remains reachable by ordinary path-based tools. On Linux they
// are bytes of the equivalent "/a/b" path, below PATH_MAX (4096) for the same reason (ADR-0004).
inline constexpr std::size_t max_output_depth = 128;
#ifdef _WIN32
inline constexpr std::size_t max_output_path_units = 32'000;
#else
inline constexpr std::size_t max_output_path_units = 4'095;
#endif

// Identity of a file system object: volume serial number plus 128-bit file identifier (Linux:
// device number plus inode number).
struct ObjectId {
    std::uint64_t volume = 0;
    std::array<std::byte, 16> file{};

    bool operator==(const ObjectId &) const = default;
};

// Another name in the same directory for an output whose name something else took while it was
// written (UTF-8, one component); nullopt: there is none, and the output fails with
// output_conflict. Called on the thread that publishes, again when that name is taken too.
using NextName = std::function<std::optional<std::string>()>;

class SafeOutputFile;

// The largest Zone.Identifier stream (Windows' mark of the web) a file may be given.
inline constexpr std::size_t max_zone_identifier_bytes = 64 * 1024;

// What verify_owned_file expects of a file besides its bytes: what the session was given with
// set_executable() and set_zone_identifier().
struct OwnedFileExtras {
    bool executable = false;
    std::span<const std::byte> zone_identifier; // empty: no named stream at all
};

// Handle-relative output primitives. Each operation uses one basename below a pinned directory.
class SafeOutputDirectory {
  public:
    [[nodiscard]] static std::expected<SafeOutputDirectory, Error>
    open_existing(const std::filesystem::path &absolute_directory);

    [[nodiscard]] std::expected<SafeOutputDirectory, Error>
    create_child(std::string_view basename) const;

    // Buffered single-file write (at most 4 MiB), implemented on top of begin_file().
    [[nodiscard]] std::expected<void, Error> write_new_file(std::string_view basename,
                                                            std::span<const std::byte> contents,
                                                            std::uint32_t expected_crc32c,
                                                            std::stop_token stop = {}) const;

    // Streaming write: creates an exclusive temporary file in this directory. Fails with
    // output_conflict if `basename` already exists; the commit itself never replaces either.
    [[nodiscard]] std::expected<SafeOutputFile, Error> begin_file(std::string_view basename) const;

    // Creates a uniquely named temporary child directory that commit_staged() later renames to
    // `final_basename` without replacement. Fails with output_conflict if that name exists.
    [[nodiscard]] std::expected<SafeOutputDirectory, Error>
    create_staging_child(std::string_view final_basename) const;

    // Only for a directory from create_staging_child(); every handle below it must be closed.
    [[nodiscard]] std::expected<void, Error> commit_staged();
    // For the same directory, before that: what to do when the name is taken by then. Unset:
    // output_conflict.
    void set_next_name(NextName next);

    // The temporary basename (".seedarc-<hex>.tmp", ASCII) of a staging directory that has not
    // been committed, so its tree can be read by path in the meantime; otherwise nullopt.
    [[nodiscard]] std::optional<std::string> staging_name() const;

    [[nodiscard]] std::expected<ObjectId, Error> identity() const;

    // Pre-publication checks for a staged tree. Only for directories this library created or
    // opened with open_owned_child(). require_exact_children succeeds only if the directory holds
    // exactly these basenames (exact spelling) and no named data streams. verify_owned_file
    // re-reads a child with writers and deleters excluded and requires the recorded identity, one
    // link, `size` bytes and the CRC32C, and what `extras` says: no named stream but exactly the
    // Zone.Identifier given (Windows), the permissions set_executable() gave (Linux). With no
    // CRC32C given it stops before the contents: everything else is still required, the file's
    // bytes are not read. Mismatches are integrity_error.
    [[nodiscard]] std::expected<void, Error>
    require_exact_children(std::span<const std::string> basenames) const;
    [[nodiscard]] std::expected<void, Error>
    verify_owned_file(std::string_view basename, const ObjectId &expected, std::uint64_t size,
                      std::optional<std::uint32_t> crc32c, std::stop_token stop = {},
                      const OwnedFileExtras &extras = {}) const;

    // The directory's last-write time, in nanoseconds since 1970-01-01 UTC (Windows keeps 100 ns
    // steps; times before 1601 become 1601). Only for a directory this library created or opened
    // with open_owned_child(); anything created in it later changes the time again.
    [[nodiscard]] std::expected<void, Error> set_modified_time(std::int64_t unix_nanoseconds);

    // Rollback support. Both act on an existing child only if it is a non-reparse object of the
    // expected kind on the pinned volume whose identity equals `expected`; nothing is ever
    // removed by path or without that identity match.
    [[nodiscard]] std::expected<SafeOutputDirectory, Error>
    open_owned_child(std::string_view basename, const ObjectId &expected) const;
    [[nodiscard]] std::expected<void, Error>
    remove_owned_child(std::string_view basename, const ObjectId &expected, bool directory) const;

    // Only a directory created by create_child / create_staging_child may be discarded; it must
    // be empty.
    [[nodiscard]] std::expected<void, Error> discard_empty();

  private:
    friend class SafeOutputFile;
    struct Impl;
    explicit SafeOutputDirectory(std::shared_ptr<Impl> impl);
    std::shared_ptr<Impl> impl_;
};

// One file being written. Bytes go to an exclusive temporary; commit() flushes, verifies the size
// and re-reads the file against the running CRC32C, then renames it to the final name without
// replacement. A session that is destroyed or fails before a successful commit deletes its
// temporary through its own handle. After any failure the session only reports errors.
class SafeOutputFile {
  public:
    SafeOutputFile(SafeOutputFile &&) noexcept;
    SafeOutputFile &operator=(SafeOutputFile &&) noexcept;
    ~SafeOutputFile();

    [[nodiscard]] const ObjectId &identity() const noexcept;
    [[nodiscard]] std::uint64_t bytes_written() const noexcept;
    [[nodiscard]] std::uint32_t checksum() const noexcept; // CRC32C of the bytes appended so far

    [[nodiscard]] std::expected<void, Error> append(std::span<const std::byte> bytes);

    // Fills `to` with bytes written so far, a prefix as it stands. Not after commit().
    [[nodiscard]] std::expected<void, Error> read(std::uint64_t offset, std::span<std::byte> to);

    // For formats whose header depends on what follows. reserve_prefix() must come before any
    // append() and writes `size` (at most 4096) zero bytes; write_prefix() later replaces exactly
    // those bytes. The prefix is excluded from checksum() and compared byte for byte at commit.
    [[nodiscard]] std::expected<void, Error> reserve_prefix(std::size_t size);
    [[nodiscard]] std::expected<void, Error> write_prefix(std::span<const std::byte> bytes);
    // The last-write time the committed file gets, in nanoseconds since 1970-01-01 UTC (Windows
    // keeps 100 ns steps; times before 1601 become 1601). Set at commit after the last write;
    // without a call the file keeps the time it was written.
    [[nodiscard]] std::expected<void, Error> set_modified_time(std::int64_t unix_nanoseconds);
    // Linux: the committed file may be run by its owner. Below a staging directory that makes it
    // 0700 instead of 0600 (group and others get nothing there); elsewhere each read bit gets its
    // execute bit. Windows has no such bit: accepted and ignored.
    [[nodiscard]] std::expected<void, Error> set_executable(bool executable);
    // Windows: a Zone.Identifier stream with exactly these bytes (1 to max_zone_identifier_bytes)
    // is written at commit, before the time is set. Elsewhere unsupported_feature.
    [[nodiscard]] std::expected<void, Error>
    set_zone_identifier(std::span<const std::byte> contents);
    // What commit() does when the name is taken by then. Unset: output_conflict.
    void set_next_name(NextName next);
    [[nodiscard]] std::expected<void, Error> commit(std::uint64_t expected_size,
                                                    std::stop_token stop = {});

  private:
    friend class SafeOutputDirectory;
    struct Impl;
    explicit SafeOutputFile(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
} // namespace seedarc::experimental
