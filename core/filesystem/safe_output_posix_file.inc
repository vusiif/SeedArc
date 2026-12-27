// SPDX-License-Identifier: GPL-3.0-or-later
// SafeOutputFile methods, included inside safe_output_posix.cpp (moved verbatim, REF-003).
SafeOutputFile::SafeOutputFile(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SafeOutputFile::SafeOutputFile(SafeOutputFile &&) noexcept = default;
SafeOutputFile &SafeOutputFile::operator=(SafeOutputFile &&) noexcept = default;
SafeOutputFile::~SafeOutputFile() = default;

// A moved-from session has no Impl: the accessors answer "nothing" (REV-002 4.2 item 9).
const ObjectId &SafeOutputFile::identity() const noexcept {
    static const ObjectId none{};
    return impl_ ? impl_->id : none;
}
std::uint64_t SafeOutputFile::bytes_written() const noexcept { return impl_ ? impl_->written : 0; }
std::uint32_t SafeOutputFile::checksum() const noexcept { return impl_ ? impl_->crc.value() : 0; }

std::expected<void, Error> SafeOutputFile::append(std::span<const std::byte> bytes) {
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    return impl_->write_all(bytes, impl_->written, true, true);
}

std::expected<void, Error> SafeOutputFile::read(std::uint64_t offset, std::span<std::byte> to) {
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    if (offset > impl_->written || to.size() > impl_->written - offset) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "read outside the output"});
    }
    while (!to.empty()) {
        const auto got =
            ::pread(impl_->file.get(), to.data(), to.size(), static_cast<off_t>(offset));
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            return impl_->fail(posix_error("read temporary file"));
        }
        offset += static_cast<std::uint64_t>(got);
        to = to.subspan(static_cast<std::size_t>(got));
    }
    return {};
}

std::expected<void, Error> SafeOutputFile::reserve_prefix(std::size_t size) {
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    if (impl_->written != 0 || !impl_->prefix.empty() || size == 0 || size > 4096) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid prefix reservation"});
    }
    impl_->prefix.assign(size, std::byte{0});
    impl_->prefix_written = false;
    return impl_->write_all(impl_->prefix, 0, true, false);
}

std::expected<void, Error> SafeOutputFile::write_prefix(std::span<const std::byte> bytes) {
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    if (impl_->prefix.empty() || bytes.size() != impl_->prefix.size()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "prefix size mismatch"});
    }
    if (auto rewritten = impl_->write_all(bytes, 0, false, false); !rewritten) {
        return rewritten;
    }
    impl_->prefix.assign(bytes.begin(), bytes.end());
    impl_->prefix_written = true;
    return {};
}

std::expected<void, Error> SafeOutputFile::set_modified_time(std::int64_t unix_nanoseconds) {
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    impl_->modified = unix_nanoseconds;
    return {};
}

std::expected<void, Error> SafeOutputFile::set_executable(bool executable) {
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    impl_->executable = executable;
    return {};
}

std::expected<void, Error> SafeOutputFile::set_zone_identifier(std::span<const std::byte>) {
    return std::unexpected(
        Error{ErrorCode::unsupported_feature, "Zone.Identifier streams exist only on Windows"});
}

void SafeOutputFile::set_next_name(NextName next) {
    if (impl_) {
        impl_->next_name = std::move(next);
    }
}

std::expected<void, Error> SafeOutputFile::commit(std::uint64_t expected_size,
                                                  std::stop_token stop) {
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    const auto *faults = internal::active_write_faults();
    const int file = impl_->file.get();
    if (impl_->written != expected_size) {
        return impl_->fail({ErrorCode::integrity_error, "output size differs from expected size"});
    }
    if (!impl_->prefix_written) {
        return impl_->fail({ErrorCode::invalid_argument, "reserved prefix was never written"});
    }
    // In a staging tree the flush waits for commit_staged(), which flushes everything at once
    // before anything is published. The read-back below reads the page cache either way.
    const bool deferred = impl_->directory->private_tree && defer_staged_flush();
    if (!deferred) {
        if (faults != nullptr && faults->fail_flush) {
            return impl_->fail(posix_error("flush temporary file", EIO));
        }
        if (::fsync(file) != 0) {
            return impl_->fail(posix_error("flush temporary file"));
        }
    }
    const auto status = stat_fd(file);
    if (!status || status->st_size < 0 ||
        static_cast<std::uint64_t>(status->st_size) != impl_->written) {
        return impl_->fail(Error{ErrorCode::io_error, "verify temporary file size"});
    }
    // Re-read what reached the file system: the reserved prefix byte for byte, everything after
    // it against the CRC32C of what was appended.
    Crc32c read_back;
    bool prefix_matches = true;
    std::uint64_t position = 0;
    std::vector<std::byte> buffer(
        static_cast<std::size_t>(std::min(impl_->written, std::uint64_t{65536})));
    while (position < impl_->written) {
        if (stop.stop_requested()) { // a large file's read-back can take a while (REV-002 4.2)
            return impl_->fail({ErrorCode::cancelled, "write cancelled before commit"});
        }
        const auto count = static_cast<std::size_t>(
            std::min(impl_->written - position, std::uint64_t{buffer.size()}));
        const auto got = ::pread(file, buffer.data(), count, static_cast<off_t>(position));
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0 || static_cast<std::size_t>(got) > count) {
            return impl_->fail(posix_error("read back temporary file", got < 0 ? errno : EIO));
        }
        if (faults != nullptr && faults->corrupt_read_back) {
            buffer[0] ^= std::byte{1};
        }
        auto chunk = std::span{buffer}.first(static_cast<std::size_t>(got));
        if (position < impl_->prefix.size()) {
            const auto in_prefix = static_cast<std::size_t>(
                std::min(std::uint64_t{chunk.size()}, impl_->prefix.size() - position));
            prefix_matches = prefix_matches &&
                             std::ranges::equal(chunk.first(in_prefix),
                                                std::span{impl_->prefix}.subspan(
                                                    static_cast<std::size_t>(position), in_prefix));
            chunk = chunk.subspan(in_prefix);
        }
        read_back.update(chunk);
        position += static_cast<std::uint64_t>(got);
    }
    if (!prefix_matches || read_back.value() != impl_->crc.value()) {
        return impl_->fail({ErrorCode::integrity_error, "temporary file byte verification failed"});
    }
    if (stop.stop_requested()) {
        return impl_->fail({ErrorCode::cancelled, "write cancelled before commit"});
    }
    if (faults != nullptr && faults->fail_commit) {
        return impl_->fail(posix_error("commit without replacement", ENOSPC));
    }
    if (impl_->executable) {
        // In a staging tree the mode is 0600, so this gives 0700 (verify_owned_file expects it).
        if (::fchmod(file, impl_->directory->private_tree
                               ? private_executable_mode
                               : (status->st_mode & 07777) | ((status->st_mode & 0444) >> 2)) !=
            0) {
            return impl_->fail(posix_error("set execute permission"));
        }
    }
    if (impl_->modified) {
        const timespec times[2] = {{0, UTIME_OMIT}, to_timespec(*impl_->modified)};
        if (::futimens(file, times) != 0) {
            return impl_->fail(posix_error("set modification time"));
        }
    }
    const int directory = impl_->directory->fd.get();
    for (int n = 0; link_temporary(file, directory, impl_->final_name,
                                   faults != nullptr && faults->force_proc_link) != 0;
         ++n) {
        const auto code = errno;
        if (code == EEXIST) {
            auto other = next_free_name(n, impl_->next_name, [&](std::size_t units) {
                return impl_->directory->admit(units, false);
            });
            if (!other) {
                return impl_->fail(other.error());
            }
            impl_->final_name = std::move(*other);
            continue;
        }
        if (code == ENOENT || code == EPERM || code == ENOTSUP) {
            return impl_->fail(Error{ErrorCode::unsupported_feature,
                                     "cannot publish an O_TMPFILE here (linkat with "
                                     "AT_EMPTY_PATH and /proc/self/fd both refused)"});
        }
        return impl_->fail(posix_error("commit without replacement", code));
    }
    // The name now refers to our inode; it must be its only link.
    const auto linked = stat_fd(file);
    if (!linked || linked->st_nlink != 1) {
        impl_->finished = true;
        return std::unexpected(
            Error{ErrorCode::integrity_error, "published file has an unexpected link count"});
    }
    impl_->finished = true;
    if (!deferred) {
        (void)::fsync(directory); // best effort, as on Windows (no directory flush there)
    }
    return {};
}
