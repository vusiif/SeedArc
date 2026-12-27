// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The one place that writes into a file that already exists (ADR-0030 section 6): an archive that
// grows at its end. Bytes the file had when it was opened are never written to; the only other
// change is to cut the file back. Internal to libseedarc.

#include "seedarc/crc32c.hpp"
#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::internal {
class AppendFile {
  public:
    // Opens a regular file that has one name and is not reached through a link. Windows: while it
    // is open nobody else can write, rename or delete it, readers are let in. Linux: an advisory
    // lock (flock), which only keeps out programs that ask for it. A file this cannot be done to
    // is unsupported_feature; one that is in use is io_error, on Windows after waiting about 3 s
    // for the other program to let go.
    [[nodiscard]] static std::expected<AppendFile, Error> open(const std::filesystem::path &path);
    // The identity of the file at `path`, without keeping it open.
    [[nodiscard]] static std::expected<ObjectId, Error>
    identity_of(const std::filesystem::path &path);

    AppendFile(AppendFile &&) noexcept;
    AppendFile &operator=(AppendFile &&) noexcept;
    ~AppendFile();

    [[nodiscard]] const ObjectId &identity() const noexcept;
    [[nodiscard]] std::uint64_t size() const noexcept;
    [[nodiscard]] std::expected<std::vector<std::byte>, Error> read(std::uint64_t offset,
                                                                    std::uint64_t size) const;
    // At the end of the file. After a failure the file may be longer than size() says: truncate().
    [[nodiscard]] std::expected<void, Error> append(std::span<const std::byte> bytes);
    // Re-reads everything appended since open() and compares its CRC32C.
    [[nodiscard]] std::expected<void, Error> check_appended(const std::stop_token &stop) const;
    [[nodiscard]] std::expected<void, Error> flush(); // to the disk, size included
    // Cuts the file to `size`, which must not be beyond the end, and flushes.
    [[nodiscard]] std::expected<void, Error> truncate(std::uint64_t size);

  private:
    struct Impl;
    explicit AppendFile(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
} // namespace seedarc::experimental::internal
