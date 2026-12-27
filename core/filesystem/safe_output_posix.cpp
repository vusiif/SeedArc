// SPDX-License-Identifier: GPL-3.0-or-later
// Linux implementation of SafeOutputDirectory / SafeOutputFile (ADR-0004). The Windows version
// and the shared pieces (fault hooks, budget check) are in safe_output.cpp.
#ifdef __linux__
#include "posix_common.hpp"
#include "safe_output_internal.hpp"
#include "seedarc/archive_path.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/safe_output.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h> // renameat2, RENAME_NOREPLACE (glibc)
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/utsname.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace seedarc::experimental {
namespace {
using internal::Fd;
using internal::object_id;
using internal::posix_error;

#include "safe_output_posix_tools.inc"
} // namespace

struct SafeOutputDirectory::Impl {
    Fd fd; // O_RDONLY | O_DIRECTORY
    std::shared_ptr<Impl> parent;
    dev_t device = 0;
    std::size_t depth = 0;      // components below "/"
    std::size_t path_units = 0; // bytes of the equivalent "/a/b" path
    bool created = false;
    bool discarded = false;
    bool private_tree = false; // a staging directory or below it
    std::string name;          // current name in the parent (created directories)
    std::string staged_name;   // final name of a staging directory until commit_staged()
    NextName next_name;        // when staged_name is taken
    ObjectId id;

    [[nodiscard]] std::expected<void, Error> admit(std::size_t units, bool directory) const {
        return internal::admit_output_component(depth, path_units, units, directory);
    }

    [[nodiscard]] std::expected<std::shared_ptr<Impl>, Error>
    child(Fd child_fd, std::string child_name, std::size_t units, bool own) const {
        const auto status = stat_fd(child_fd.get());
        if (!status) {
            return std::unexpected(status.error());
        }
        auto result = std::make_shared<Impl>();
        result->fd = std::move(child_fd);
        result->device = device;
        result->depth = depth + 1;
        result->path_units = path_units + 1 + units;
        result->created = own;
        result->private_tree = private_tree;
        result->name = std::move(child_name);
        result->id = object_id(*status);
        return result;
    }
};

struct SafeOutputFile::Impl {
    std::shared_ptr<SafeOutputDirectory::Impl> directory; // keeps the parent open
    Fd file;                                              // O_TMPFILE until commit
    std::string final_name;
    ObjectId id;
    Crc32c crc;
    std::uint64_t written = 0;
    bool finished = false;
    std::vector<std::byte> prefix;
    bool prefix_written = true;
    std::optional<std::int64_t> modified; // nanoseconds since 1970 to set at commit
    bool executable = false;              // execute bits to add at commit
    NextName next_name;                   // when final_name is taken

    // The temporary has no name, so it disappears when the descriptor closes. The explicit step
    // releases its space right away; if that fails the error says so.
    std::unexpected<Error> fail(Error error) {
        if (!finished) {
            finished = true;
            const auto *faults = internal::active_write_faults();
            const bool cleaned = faults != nullptr && faults->fail_explicit_cleanup
                                     ? false
                                     : ::ftruncate(file.get(), 0) == 0;
            if (!cleaned) {
                error.message += "; explicit cleanup failed; the unnamed O_TMPFILE temporary is "
                                 "released when its descriptor closes";
            }
        }
        return std::unexpected(std::move(error));
    }

    // Writes at `offset` (short writes are retried). `append` counts the bytes in `written` and,
    // with `checksum`, in the running CRC32C.
    std::expected<void, Error> write_all(std::span<const std::byte> bytes, std::uint64_t offset,
                                         bool append, bool checksum) {
        const auto *faults = internal::active_write_faults();
        std::size_t done_total = 0;
        while (done_total < bytes.size()) {
            auto count = std::min(bytes.size() - done_total, std::size_t{65536});
            if (faults != nullptr && faults->max_bytes_per_write != 0) {
                count = std::min(count, faults->max_bytes_per_write);
            }
            ssize_t done = -1;
            if (faults != nullptr && written >= faults->fail_write_at) {
                errno = ENOSPC;
            } else {
                done = ::pwrite(file.get(), bytes.data() + done_total, count,
                                static_cast<off_t>(offset + done_total));
            }
            if (done < 0 && errno == EINTR) {
                continue;
            }
            if (done <= 0 || static_cast<std::size_t>(done) > count) {
                return fail(posix_error("write temporary file", done < 0 ? errno : EIO));
            }
            const auto piece = static_cast<std::size_t>(done);
            if (checksum) {
                crc.update(bytes.subspan(done_total, piece));
            }
            done_total += piece;
            if (append) {
                written += piece;
                if (faults != nullptr && faults->after_write) {
                    faults->after_write(written);
                }
            }
        }
        return {};
    }
};

#include "safe_output_posix_directory.inc"

#include "safe_output_posix_file.inc"
} // namespace seedarc::experimental
#endif
