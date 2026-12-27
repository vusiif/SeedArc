// SPDX-License-Identifier: GPL-3.0-or-later
// SafeOutputFile methods, included inside safe_output.cpp (moved verbatim, REF-003).
SafeOutputFile::SafeOutputFile(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SafeOutputFile::SafeOutputFile(SafeOutputFile &&) noexcept = default;
SafeOutputFile &SafeOutputFile::operator=(SafeOutputFile &&) noexcept = default;
SafeOutputFile::~SafeOutputFile() = default;

// A moved-from session has no Impl: the accessors answer "nothing" (REV-002 4.2 item 9).
const ObjectId &SafeOutputFile::identity() const noexcept {
    static const ObjectId none{};
    return impl_ ? impl_->id : none;
}

std::uint64_t SafeOutputFile::bytes_written() const noexcept {
#ifdef _WIN32
    return impl_ ? impl_->written : 0;
#else
    return 0;
#endif
}

std::uint32_t SafeOutputFile::checksum() const noexcept {
#ifdef _WIN32
    return impl_ ? impl_->crc.value() : 0;
#else
    return 0;
#endif
}

std::expected<void, Error> SafeOutputFile::append(std::span<const std::byte> bytes) {
#ifdef _WIN32
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    return impl_->write_all(bytes, true, true);
#else
    (void)bytes;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error> SafeOutputFile::read(std::uint64_t offset, std::span<std::byte> to) {
#ifdef _WIN32
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    if (offset > impl_->written || to.size() > impl_->written - offset) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "read outside the output"});
    }
    if (to.empty()) {
        return {};
    }
    if (auto moved = impl_->seek(static_cast<LONGLONG>(offset), FILE_BEGIN); !moved) {
        return moved;
    }
    while (!to.empty()) {
        DWORD done = 0;
        const auto count = static_cast<DWORD>((std::min)(to.size(), std::size_t{1} << 20));
        if (!ReadFile(impl_->file.get(), to.data(), count, &done, nullptr) || done == 0 ||
            done > count) {
            return impl_->fail(win_error("read temporary file"));
        }
        to = to.subspan(done);
    }
    return impl_->seek(0, FILE_END);
#else
    (void)offset;
    (void)to;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error> SafeOutputFile::reserve_prefix(std::size_t size) {
#ifdef _WIN32
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    if (impl_->written != 0 || !impl_->prefix.empty() || size == 0 || size > 4096) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid prefix reservation"});
    }
    impl_->prefix.assign(size, std::byte{0});
    impl_->prefix_written = false;
    return impl_->write_all(impl_->prefix, true, false);
#else
    (void)size;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error> SafeOutputFile::write_prefix(std::span<const std::byte> bytes) {
#ifdef _WIN32
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    if (impl_->prefix.empty() || bytes.size() != impl_->prefix.size()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "prefix size mismatch"});
    }
    if (auto moved = impl_->seek(0, FILE_BEGIN); !moved) {
        return moved;
    }
    if (auto rewritten = impl_->write_all(bytes, false, false); !rewritten) {
        return rewritten;
    }
    if (auto moved = impl_->seek(0, FILE_END); !moved) {
        return moved;
    }
    impl_->prefix.assign(bytes.begin(), bytes.end());
    impl_->prefix_written = true;
    return {};
#else
    (void)bytes;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error> SafeOutputFile::set_modified_time(std::int64_t unix_nanoseconds) {
#ifdef _WIN32
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    // FILETIME: 100 ns ticks since 1601-01-01, rounded down; 0 would mean "leave unchanged".
    constexpr std::int64_t epoch_ticks = 116'444'736'000'000'000;
    auto ticks = unix_nanoseconds / 100;
    if (unix_nanoseconds % 100 < 0) {
        --ticks;
    }
    impl_->modified = std::max<std::int64_t>(ticks + epoch_ticks, 1); // no overflow: |ticks| < 2^57
    return {};
#else
    (void)unix_nanoseconds;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error> SafeOutputFile::set_executable(bool executable) {
#ifdef _WIN32
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    (void)executable; // no execute permission bit on Windows
    return {};
#else
    (void)executable;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error>
SafeOutputFile::set_zone_identifier(std::span<const std::byte> contents) {
#ifdef _WIN32
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    if (contents.empty() || contents.size() > max_zone_identifier_bytes) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "Zone.Identifier must hold 1 to 64 KiB"});
    }
    impl_->zone.assign(contents.begin(), contents.end());
    return {};
#else
    (void)contents;
    return std::unexpected(unsupported());
#endif
}

void SafeOutputFile::set_next_name(NextName next) {
#ifdef _WIN32
    if (impl_) {
        impl_->next_name = std::move(next);
    }
#else
    (void)next;
#endif
}

std::expected<void, Error> SafeOutputFile::commit(std::uint64_t expected_size,
                                                  std::stop_token stop) {
#ifdef _WIN32
    if (!impl_ || impl_->finished) {
        return std::unexpected(closed_session());
    }
    const auto *faults = internal::active_write_faults();
    const auto file = impl_->file.get();
    if (impl_->written != expected_size) {
        return impl_->fail({ErrorCode::integrity_error, "output size differs from expected size"});
    }
    if (!impl_->prefix_written) {
        return impl_->fail({ErrorCode::invalid_argument, "reserved prefix was never written"});
    }
    if (faults != nullptr && faults->fail_flush) {
        return impl_->fail(win_error("flush temporary file", ERROR_WRITE_FAULT));
    }
    if (!FlushFileBuffers(file)) {
        return impl_->fail(win_error("flush temporary file"));
    }
    LARGE_INTEGER zero{};
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 ||
        static_cast<std::uint64_t>(size.QuadPart) != impl_->written ||
        !SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) {
        return impl_->fail(win_error("verify temporary file size/position"));
    }
    // Re-read what reached the file system: the reserved prefix byte for byte, everything after
    // it against the CRC32C of what was appended.
    Crc32c read_back;
    bool prefix_matches = true;
    std::uint64_t position = 0;
    std::vector<std::byte> buffer(
        static_cast<std::size_t>((std::min)(impl_->written, std::uint64_t{65536})));
    for (auto remaining = impl_->written; remaining != 0;) {
        if (stop.stop_requested()) { // a large file's read-back can take a while (REV-002 4.2)
            return impl_->fail({ErrorCode::cancelled, "write cancelled before commit"});
        }
        DWORD read = 0;
        const auto count = static_cast<DWORD>((std::min)(remaining, std::uint64_t{buffer.size()}));
        if (!ReadFile(file, buffer.data(), count, &read, nullptr) || read == 0 || read > count) {
            return impl_->fail(win_error("read back temporary file"));
        }
        if (faults != nullptr && faults->corrupt_read_back) {
            buffer[0] ^= std::byte{1};
        }
        auto chunk = std::span{buffer}.first(read);
        if (position < impl_->prefix.size()) {
            const auto in_prefix = static_cast<std::size_t>(
                (std::min)(std::uint64_t{read}, impl_->prefix.size() - position));
            prefix_matches = prefix_matches &&
                             std::ranges::equal(chunk.first(in_prefix),
                                                std::span{impl_->prefix}.subspan(
                                                    static_cast<std::size_t>(position), in_prefix));
            chunk = chunk.subspan(in_prefix);
        }
        read_back.update(chunk);
        position += read;
        remaining -= read;
    }
    if (!prefix_matches || read_back.value() != impl_->crc.value()) {
        return impl_->fail({ErrorCode::integrity_error, "temporary file byte verification failed"});
    }
    if (stop.stop_requested()) {
        return impl_->fail({ErrorCode::cancelled, "write cancelled before commit"});
    }
    if (faults != nullptr && faults->fail_commit) {
        return impl_->fail(win_error("commit without replacement", ERROR_DISK_FULL));
    }
    // Before the time: writing a stream changes the file's last-write time.
    if (!impl_->zone.empty()) {
        if (auto zoned = write_zone_stream(file, impl_->zone); !zoned) {
            return impl_->fail(zoned.error());
        }
    }
    if (impl_->modified) {
        FILETIME when{};
        const auto ticks = static_cast<std::uint64_t>(*impl_->modified);
        when.dwLowDateTime = static_cast<DWORD>(ticks & 0xffffffffU);
        when.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
        if (!SetFileTime(file, nullptr, nullptr, &when)) {
            return impl_->fail(win_error("set modification time"));
        }
    }
    if (const auto renamed = rename_to_free_name(
            file, impl_->final_name, impl_->next_name,
            [&](std::size_t units) { return impl_->directory->admit(units, false); });
        !renamed) {
        return impl_->fail(renamed.error());
    }
    impl_->file.retain();
    impl_->finished = true;
    // Opened without sharing: verify_owned_file would meet a sharing violation while this
    // object lives (review 2026-12-14 R6). Nothing uses the handle once finished.
    impl_->file.close();
    return {};
#else
    (void)expected_size;
    (void)stop;
    return std::unexpected(unsupported());
#endif
}
