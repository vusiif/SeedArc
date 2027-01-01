// SPDX-License-Identifier: GPL-3.0-or-later
#include "seedarc/safe_output.hpp"

#include "filesystem/held_file.hpp"
#include "safe_output_internal.hpp"
#include "seedarc/archive_path.hpp"
#include "seedarc/crc32c.hpp"
#include "win_common.hpp"

#include <algorithm>
#include <array>
#include <cstddef> // offsetof
#include <cstring>
#include <new> // placement new of FILE_RENAME_INFO
#include <optional>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <bcrypt.h>

#include <cstdio>

#ifndef __MINGW32__
// NtSetInformationFile is documented in the WDK (wdm.h / ntifs.h) and exported by ntdll; the
// Windows SDK winternl.h omits it. The information class is declared as ULONG rather than
// FILE_INFORMATION_CLASS: the SDK enumeration only defines FileDirectoryInformation = 1, so
// converting 10 to it would be outside the enumeration's value range (undefined behaviour). Both
// are 32-bit at the C ABI. If a future SDK declares this function, the differing signature fails
// to compile instead of hiding.
extern "C" NTSTATUS NTAPI NtSetInformationFile(HANDLE file, PIO_STATUS_BLOCK io, PVOID information,
                                               ULONG length, ULONG info_class);
#endif
#endif

namespace seedarc::experimental {
namespace internal {
namespace {
thread_local const WriteFaults *installed_faults = nullptr;
} // namespace

ScopedWriteFaults::ScopedWriteFaults(const WriteFaults &faults) noexcept
    : previous_(installed_faults) {
    installed_faults = &faults;
}

ScopedWriteFaults::~ScopedWriteFaults() { installed_faults = previous_; }

const WriteFaults *active_write_faults() noexcept { return installed_faults; }

std::expected<void, Error> admit_output_component(std::size_t depth, std::size_t path_units,
                                                  std::size_t component_units,
                                                  bool directory) noexcept {
    if (directory && (depth >= max_output_depth)) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "output directory depth limit exceeded"});
    }
    // Written to avoid overflow: path_units + 1 + component_units <= max_output_path_units.
    if (path_units >= max_output_path_units ||
        component_units > max_output_path_units - path_units - 1) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "output path length limit exceeded"});
    }
    return {};
}

bool is_volume_guid_root(std::wstring_view final_path) noexcept {
    // \\?\Volume{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}\  (case-insensitive hex digits)
    constexpr std::wstring_view prefix = L"\\\\?\\Volume{";
    constexpr std::size_t guid_chars = 36;
    if (final_path.size() != prefix.size() + guid_chars + 2 || !final_path.starts_with(prefix) ||
        final_path[prefix.size() + guid_chars] != L'}' || final_path.back() != L'\\') {
        return false;
    }
    for (std::size_t i = 0; i < guid_chars; ++i) {
        const auto c = final_path[prefix.size() + i];
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        const bool hex =
            (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
        if (dash ? c != L'-' : !hex) {
            return false;
        }
    }
    return true;
}

#ifdef _WIN32
Error win_error(std::string stage, DWORD code) {
    const bool conflict = code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS;
    return {conflict ? ErrorCode::output_conflict : ErrorCode::io_error,
            std::move(stage) + ": Windows error " + std::to_string(code)};
}

Error nt_error(std::string stage, NTSTATUS status) {
    std::array<char, 11> hex{};
    std::snprintf(hex.data(), hex.size(), "0x%08lx", static_cast<unsigned long>(status));
    auto error = win_error(std::move(stage), RtlNtStatusToDosError(status));
    error.message += " (NTSTATUS " + std::string{hex.data()} + ")";
    return error;
}

void CloseHeld::operator()(void *handle) const noexcept { CloseHandle(handle); }

std::expected<HeldFile, Error> hold_archive_file(const std::filesystem::path &path) {
    // The sharing of std::ifstream.
    const HANDLE handle =
        CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot open the archive"});
    }
    HeldFile file{handle};
    if (GetFileType(handle) != FILE_TYPE_DISK) {
        return std::unexpected(
            Error{ErrorCode::io_error, "cannot open the archive (not a regular file)"});
    }
    return file;
}

std::string ascii_for_message(std::wstring_view text) {
    std::string result;
    result.reserve(text.size());
    for (const auto c : text) {
        result += c >= 0x20 && c < 0x7f ? static_cast<char>(c) : '?';
    }
    return result;
}

NTSTATUS nt_relative(HANDLE parent, std::wstring_view name, ACCESS_MASK access, ULONG share,
                     ULONG disposition, ULONG options, ULONG attributes, ULONG object_flags,
                     HANDLE &out, PSECURITY_DESCRIPTOR security) noexcept {
    // A relative NT name with a separator would address a deeper object; callers pass exactly
    // one component, and this keeps that true even if a caller is wrong.
    constexpr NTSTATUS status_object_name_invalid = static_cast<NTSTATUS>(0xC0000033L);
    if (name.empty() || name.size() > 255 ||
        name.find_first_of(L"\\/") != std::wstring_view::npos) {
        return status_object_name_invalid;
    }
    UNICODE_STRING text{};
    text.Length = static_cast<USHORT>(name.size() * sizeof(wchar_t));
    text.MaximumLength = text.Length;
    text.Buffer = const_cast<wchar_t *>(name.data());
    OBJECT_ATTRIBUTES object{};
    InitializeObjectAttributes(&object, &text, object_flags, parent, security);
    IO_STATUS_BLOCK io{};
    HANDLE raw = INVALID_HANDLE_VALUE;
    const auto status = NtCreateFile(&raw, access, &object, &io, nullptr, attributes, share,
                                     disposition, options, nullptr, 0);
    if (status >= 0) {
        out = raw;
    }
    return status;
}

std::expected<ObjectId, Error> object_id(HANDLE handle) {
    FILE_ID_INFO info{};
    if (!GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof(info))) {
        return std::unexpected(win_error("read object identity"));
    }
    ObjectId id;
    id.volume = info.VolumeSerialNumber;
    static_assert(sizeof(info.FileId.Identifier) == sizeof(id.file));
    std::memcpy(id.file.data(), info.FileId.Identifier, id.file.size());
    return id;
}
#endif
} // namespace internal

// The Linux implementation is in safe_output_posix.cpp; other platforms get the stubs below.
#if defined(_WIN32) || !defined(__linux__)
#ifdef _WIN32
namespace {
using internal::ascii_for_message;
using internal::Handle;
using internal::nt_error;
using internal::nt_relative;
using internal::object_id;
using internal::win_error;

#include "safe_output_nt_tools.inc"
} // namespace

struct SafeOutputDirectory::Impl {
    Handle handle;
    std::shared_ptr<Impl> parent;
    std::uint64_t volume = 0;
    std::size_t depth = 0;      // components below the drive root
    std::size_t path_units = 0; // UTF-16 units of the equivalent "C:\a\b" path
    bool created = false;
    bool discarded = false;
    std::wstring staged_name; // final name of a staging directory until commit_staged()
    std::wstring temporary;   // its temporary name (".seedarc-<hex>.tmp") until then

    Impl(Handle h, std::shared_ptr<Impl> p, std::uint64_t vol, std::size_t d, std::size_t units,
         bool own)
        : handle(std::move(h)), parent(std::move(p)), volume(vol), depth(d), path_units(units),
          created(own) {
        handle.retain();
    }

    [[nodiscard]] std::expected<void, Error> admit(std::size_t units, bool directory) const {
        return internal::admit_output_component(depth, path_units, units, directory);
    }
};

struct SafeOutputFile::Impl {
    std::shared_ptr<SafeOutputDirectory::Impl> directory; // keeps the parent pinned
    Handle file;
    std::wstring temp_name;
    std::wstring final_name;
    ObjectId id;
    Crc32c crc;
    std::uint64_t written = 0;
    bool finished = false;                // committed or failed; no further writes
    std::vector<std::byte> prefix;        // reserved leading bytes, excluded from crc
    bool prefix_written = true;           // false between reserve_prefix() and write_prefix()
    std::optional<std::int64_t> modified; // FILETIME ticks to set at commit
    std::vector<std::byte> zone;          // Zone.Identifier stream to write at commit, if any

    Impl(std::shared_ptr<SafeOutputDirectory::Impl> parent, Handle handle, std::wstring temporary,
         std::wstring name, const ObjectId &identity)
        : directory(std::move(parent)), file(std::move(handle)), temp_name(std::move(temporary)),
          final_name(std::move(name)), id(identity) {}

    // Marks the temporary for deletion through its own handle. If that explicit step fails, the
    // error says so and names the temporary; closing the handle retries once more.
    std::unexpected<Error> fail(Error error) {
        if (!finished) {
            finished = true;
            const auto *faults = internal::active_write_faults();
            const auto cleanup = faults != nullptr && faults->fail_explicit_cleanup
                                     ? std::expected<void, Error>{std::unexpected(Error{
                                           ErrorCode::io_error, "handle cleanup failed: injected"})}
                                     : mark_delete(file.get());
            if (!cleanup) {
                error.message += "; " + cleanup.error().message + "; temporary " +
                                 ascii_for_message(temp_name) + " retried at handle close";
            }
            // The temporary goes when its handle closes: now, not when this object is
            // destroyed (review 2026-12-14 R6).
            file.close();
        }
        return std::unexpected(std::move(error));
    }

    // Writes at the current position (short writes are retried). `append` extends the file:
    // the bytes are counted in `written` and, unless they are the reserved prefix, in the running
    // CRC32C. A prefix rewrite (append == false) only replaces existing bytes.
    std::expected<void, Error> write_all(std::span<const std::byte> bytes, bool append,
                                         bool checksum) {
        const auto *faults = internal::active_write_faults();
        std::size_t offset = 0;
        while (offset < bytes.size()) {
            const auto requested =
                static_cast<DWORD>((std::min)(bytes.size() - offset, std::size_t{65536}));
            auto count = requested;
            if (faults != nullptr && faults->max_bytes_per_write != 0) {
                count =
                    static_cast<DWORD>((std::min)(std::size_t{count}, faults->max_bytes_per_write));
            }
            DWORD done = 0;
            BOOL ok = FALSE;
            if (faults != nullptr && written >= faults->fail_write_at) {
                SetLastError(ERROR_DISK_FULL);
            } else {
                ok = WriteFile(file.get(), bytes.data() + offset, count, &done, nullptr);
            }
            // A short write (done < requested) is legal; loop until everything is written.
            if (!ok || done == 0 || done > requested) {
                return fail(win_error("write temporary file"));
            }
            offset += done;
            if (checksum) {
                crc.update(bytes.subspan(offset - done, done));
            }
            if (append) {
                written += done;
                if (faults != nullptr && faults->after_write) {
                    faults->after_write(written);
                }
            }
        }
        return {};
    }

    std::expected<void, Error> seek(LONGLONG position, DWORD method) {
        LARGE_INTEGER distance{};
        distance.QuadPart = position;
        if (!SetFilePointerEx(file.get(), distance, nullptr, method)) {
            return fail(win_error("position temporary file"));
        }
        return {};
    }
};
#else
struct SafeOutputDirectory::Impl {};
struct SafeOutputFile::Impl {
    ObjectId id;
};
#endif

namespace {
#ifdef _WIN32
Error closed_directory() { return {ErrorCode::io_error, "directory already discarded"}; }
Error closed_session() { return {ErrorCode::io_error, "output file session is closed"}; }
#else
Error unsupported() { return {ErrorCode::unsupported_feature, "safe output requires Windows"}; }
#endif
} // namespace

#include "safe_output_directory.inc"

#include "safe_output_file.inc"
#endif // defined(_WIN32) || !defined(__linux__)
} // namespace seedarc::experimental
