// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Internal to libseedarc: enumeration and bounded reading of compression input.
// Not installed and not part of the public API.

#include "seedarc/archive_path.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace seedarc::experimental::internal {
// Limits of one input enumeration (REV-002 3.4 item 10: formerly the M3 container's
// ArchiveLimits in the public header). The writer sets all three from its own bounds
// (solid_archive.cpp); the defaults bound nothing beyond what an enumeration can hold.
struct InputLimits {
    std::uint64_t max_index_bytes = std::numeric_limits<std::uint64_t>::max();  // path metadata
    std::uint64_t max_entries = std::numeric_limits<std::uint64_t>::max() - 1;  // files and dirs
    std::uint64_t max_total_output = std::numeric_limits<std::uint64_t>::max(); // file bytes
};

// Bytes counted against InputLimits::max_index_bytes per entry, on top of its path (the old M3
// index record size; kept so the limit means what it did).
inline constexpr std::uint64_t path_record_overhead = 32;

// The manifest check after enumeration takes the walker's own entry and metadata limits (the
// manifest charges the same 32 + path bytes per entry), saturated to size_t.
[[nodiscard]] inline PathLimits manifest_limits(const InputLimits &limits) noexcept {
    constexpr std::uint64_t size_max = std::numeric_limits<std::size_t>::max();
    PathLimits out;
    out.max_entries = static_cast<std::size_t>((std::min)(limits.max_entries, size_max));
    out.max_metadata_bytes = static_cast<std::size_t>((std::min)(limits.max_index_bytes, size_max));
    return out;
}

struct InputEntry {
    std::string path; // canonical archive path (UTF-8, '/' separated)
    // Native names below the input root (UTF-16 on Windows, bytes on Linux); empty: file root.
    std::vector<std::filesystem::path::string_type> components;
    bool directory = false;
    std::uint64_t size = 0;
    std::int64_t last_write = 0; // native: FILETIME ticks on Windows, nanoseconds on Linux
    ObjectId id;
};

// The entry's last-write time as nanoseconds since 1970-01-01 UTC, saturated to the int64 range
// (years 1677..2262; P6 records it in the archive).
[[nodiscard]] std::int64_t unix_nanoseconds(const InputEntry &entry) noexcept;

// One input file, opened without write sharing. read() fills the buffer except at end of file.
class InputFile {
  public:
    InputFile(InputFile &&) noexcept;
    InputFile &operator=(InputFile &&) noexcept;
    ~InputFile();

    [[nodiscard]] std::expected<std::size_t, Error> read(std::span<std::byte> buffer);
    // Reads exactly `buffer.size()` bytes at `offset` without changing the sequential read
    // position (used by bounded header/tail/container probes on an already-open handle).
    [[nodiscard]] std::expected<void, Error> read_at(std::uint64_t offset,
                                                     std::span<std::byte> buffer);
    // Moves the read position to `offset` (at most the enumerated size); only before a read.
    [[nodiscard]] std::expected<void, Error> seek(std::uint64_t offset);
    // After the last read: the file ended exactly at the enumerated size and its size and
    // last-write time are still the enumerated ones.
    [[nodiscard]] std::expected<void, Error> confirm_unchanged();
    // After reading a range that ends before the end of the file: its size and last-write time
    // are still the enumerated ones.
    [[nodiscard]] std::expected<void, Error> confirm_same_metadata();

  private:
    friend class InputTree;
    struct Impl;
    explicit InputFile(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// At most this many directory handles stay open in one DirectoryCache.
inline constexpr std::size_t max_cached_directories = 16;

// The directories leading to the last file opened through it (up to max_cached_directories of
// them), kept open: archive order puts the files of one directory together, so the next file
// usually needs one open instead of one per path component (port plan P5). Use one per thread
// and with one tree only; a held directory is the object enumerated (it is opened by name
// relative to its held parent, like an uncached one), and every file is still checked against
// its enumerated identity, size and last-write time.
class DirectoryCache {
  public:
    DirectoryCache();
    DirectoryCache(DirectoryCache &&) noexcept;
    DirectoryCache &operator=(DirectoryCache &&) noexcept;
    ~DirectoryCache();

  private:
    friend class InputTree;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A regular file or a directory tree. Below the root every object is opened relative to its
// parent handle without following reparse points; symbolic links, junctions and other reparse
// points are rejected, not skipped and not followed.
class InputTree {
  public:
    InputTree(InputTree &&) noexcept;
    InputTree &operator=(InputTree &&) noexcept;
    ~InputTree();

    [[nodiscard]] static std::expected<InputTree, Error> open(const std::filesystem::path &input);

    [[nodiscard]] bool is_directory() const noexcept;
    // The input's own name (the final component of its path) in UTF-8, checked as a one-component
    // archive path: the name an input is stored under when it is one of several, or a single file.
    // A path without one (a drive or file system root) is refused.
    [[nodiscard]] std::expected<std::string, Error> root_name() const;

    // Entries in canonical archive order with validated paths. `exclude` (the archive being
    // written) is left out by identity. Limits are enforced while enumerating.
    [[nodiscard]] std::expected<std::vector<InputEntry>, Error>
    enumerate(const InputLimits &limits, const ObjectId *exclude, std::stop_token stop) const;

    // Re-opens a file entry and checks that it is still the enumerated object. With a cache, the
    // directories it shares with the cache's last file are not opened again.
    [[nodiscard]] std::expected<InputFile, Error> open_file(const InputEntry &entry,
                                                            DirectoryCache *cache = nullptr) const;

  private:
    struct Impl;
    explicit InputTree(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
} // namespace seedarc::experimental::internal
