// SPDX-License-Identifier: GPL-3.0-or-later
#include "filesystem/append_file.hpp"

#include "filesystem/posix_common.hpp"
#include "filesystem/safe_output_internal.hpp"
#include "filesystem/win_common.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <string>
#include <utility>

#ifdef __linux__
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace seedarc::experimental::internal {
namespace {
constexpr std::size_t io_piece = std::size_t{1} << 20;
#ifdef _WIN32
// A virus scanner or indexer often opens a file that was just written, for a moment: about 3 s,
// as SafeOutputDirectory::commit_staged() waits.
constexpr int open_retries = 30;
constexpr DWORD open_retry_ms = 100;
#endif

Error cannot_grow(std::string why) {
    return {ErrorCode::unsupported_feature, "this file cannot be appended to in place: " + why};
}

#ifdef _WIN32
using Native = Handle;

OVERLAPPED at_offset(std::uint64_t offset) {
    OVERLAPPED o{};
    o.Offset = static_cast<DWORD>(offset & 0xffffffffU);
    o.OffsetHigh = static_cast<DWORD>(offset >> 32);
    return o;
}

std::expected<std::size_t, Error> read_some(const Native &file, std::uint64_t offset,
                                            std::span<std::byte> into) {
    auto o = at_offset(offset);
    DWORD done = 0;
    if (!ReadFile(file.get(), into.data(), static_cast<DWORD>(into.size()), &done, &o)) {
        return std::unexpected(win_error("read the archive"));
    }
    return done;
}

std::expected<std::size_t, Error> write_some(const Native &file, std::uint64_t offset,
                                             std::span<const std::byte> from, bool disk_full) {
    auto o = at_offset(offset);
    DWORD done = 0;
    if (disk_full) {
        return std::unexpected(win_error("write to the archive", ERROR_DISK_FULL));
    }
    if (!WriteFile(file.get(), from.data(), static_cast<DWORD>(from.size()), &done, &o)) {
        return std::unexpected(win_error("write to the archive"));
    }
    return done;
}

std::expected<void, Error> flush_file(const Native &file) {
    if (!FlushFileBuffers(file.get())) {
        return std::unexpected(win_error("flush the archive"));
    }
    return {};
}

std::expected<void, Error> cut_file(const Native &file, std::uint64_t size) {
    FILE_END_OF_FILE_INFO end{};
    end.EndOfFile.QuadPart = static_cast<LONGLONG>(size);
    if (!SetFileInformationByHandle(file.get(), FileEndOfFileInfo, &end, sizeof(end))) {
        return std::unexpected(win_error("cut the archive back"));
    }
    return {};
}
#elif defined(__linux__)
using Native = Fd;

std::expected<std::size_t, Error> read_some(const Native &file, std::uint64_t offset,
                                            std::span<std::byte> into) {
    for (;;) {
        const auto done = ::pread(file.get(), into.data(), into.size(), static_cast<off_t>(offset));
        if (done >= 0) {
            return static_cast<std::size_t>(done);
        }
        if (errno != EINTR) {
            return std::unexpected(posix_error("read the archive"));
        }
    }
}

std::expected<std::size_t, Error> write_some(const Native &file, std::uint64_t offset,
                                             std::span<const std::byte> from, bool disk_full) {
    if (disk_full) {
        return std::unexpected(posix_error("write to the archive", ENOSPC));
    }
    for (;;) {
        const auto done =
            ::pwrite(file.get(), from.data(), from.size(), static_cast<off_t>(offset));
        if (done >= 0) {
            return static_cast<std::size_t>(done);
        }
        if (errno != EINTR) {
            return std::unexpected(posix_error("write to the archive"));
        }
    }
}

std::expected<void, Error> flush_file(const Native &file) {
    if (::fsync(file.get()) != 0) {
        return std::unexpected(posix_error("flush the archive"));
    }
    return {};
}

std::expected<void, Error> cut_file(const Native &file, std::uint64_t size) {
    if (::ftruncate(file.get(), static_cast<off_t>(size)) != 0) {
        return std::unexpected(posix_error("cut the archive back"));
    }
    return {};
}
#endif
} // namespace

#if defined(_WIN32) || defined(__linux__)
struct AppendFile::Impl {
    Native file;
    ObjectId id;
    std::uint64_t opened_size = 0;
    std::uint64_t size = 0;
    Crc32c crc; // of what was appended
    std::size_t flushes = 0;

    Impl(Native f, const ObjectId &identity, std::uint64_t bytes)
        : file(std::move(f)), id(identity), opened_size(bytes), size(bytes) {}
};

#ifdef _WIN32
std::expected<AppendFile, Error> AppendFile::open(const std::filesystem::path &path) {
    // Nothing has been read yet, so whatever happens to the file meanwhile is seen afterwards.
    HANDLE opened = INVALID_HANDLE_VALUE;
    DWORD code = ERROR_SUCCESS;
    bool in_use = false;
    for (int n = 0;; ++n) {
        opened = CreateFileW(path.c_str(), GENERIC_READ | FILE_WRITE_DATA, FILE_SHARE_READ, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                             nullptr);
        code = opened == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
        in_use = code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION;
        if (!in_use || n == open_retries) {
            break;
        }
        Sleep(open_retry_ms);
    }
    Handle file{opened};
    if (!file.valid()) {
        if (in_use) {
            return std::unexpected(Error{ErrorCode::io_error,
                                         "the archive is in use by another program (a virus "
                                         "scanner, perhaps); try again in a moment"});
        }
        if (code == ERROR_ACCESS_DENIED || code == ERROR_WRITE_PROTECT) {
            return std::unexpected(cannot_grow("it is read-only or access is denied"));
        }
        return std::unexpected(win_error("open the archive for appending", code));
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(file.get()) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(file.get(), &info)) {
        return std::unexpected(cannot_grow("not a file on a disk"));
    }
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        return std::unexpected(cannot_grow("it is a link or not a regular file"));
    }
    if (info.nNumberOfLinks != 1) {
        return std::unexpected(cannot_grow("it has more than one name (hard links)"));
    }
    const auto id = object_id(file.get());
    if (!id) {
        return std::unexpected(cannot_grow("the drive gives files no lasting identity"));
    }
    const auto size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    return AppendFile{std::make_unique<Impl>(std::move(file), *id, size)};
}

std::expected<ObjectId, Error> AppendFile::identity_of(const std::filesystem::path &path) {
    const Handle file{CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (!file.valid()) {
        return std::unexpected(win_error("open the archive"));
    }
    return object_id(file.get());
}
#else
std::expected<AppendFile, Error> AppendFile::open(const std::filesystem::path &path) {
    // O_NONBLOCK: a FIFO at the path must not make the open wait; regular files ignore it.
    Fd file{::open(path.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)};
    if (!file.valid()) {
        const int code = errno;
        if (code == EACCES || code == EPERM || code == EROFS || code == ELOOP || code == EISDIR) {
            return std::unexpected(cannot_grow("it is read-only, a link or not a regular file"));
        }
        return std::unexpected(posix_error("open the archive for appending", code));
    }
    if (::flock(file.get(), LOCK_EX | LOCK_NB) != 0) {
        if (errno == EWOULDBLOCK) {
            return std::unexpected(
                Error{ErrorCode::io_error, "the archive is in use by another program"});
        }
        return std::unexpected(cannot_grow("it cannot be locked"));
    }
    struct stat status{};
    if (::fstat(file.get(), &status) != 0) {
        return std::unexpected(posix_error("inspect the archive"));
    }
    if (!S_ISREG(status.st_mode) || status.st_size < 0) {
        return std::unexpected(cannot_grow("it is not a regular file"));
    }
    if (status.st_nlink != 1) {
        return std::unexpected(cannot_grow("it has more than one name (hard links)"));
    }
    if (auto ok = require_supported_filesystem(file.get()); !ok) {
        return std::unexpected(cannot_grow(ok.error().message));
    }
    const auto id = object_id(status);
    return AppendFile{
        std::make_unique<Impl>(std::move(file), id, static_cast<std::uint64_t>(status.st_size))};
}

std::expected<ObjectId, Error> AppendFile::identity_of(const std::filesystem::path &path) {
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0) {
        return std::unexpected(posix_error("inspect the archive"));
    }
    return object_id(status);
}
#endif

std::expected<std::vector<std::byte>, Error> AppendFile::read(std::uint64_t offset,
                                                              std::uint64_t size) const {
    if (offset > impl_->size || size > impl_->size - offset) {
        return std::unexpected(
            Error{ErrorCode::malformed_archive, "solid archive: range outside the archive"});
    }
    std::vector<std::byte> bytes;
    try {
        bytes.resize(static_cast<std::size_t>(size));
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory reading the archive"});
    }
    for (std::size_t at = 0; at < bytes.size();) {
        const auto piece = std::span{bytes}.subspan(at, std::min(bytes.size() - at, io_piece));
        const auto got = read_some(impl_->file, offset + at, piece);
        if (!got) {
            return std::unexpected(got.error());
        }
        if (*got == 0 || *got > piece.size()) {
            return std::unexpected(Error{ErrorCode::io_error, "the archive ended while reading"});
        }
        at += *got;
    }
    return bytes;
}

std::expected<void, Error> AppendFile::append(std::span<const std::byte> bytes) {
    if (bytes.size() >
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - impl_->size) {
        return std::unexpected(Error{ErrorCode::resource_limit, "the archive would be too large"});
    }
    const auto *faults = active_write_faults();
    while (!bytes.empty()) {
        auto count = std::min(bytes.size(), io_piece);
        if (faults != nullptr && faults->max_bytes_per_write != 0) {
            count = std::min(count, faults->max_bytes_per_write);
        }
        const bool full =
            faults != nullptr && impl_->size - impl_->opened_size >= faults->fail_write_at;
        const auto done = write_some(impl_->file, impl_->size, bytes.first(count), full);
        if (!done) {
            return std::unexpected(done.error());
        }
        if (*done == 0 || *done > count) {
            return std::unexpected(Error{ErrorCode::io_error, "write to the archive: no progress"});
        }
        impl_->crc.update(bytes.first(*done));
        impl_->size += *done;
        bytes = bytes.subspan(*done);
        if (faults != nullptr && faults->after_append) {
            faults->after_append(impl_->size);
        }
    }
    return {};
}

std::expected<void, Error> AppendFile::check_appended(const std::stop_token &stop) const {
    const auto *faults = active_write_faults();
    Crc32c crc;
    for (auto at = impl_->opened_size; at < impl_->size;) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "appending cancelled"});
        }
        auto piece = read(at, std::min<std::uint64_t>(impl_->size - at, io_piece));
        if (!piece) {
            return std::unexpected(piece.error());
        }
        if (faults != nullptr && faults->corrupt_append_read_back) {
            piece->front() ^= std::byte{1};
        }
        crc.update(*piece);
        at += piece->size();
    }
    if (crc.value() != impl_->crc.value()) {
        return std::unexpected(
            Error{ErrorCode::integrity_error, "the bytes appended do not read back"});
    }
    return {};
}

std::expected<void, Error> AppendFile::flush() {
    const auto *faults = active_write_faults();
    ++impl_->flushes;
    if (faults != nullptr && faults->fail_append_flush == impl_->flushes) {
        return std::unexpected(Error{ErrorCode::io_error, "flush the archive: injected"});
    }
    return flush_file(impl_->file);
}

std::expected<void, Error> AppendFile::truncate(std::uint64_t size) {
    // Not compared with size(): a failed write may have left more.
    const auto *faults = active_write_faults();
    if (size > impl_->size) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "cutting back cannot make a file longer"});
    }
    if (faults != nullptr && faults->fail_append_truncate) {
        return std::unexpected(Error{ErrorCode::io_error, "cut the archive back: injected"});
    }
    if (auto r = cut_file(impl_->file, size); !r) {
        return r;
    }
    impl_->size = size;
    return flush_file(impl_->file);
}
#else
struct AppendFile::Impl {
    ObjectId id;
    std::uint64_t size = 0;
};
std::expected<AppendFile, Error> AppendFile::open(const std::filesystem::path &) {
    return std::unexpected(cannot_grow("only on Windows and Linux"));
}
std::expected<ObjectId, Error> AppendFile::identity_of(const std::filesystem::path &) {
    return std::unexpected(cannot_grow("only on Windows and Linux"));
}
std::expected<std::vector<std::byte>, Error> AppendFile::read(std::uint64_t, std::uint64_t) const {
    return std::unexpected(cannot_grow("only on Windows and Linux"));
}
std::expected<void, Error> AppendFile::append(std::span<const std::byte>) {
    return std::unexpected(cannot_grow("only on Windows and Linux"));
}
std::expected<void, Error> AppendFile::check_appended(const std::stop_token &) const {
    return std::unexpected(cannot_grow("only on Windows and Linux"));
}
std::expected<void, Error> AppendFile::flush() {
    return std::unexpected(cannot_grow("only on Windows and Linux"));
}
std::expected<void, Error> AppendFile::truncate(std::uint64_t) {
    return std::unexpected(cannot_grow("only on Windows and Linux"));
}
#endif

AppendFile::AppendFile(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AppendFile::AppendFile(AppendFile &&) noexcept = default;
AppendFile &AppendFile::operator=(AppendFile &&) noexcept = default;
AppendFile::~AppendFile() = default;
const ObjectId &AppendFile::identity() const noexcept { return impl_->id; }
std::uint64_t AppendFile::size() const noexcept { return impl_->size; }
} // namespace seedarc::experimental::internal
