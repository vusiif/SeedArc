// SPDX-License-Identifier: GPL-3.0-or-later
// SafeOutputDirectory methods, included inside safe_output_posix.cpp (moved verbatim, REF-003).
SafeOutputDirectory::SafeOutputDirectory(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}

std::expected<SafeOutputDirectory, Error>
SafeOutputDirectory::open_existing(const std::filesystem::path &path) {
    const auto &native = path.native();
    if (native.empty() || native.front() != '/' || native.size() > 4096 ||
        native.find('\0') != std::string::npos) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "requires an absolute local directory"});
    }
    Fd current{::open("/", O_PATH | O_DIRECTORY | O_CLOEXEC)};
    if (!current.valid()) {
        return std::unexpected(posix_error("open file system root"));
    }
    std::vector<std::string> components;
    for (std::size_t begin = 1; begin < native.size();) {
        const auto end = native.find('/', begin);
        const auto component =
            native.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
        const bool trailing = end == native.size() - 1;
        if (component.empty() || component == "." || component == ".." || component.size() > 255 ||
            components.size() + 1 > 64) {
            return std::unexpected(Error{ErrorCode::unsafe_path, "unsafe output root component"});
        }
        components.push_back(component);
        if (end == std::string::npos || trailing) {
            break;
        }
        begin = end + 1;
    }
    std::size_t depth = 0;
    std::size_t units = 0;
    for (std::size_t i = 0; i < components.size(); ++i) {
        const auto &component = components[i];
        if (auto admitted = internal::admit_output_component(depth, units, component.size(), true);
            !admitted) {
            return std::unexpected(admitted.error());
        }
        const bool last = i + 1 == components.size();
        // Intermediate directories need only search permission; the target is opened for reading
        // so that it can be listed and synced. O_NOFOLLOW: a symbolic link anywhere fails.
        Fd next{::openat(current.get(), component.c_str(),
                         (last ? O_RDONLY : O_PATH) | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
        if (!next.valid()) {
            const auto code = errno;
            if (code == ELOOP || code == ENOTDIR) {
                return std::unexpected(Error{ErrorCode::unsafe_path,
                                             "output root contains a symbolic link or a "
                                             "non-directory component"});
            }
            return std::unexpected(posix_error("open output root component", code));
        }
        const auto status = stat_fd(next.get());
        if (!status) {
            return std::unexpected(status.error());
        }
        if (!S_ISDIR(status->st_mode)) {
            return std::unexpected(Error{ErrorCode::unsafe_path,
                                         "output root contains a symbolic link or a "
                                         "non-directory component"});
        }
        current = std::move(next);
        ++depth;
        units += 1 + component.size();
    }
    if (components.empty()) {
        current = Fd{::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
        if (!current.valid()) {
            return std::unexpected(posix_error("open file system root"));
        }
    }
    const auto status = stat_fd(current.get());
    if (!status) {
        return std::unexpected(status.error());
    }
    if (auto supported = internal::require_supported_filesystem(current.get()); !supported) {
        return std::unexpected(supported.error());
    }
    if (auto protected_parent = require_protected_parent(*status); !protected_parent) {
        return std::unexpected(protected_parent.error());
    }
    auto impl = std::make_shared<Impl>();
    impl->fd = std::move(current);
    impl->device = status->st_dev;
    impl->depth = depth;
    impl->path_units = units;
    impl->id = object_id(*status);
    return SafeOutputDirectory{std::move(impl)};
}

std::expected<SafeOutputDirectory, Error>
SafeOutputDirectory::create_child(std::string_view basename) const {
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    if (auto admitted = impl_->admit(name->size(), true); !admitted) {
        return std::unexpected(admitted.error());
    }
    // 0755, not 0777: open_new_directory would take the group and other write bits away anyway
    // (no sticky bit), so the final mode is the same, and a permissive umask no longer leaves a
    // moment in which others may write to it (review 2026-12-14 R3).
    if (::mkdirat(impl_->fd.get(), name->c_str(),
                  impl_->private_tree ? private_directory_mode : 0755) != 0) {
        return std::unexpected(posix_error("create directory"));
    }
    // REV-002 4.2 item 8: a later step failing takes the new directory back out, only if it is
    // still an empty directory of ours (rmdir refuses a non-empty one).
    const auto rollback = [&](const std::string &created) {
        remove_new_directory(impl_->fd.get(), created, impl_->device);
    };
    auto fd = open_new_directory(impl_->fd.get(), *name, impl_->device, impl_->private_tree);
    if (!fd) {
        rollback(*name);
        return std::unexpected(fd.error());
    }
    const auto units = name->size();
    const auto created = *name;
    auto child = impl_->child(std::move(*fd), std::move(*name), units, true);
    if (!child) {
        rollback(created);
        return std::unexpected(child.error());
    }
    (*child)->parent = impl_;
    return SafeOutputDirectory{std::move(*child)};
}

std::expected<void, Error> SafeOutputDirectory::write_new_file(std::string_view basename,
                                                               std::span<const std::byte> contents,
                                                               std::uint32_t expected_crc32c,
                                                               std::stop_token stop) const {
    if (contents.size() > 4 * 1024 * 1024) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "buffered write is limited to 4 MiB"});
    }
    if (stop.stop_requested()) {
        return std::unexpected(Error{ErrorCode::cancelled, "write cancelled before creation"});
    }
    auto file = begin_file(basename);
    if (!file) {
        return std::unexpected(file.error());
    }
    constexpr std::size_t piece = 65536;
    for (std::size_t offset = 0; offset < contents.size(); offset += piece) {
        if (stop.stop_requested()) {
            return file->impl_->fail({ErrorCode::cancelled, "write cancelled"});
        }
        const auto count = std::min(piece, contents.size() - offset);
        if (auto appended = file->append(contents.subspan(offset, count)); !appended) {
            return appended;
        }
    }
    if (file->checksum() != expected_crc32c) {
        return file->impl_->fail({ErrorCode::integrity_error, "content CRC32C mismatch"});
    }
    return file->commit(contents.size(), std::move(stop));
}

std::expected<SafeOutputFile, Error>
SafeOutputDirectory::begin_file(std::string_view basename) const {
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    if (auto admitted = impl_->admit(std::max(name->size(), temporary_name_units), false);
        !admitted) {
        return std::unexpected(admitted.error());
    }
    if (auto absent = require_absent(impl_->fd.get(), *name); !absent) {
        return std::unexpected(absent.error());
    }
    // No O_EXCL: that would forbid the later linkat(). The file has no name until commit.
    Fd file{::openat(impl_->fd.get(), ".", O_TMPFILE | O_RDWR | O_CLOEXEC,
                     impl_->private_tree ? private_file_mode : 0666)};
    if (!file.valid()) {
        const auto code = errno;
        if (code == EOPNOTSUPP || code == EISDIR || code == EINVAL) {
            return std::unexpected(
                Error{ErrorCode::unsupported_feature, "file system does not support O_TMPFILE"});
        }
        return std::unexpected(posix_error("create temporary file", code));
    }
    const auto status = stat_fd(file.get());
    if (!status) {
        return std::unexpected(status.error());
    }
    if (auto kind = require_kind(*status, impl_->device, false); !kind) {
        return std::unexpected(kind.error());
    }
    if (impl_->private_tree && ::fchmod(file.get(), private_file_mode) != 0) {
        return std::unexpected(posix_error("restrict temporary file"));
    }
    auto session = std::make_unique<SafeOutputFile::Impl>();
    session->directory = impl_;
    session->file = std::move(file);
    session->final_name = std::move(*name);
    session->id = object_id(*status);
    return SafeOutputFile{std::move(session)};
}

std::expected<SafeOutputDirectory, Error>
SafeOutputDirectory::create_staging_child(std::string_view final_basename) const {
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(final_basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto units = std::max(name->size(), temporary_name_units);
    if (auto admitted = impl_->admit(units, true); !admitted) {
        return std::unexpected(admitted.error());
    }
    if (auto absent = require_absent(impl_->fd.get(), *name); !absent) {
        return std::unexpected(absent.error());
    }
    auto temp_name = temporary_name();
    if (!temp_name) {
        return std::unexpected(temp_name.error());
    }
    if (::mkdirat(impl_->fd.get(), temp_name->c_str(), private_directory_mode) != 0) {
        return std::unexpected(posix_error("create staging directory"));
    }
    // Review 2026-12-14 R4: a failure after mkdirat takes the staging directory back out, as
    // create_child does; it used to stay behind as an empty .seedarc-*.tmp.
    auto fd = open_new_directory(impl_->fd.get(), *temp_name, impl_->device, true);
    if (!fd) {
        remove_new_directory(impl_->fd.get(), *temp_name, impl_->device);
        return std::unexpected(fd.error());
    }
    const auto created = *temp_name;
    auto staged = impl_->child(std::move(*fd), std::move(*temp_name), units, true);
    if (!staged) {
        remove_new_directory(impl_->fd.get(), created, impl_->device);
        return std::unexpected(staged.error());
    }
    (*staged)->parent = impl_;
    (*staged)->private_tree = true;
    (*staged)->staged_name = std::move(*name);
    return SafeOutputDirectory{std::move(*staged)};
}

void SafeOutputDirectory::set_next_name(NextName next) {
    if (impl_) {
        impl_->next_name = std::move(next);
    }
}

std::optional<std::string> SafeOutputDirectory::staging_name() const {
    if (!impl_ || impl_->discarded || impl_->staged_name.empty()) {
        return std::nullopt;
    }
    return impl_->name;
}

std::expected<void, Error> SafeOutputDirectory::commit_staged() {
    if (!impl_ || impl_->discarded || impl_->staged_name.empty() || !impl_->parent) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "not an uncommitted staging directory"});
    }
    // Make every file and directory of the tree durable before it gets its final name: files
    // below a staging directory skip their own fsync (DES-002). syncfs() flushes the whole file
    // system the tree is on. A failure publishes nothing; the caller removes the staging tree.
    const auto *faults = internal::active_write_faults();
    if (faults != nullptr && faults->fail_tree_sync) {
        return std::unexpected(posix_error("flush staged tree", EIO));
    }
    if (::syncfs(impl_->fd.get()) != 0) {
        return std::unexpected(posix_error("flush staged tree"));
    }
    const int parent = impl_->parent->fd.get();
    const auto names_us = [this, parent](const std::string &name) {
        struct stat status{};
        return stat_child(parent, name, status) == 0 && S_ISDIR(status.st_mode) &&
               object_id(status) == impl_->id;
    };
    if (!names_us(impl_->name)) {
        return std::unexpected(staged_changed("staging directory was moved or replaced"));
    }
    // The paths below were budgeted with this many bytes for the name (create_staging_child).
    const auto budgeted = std::max(impl_->staged_name.size(), temporary_name_units);
    for (int n = 0; ::renameat2(parent, impl_->name.c_str(), parent, impl_->staged_name.c_str(),
                                RENAME_NOREPLACE) != 0;
         ++n) {
        const auto code = errno;
        if (code == EEXIST) {
            auto other = next_free_name(n, impl_->next_name,
                                        [&](std::size_t units) -> std::expected<void, Error> {
                                            if (units > budgeted) {
                                                return std::unexpected(internal::name_taken());
                                            }
                                            return {};
                                        });
            if (!other) {
                return std::unexpected(other.error());
            }
            impl_->staged_name = std::move(*other);
            continue;
        }
        if (code == EINVAL || code == ENOSYS) {
            return std::unexpected(Error{ErrorCode::unsupported_feature,
                                         "file system does not support RENAME_NOREPLACE"});
        }
        return std::unexpected(posix_error("commit without replacement", code));
    }
    if (!names_us(impl_->staged_name)) {
        return std::unexpected(
            staged_changed("a different object was published under the target name"));
    }
    impl_->name = std::move(impl_->staged_name);
    impl_->staged_name.clear();
    (void)::fsync(parent); // best effort, as on Windows (no directory flush there)
    return {};
}

std::expected<ObjectId, Error> SafeOutputDirectory::identity() const {
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    const auto status = stat_fd(impl_->fd.get());
    if (!status) {
        return std::unexpected(status.error());
    }
    return object_id(*status);
}

std::expected<void, Error>
SafeOutputDirectory::require_exact_children(std::span<const std::string> basenames) const {
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    std::vector<std::string> expected;
    expected.reserve(basenames.size());
    for (const auto &basename : basenames) {
        auto name = leaf(basename);
        if (!name) {
            return std::unexpected(name.error());
        }
        expected.push_back(std::move(*name));
    }
    std::ranges::sort(expected);
    if (std::ranges::adjacent_find(expected) != expected.end()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "duplicate expected child"});
    }
    const auto status = stat_fd(impl_->fd.get());
    if (!status) {
        return std::unexpected(status.error());
    }
    if (impl_->private_tree &&
        (status->st_uid != ::geteuid() || (status->st_mode & 07777) != private_directory_mode)) {
        return std::unexpected(staged_changed("directory owner or permissions"));
    }
    if (auto attributes = require_no_user_xattrs(impl_->fd.get()); !attributes) {
        return attributes;
    }
    const auto names = list_names(impl_->fd.get());
    if (!names) {
        return std::unexpected(names.error());
    }
    // Each expected name is ticked off once (REV-002 4.2 item 7): a listing that repeated a name
    // could otherwise make up for a missing one in a plain count.
    std::vector<char> seen(expected.size(), 0);
    for (const auto &name : *names) {
        // Exact bytes: a name that differs only in case is still a foreign object.
        const auto at = std::ranges::lower_bound(expected, name);
        if (at == expected.end() || *at != name) {
            return std::unexpected(staged_changed("unexpected entry"));
        }
        auto &mark = seen[static_cast<std::size_t>(at - expected.begin())];
        if (mark != 0) {
            return std::unexpected(staged_changed("repeated entry"));
        }
        mark = 1;
    }
    if (std::ranges::find(seen, 0) != seen.end()) {
        return std::unexpected(staged_changed("entry missing"));
    }
    return {};
}

std::expected<void, Error> SafeOutputDirectory::set_modified_time(std::int64_t unix_nanoseconds) {
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    const timespec times[2] = {{0, UTIME_OMIT}, to_timespec(unix_nanoseconds)};
    if (::futimens(impl_->fd.get(), times) != 0) {
        return std::unexpected(posix_error("set directory modification time"));
    }
    return {};
}

std::expected<void, Error>
SafeOutputDirectory::verify_owned_file(std::string_view basename, const ObjectId &expected,
                                       std::uint64_t size, std::optional<std::uint32_t> crc32c,
                                       std::stop_token stop, const OwnedFileExtras &extras) const {
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    // O_NONBLOCK: a FIFO substituted for the file must not block the open.
    const Fd file{::openat(impl_->fd.get(), name->c_str(),
                           O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC)};
    if (!file.valid()) {
        if (errno == ELOOP) {
            return std::unexpected(staged_changed("file replaced by a symbolic link"));
        }
        return std::unexpected(posix_error("open staged file for verification"));
    }
    const auto status = stat_fd(file.get());
    if (!status) {
        return std::unexpected(status.error());
    }
    if (auto kind = require_kind(*status, impl_->device, false); !kind) {
        return kind;
    }
    if (object_id(*status) != expected) {
        return std::unexpected(staged_changed("file replaced"));
    }
    if (status->st_nlink != 1 || status->st_size < 0 ||
        static_cast<std::uint64_t>(status->st_size) != size) {
        return std::unexpected(staged_changed("file size or links"));
    }
    if (!extras.zone_identifier.empty()) {
        return std::unexpected(
            Error{ErrorCode::unsupported_feature, "Zone.Identifier streams exist only on Windows"});
    }
    if (impl_->private_tree &&
        (status->st_uid != ::geteuid() ||
         (status->st_mode & 07777) !=
             (extras.executable ? private_executable_mode : private_file_mode))) {
        return std::unexpected(staged_changed("file owner or permissions"));
    }
    if (auto attributes = require_no_user_xattrs(file.get()); !attributes) {
        return attributes;
    }
    if (!crc32c) {
        return {}; // contents not re-read (ExtractOptions::recheck_contents)
    }
    Crc32c crc;
    std::vector<std::byte> buffer(static_cast<std::size_t>(std::min(size, std::uint64_t{65536})));
    std::uint64_t position = 0;
    while (position < size) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "operation cancelled"});
        }
        const auto count =
            static_cast<std::size_t>(std::min(size - position, std::uint64_t{buffer.size()}));
        const auto got = ::pread(file.get(), buffer.data(), count, static_cast<off_t>(position));
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0 || static_cast<std::size_t>(got) > count) {
            return std::unexpected(posix_error("re-read staged file", got < 0 ? errno : EIO));
        }
        crc.update(std::span{buffer}.first(static_cast<std::size_t>(got)));
        position += static_cast<std::uint64_t>(got);
    }
    const auto *faults = internal::active_write_faults();
    if (crc.value() != *crc32c || (faults != nullptr && faults->corrupt_verify)) {
        return std::unexpected(staged_changed("file content"));
    }
    return {};
}

std::expected<SafeOutputDirectory, Error>
SafeOutputDirectory::open_owned_child(std::string_view basename, const ObjectId &expected) const {
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    if (auto admitted = impl_->admit(name->size(), true); !admitted) {
        return std::unexpected(admitted.error());
    }
    Fd fd{
        ::openat(impl_->fd.get(), name->c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    if (!fd.valid()) {
        if (errno == ELOOP || errno == ENOTDIR) {
            return std::unexpected(
                Error{ErrorCode::unsafe_path, "output directory was replaced by another object"});
        }
        return std::unexpected(posix_error("open owned directory"));
    }
    const auto status = stat_fd(fd.get());
    if (!status) {
        return std::unexpected(status.error());
    }
    if (auto kind = require_kind(*status, impl_->device, true); !kind) {
        return std::unexpected(kind.error());
    }
    if (object_id(*status) != expected) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "output directory was replaced by another object"});
    }
    const auto units = name->size();
    auto child = impl_->child(std::move(fd), std::move(*name), units, false);
    if (!child) {
        return std::unexpected(child.error());
    }
    (*child)->parent = impl_;
    return SafeOutputDirectory{std::move(*child)};
}

std::expected<void, Error> SafeOutputDirectory::remove_owned_child(std::string_view basename,
                                                                   const ObjectId &expected,
                                                                   bool directory) const {
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    struct stat status{};
    if (stat_child(impl_->fd.get(), *name, status) != 0) {
        return std::unexpected(posix_error("inspect object for removal"));
    }
    if (auto kind = require_kind(status, impl_->device, directory); !kind) {
        return kind;
    }
    if (object_id(status) != expected) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "refusing to remove an object this run did not create"});
    }
    if (::unlinkat(impl_->fd.get(), name->c_str(), directory ? AT_REMOVEDIR : 0) != 0) {
        return std::unexpected(posix_error("remove owned object"));
    }
    return {};
}

std::expected<void, Error> SafeOutputDirectory::discard_empty() {
    if (!impl_ || !impl_->created || impl_->discarded || !impl_->parent) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "cannot discard an existing or discarded directory"});
    }
    const int parent = impl_->parent->fd.get();
    struct stat status{};
    if (stat_child(parent, impl_->name, status) != 0) {
        return std::unexpected(posix_error("inspect directory for removal"));
    }
    if (!S_ISDIR(status.st_mode) || object_id(status) != impl_->id) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "refusing to remove an object this run did not create"});
    }
    if (::unlinkat(parent, impl_->name.c_str(), AT_REMOVEDIR) != 0) {
        return std::unexpected(posix_error("remove empty directory"));
    }
    impl_->discarded = true;
    impl_->fd = Fd{};
    return {};
}
