// SPDX-License-Identifier: GPL-3.0-or-later
// Linux helpers, included inside safe_output_posix.cpp (moved verbatim, REF-003).
constexpr mode_t private_directory_mode = 0700;
constexpr mode_t private_file_mode = 0600;
constexpr mode_t private_executable_mode = 0700; // SafeOutputFile::set_executable

// The nanoseconds since 1970 as a timespec (floor division: tv_nsec lies in [0, 1e9)).
timespec to_timespec(std::int64_t unix_nanoseconds) noexcept {
    auto seconds = unix_nanoseconds / 1'000'000'000;
    auto nanoseconds = unix_nanoseconds % 1'000'000'000;
    if (nanoseconds < 0) {
        --seconds;
        nanoseconds += 1'000'000'000;
    }
    return {static_cast<time_t>(seconds), static_cast<long>(nanoseconds)};
}
constexpr unsigned long procfs_magic = 0x9FA0UL;
constexpr std::size_t temporary_name_units = 9 + 32 + 4; // ".seedarc-" + 32 hex + ".tmp"

Error closed_directory() { return {ErrorCode::io_error, "directory already discarded"}; }
Error closed_session() { return {ErrorCode::io_error, "output file session is closed"}; }

// Files below a staging directory skip their own fsync and are flushed by one syncfs() before the
// tree is published (DES-002). syncfs() reports write-back errors only from Linux 5.8 on; before
// that a failed write-back could go unnoticed, so older kernels keep the per-file fsync.
bool defer_staged_flush() noexcept {
    static const bool supported = [] {
        utsname system{};
        unsigned major = 0;
        unsigned minor = 0;
        if (::uname(&system) != 0 || std::sscanf(system.release, "%u.%u", &major, &minor) != 2) {
            return false;
        }
        return major > 5 || (major == 5 && minor >= 8);
    }();
    return supported;
}

Error staged_changed(std::string what) {
    return {ErrorCode::integrity_error,
            "staged output changed before publication: " + std::move(what)};
}

// One validated basename, returned with its exact bytes. The path profile only admits text that
// is already NFC (ADR-0005), so these bytes are exactly the name stored in the archive.
std::expected<std::string, Error> leaf(std::string_view name) {
    auto components = validate_archive_path(name);
    if (!components) {
        return std::unexpected(components.error());
    }
    if (components->size() != 1) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "output operation requires one basename"});
    }
    return std::string{name};
}

std::expected<struct stat, Error> stat_fd(int fd) {
    struct stat status{};
    if (::fstat(fd, &status) != 0) {
        return std::unexpected(posix_error("read object metadata"));
    }
    return status;
}

// lstat of one child name; ENOENT is reported as nullopt-like through `missing`.
int stat_child(int directory, const std::string &name, struct stat &status) noexcept {
    return ::fstatat(directory, name.c_str(), &status, AT_SYMLINK_NOFOLLOW);
}

std::expected<void, Error> require_absent(int directory, const std::string &name) {
    struct stat status{};
    if (stat_child(directory, name, status) == 0) {
        return std::unexpected(Error{ErrorCode::output_conflict, "output name already exists"});
    }
    if (errno == ENOENT) {
        return {};
    }
    return std::unexpected(posix_error("probe output name"));
}

std::expected<std::string, Error> temporary_name() {
    std::array<unsigned char, 16> random{};
    std::size_t filled = 0;
    while (filled < random.size()) {
        const auto got = ::getrandom(random.data() + filled, random.size() - filled, 0);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::unexpected(posix_error("temporary name randomness"));
        }
        filled += static_cast<std::size_t>(got);
    }
    std::string name = ".seedarc-";
    constexpr char digits[] = "0123456789abcdef";
    for (const auto byte : random) {
        name += digits[byte >> 4U];
        name += digits[byte & 15U];
    }
    return name + ".tmp";
}

// Rejects anything but a directory / regular file on the pinned device.
std::expected<void, Error> require_kind(const struct stat &status, dev_t device, bool directory) {
    if ((directory ? !S_ISDIR(status.st_mode) : !S_ISREG(status.st_mode))) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "symbolic link or unexpected output object type"});
    }
    if (status.st_dev != device) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "output object is not on the pinned file system"});
    }
    return {};
}

// The directory in which this library creates and renames names must not let another user
// rename, remove or replace those names (ADR-0004 section 3): owned by us or root, and not
// writable by group / others unless the sticky bit is set.
std::expected<void, Error> require_protected_parent(const struct stat &status) {
    const bool trusted_owner = status.st_uid == ::geteuid() || status.st_uid == 0;
    const bool shared_write = (status.st_mode & (S_IWGRP | S_IWOTH)) != 0;
    const bool sticky = (status.st_mode & S_ISVTX) != 0;
    if (!trusted_owner || (shared_write && !sticky)) {
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "output directory can be modified by other users (owned by "
                                     "another user, or group/other-writable without the sticky "
                                     "bit)"});
    }
    return {};
}

// A staged object must carry no user extended attributes (the counterpart of NTFS named streams;
// security.* / system.* are maintained by the system and allowed).
std::expected<void, Error> require_no_user_xattrs(int fd) {
    std::vector<char> names(4096);
    for (;;) {
        const auto size = ::flistxattr(fd, names.data(), names.size());
        if (size >= 0) {
            names.resize(static_cast<std::size_t>(size));
            break;
        }
        if (errno == ENOTSUP) {
            return {};
        }
        if (errno != ERANGE || names.size() >= 65536) {
            return std::unexpected(posix_error("list extended attributes"));
        }
        names.resize(names.size() * 4);
    }
    for (std::size_t begin = 0; begin < names.size();) {
        const auto end =
            std::find(names.begin() + static_cast<std::ptrdiff_t>(begin), names.end(), '\0') -
            names.begin();
        const std::string_view name{names.data() + begin, static_cast<std::size_t>(end) - begin};
        if (name.starts_with("user.")) {
            return std::unexpected(staged_changed("unexpected extended attribute"));
        }
        begin = static_cast<std::size_t>(end) + 1;
    }
    return {};
}

// Names in a directory, read through a private duplicate of its descriptor.
std::expected<std::vector<std::string>, Error> list_names(int directory) {
    const int duplicate = ::openat(directory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (duplicate < 0) {
        return std::unexpected(posix_error("list directory"));
    }
    DIR *stream = ::fdopendir(duplicate);
    if (stream == nullptr) {
        const auto code = errno;
        ::close(duplicate);
        return std::unexpected(posix_error("list directory", code));
    }
    std::vector<std::string> names;
    for (;;) {
        errno = 0;
        const dirent *entry = ::readdir(stream);
        if (entry == nullptr) {
            const auto code = errno;
            ::closedir(stream);
            if (code != 0) {
                return std::unexpected(posix_error("list directory", code));
            }
            return names;
        }
        const std::string_view name{entry->d_name};
        if (name != "." && name != "..") {
            if (names.size() >= 1'000'000) {
                ::closedir(stream);
                return std::unexpected(
                    Error{ErrorCode::resource_limit, "directory has too many entries"});
            }
            names.emplace_back(name);
        }
    }
}

// Opens a directory this call has just created with mkdirat and checks it is ours and empty.
std::expected<Fd, Error> open_new_directory(int parent, const std::string &name, dev_t device,
                                            bool private_tree) {
    Fd fd{::openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    if (!fd.valid()) {
        return std::unexpected(posix_error("open new directory"));
    }
    const auto status = stat_fd(fd.get());
    if (!status) {
        return std::unexpected(status.error());
    }
    if (auto kind = require_kind(*status, device, true); !kind) {
        return std::unexpected(kind.error());
    }
    const auto replaced = [] {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "new directory was replaced by another object"});
    };
    if (status->st_uid != ::geteuid()) {
        return replaced();
    }
    // Review 2026-12-14 R3: the modes are narrowed first and the directory is checked for
    // emptiness last, so nothing can be added between the check and the narrowing.
    if (private_tree && ::fchmod(fd.get(), private_directory_mode) != 0) {
        return std::unexpected(posix_error("restrict new directory"));
    }
    // REV-002 4.2 item 8: mkdirat applies the umask, so with a permissive one (umask 0 gives 0777)
    // a new directory would be writable by others without the sticky bit, breaking the protected
    // parent rule (ADR-0004 section 3) for everything created inside it. Drop those write bits.
    const auto shared_write = status->st_mode & (S_IWGRP | S_IWOTH);
    if (!private_tree && shared_write != 0 && (status->st_mode & S_ISVTX) == 0 &&
        ::fchmod(fd.get(), (status->st_mode & 07777) & ~shared_write) != 0) {
        return std::unexpected(posix_error("restrict new directory"));
    }
    const auto children = list_names(fd.get());
    if (!children) {
        return std::unexpected(children.error());
    }
    if (!children->empty()) {
        return replaced();
    }
    return fd;
}

// Takes back a directory this call created with mkdirat when a later step failed (review
// 2026-12-14 R4): only if the name still holds an empty directory of ours on the pinned device.
// rmdir refuses a non-empty directory, so nothing put inside it is ever removed.
void remove_new_directory(int parent, const std::string &name, dev_t device) noexcept {
    struct stat status{};
    if (::fstatat(parent, name.c_str(), &status, AT_SYMLINK_NOFOLLOW) == 0 &&
        S_ISDIR(status.st_mode) && status.st_dev == device && status.st_uid == ::geteuid()) {
        (void)::unlinkat(parent, name.c_str(), AT_REMOVEDIR);
    }
}

// The name to try after `n` others were taken; name_taken() when there is none. `admit`: whether
// a name of that many bytes may be used.
template <typename Admit>
std::expected<std::string, Error> next_free_name(int n, const NextName &next, const Admit &admit) {
    const auto other = n < internal::max_next_names ? internal::ask_next_name(next) : std::nullopt;
    if (!other) {
        return std::unexpected(internal::name_taken());
    }
    auto valid = leaf(*other);
    if (valid) {
        if (auto admitted = admit(valid->size()); !admitted) {
            return std::unexpected(admitted.error());
        }
    }
    return valid;
}

// Publishes an O_TMPFILE without replacement. AT_EMPTY_PATH needs CAP_DAC_READ_SEARCH before
// Linux 6.10; the fallback links through procfs (verified to be procfs, not a mounted lookalike).
int link_temporary(int file, int directory, const std::string &name, bool force_proc) {
    if (!force_proc) {
        if (::linkat(file, "", directory, name.c_str(), AT_EMPTY_PATH) == 0) {
            return 0;
        }
        if (errno != ENOENT && errno != EPERM) {
            return -1;
        }
    }
    const Fd proc{::open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    struct statfs info{};
    if (!proc.valid() || ::fstatfs(proc.get(), &info) != 0 ||
        static_cast<unsigned long>(info.f_type) != procfs_magic) {
        errno = ENOTSUP;
        return -1;
    }
    const auto self = std::to_string(file);
    return ::linkat(proc.get(), self.c_str(), directory, name.c_str(), AT_SYMLINK_FOLLOW);
}
