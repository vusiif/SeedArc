// SPDX-License-Identifier: GPL-3.0-or-later
// SafeOutputDirectory methods, included inside safe_output.cpp (moved verbatim, REF-003).
SafeOutputDirectory::SafeOutputDirectory(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}

std::expected<SafeOutputDirectory, Error>
SafeOutputDirectory::open_existing(const std::filesystem::path &path) {
#ifdef _WIN32
    const auto native = path.native();
    if (native.size() < 3 || native.size() > 4096 ||
        !((native[0] >= L'A' && native[0] <= L'Z') || (native[0] >= L'a' && native[0] <= L'z')) ||
        native[1] != L':' || (native[2] != L'\\' && native[2] != L'/') ||
        native.find(L'\0') != std::wstring::npos) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "requires an absolute local drive directory"});
    }
    const std::wstring drive = native.substr(0, 2) + L"\\";
    if (GetDriveTypeW(drive.c_str()) != DRIVE_FIXED) {
        return std::unexpected(
            Error{ErrorCode::unsupported_feature, "only local fixed NTFS volumes supported"});
    }
    Handle root{CreateFileW(drive.c_str(), FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                            directory_share, nullptr, OPEN_EXISTING,
                            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (root.get() == INVALID_HANDLE_VALUE) {
        return std::unexpected(win_error("pin drive root"));
    }
    std::array<wchar_t, 32> filesystem{};
    FILE_ATTRIBUTE_TAG_INFO root_info{};
    if (!GetFileInformationByHandleEx(root.get(), FileAttributeTagInfo, &root_info,
                                      sizeof(root_info)) ||
        !GetVolumeInformationByHandleW(root.get(), nullptr, 0, nullptr, nullptr, nullptr,
                                       filesystem.data(), static_cast<DWORD>(filesystem.size()))) {
        return std::unexpected(win_error("inspect local volume"));
    }
    if ((root_info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        std::wstring_view{filesystem.data()} != L"NTFS") {
        return std::unexpected(
            Error{ErrorCode::unsupported_feature, "non-NTFS or reparse root rejected"});
    }
    // The drive letter must name the root of a volume. SUBST and similar DOS-device mappings make
    // "X:\" an arbitrary directory, which would break the depth / path budget and the trust in the
    // initial mapping.
    std::array<wchar_t, 64> final_path{};
    const auto final_length = GetFinalPathNameByHandleW(
        root.get(), final_path.data(), static_cast<DWORD>(final_path.size()), VOLUME_NAME_GUID);
    if (final_length == 0 || final_length >= final_path.size()) {
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "drive letter does not resolve to a volume root"});
    }
    if (!internal::is_volume_guid_root({final_path.data(), final_length})) {
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "drive letter is mapped to a directory, not a volume root"});
    }
    const auto root_id = object_id(root.get());
    if (!root_id) {
        return std::unexpected(root_id.error());
    }
    const auto volume = &root_id->volume;
    auto current = std::make_shared<Impl>(std::move(root), nullptr, *volume, 0, 2, false);
    std::size_t begin = 3;
    while (begin < native.size()) {
        const auto end = native.find_first_of(L"\\/", begin);
        const auto component = native.substr(begin, end == std::wstring::npos ? end : end - begin);
        if (component.empty() || component == L"." || component == L".." ||
            component.size() > 255 || component.back() == L'.' || component.back() == L' ' ||
            component.find_first_of(L":<>\"|?*") != std::wstring::npos || current->depth + 1 > 64) {
            return std::unexpected(Error{ErrorCode::unsafe_path, "unsafe output root component"});
        }
        if (auto admitted = current->admit(component.size(), true); !admitted) {
            return std::unexpected(admitted.error());
        }
        auto opened = relative_open(current->handle.get(), *volume, component, true, false);
        if (!opened) {
            return std::unexpected(opened.error());
        }
        current = std::make_shared<Impl>(std::move(*opened), current, *volume, current->depth + 1,
                                         current->path_units + 1 + component.size(), false);
        if (end == std::wstring::npos) {
            break;
        }
        begin = end + 1;
    }
    return SafeOutputDirectory{std::move(current)};
#else
    (void)path;
    return std::unexpected(unsupported());
#endif
}

std::expected<SafeOutputDirectory, Error>
SafeOutputDirectory::create_child(std::string_view basename) const {
#ifdef _WIN32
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
    auto child = relative_open(impl_->handle.get(), impl_->volume, *name, true, true);
    if (!child) {
        return std::unexpected(child.error());
    }
    return SafeOutputDirectory{std::make_shared<Impl>(std::move(*child), impl_, impl_->volume,
                                                      impl_->depth + 1,
                                                      impl_->path_units + 1 + name->size(), true)};
#else
    (void)basename;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error> SafeOutputDirectory::write_new_file(std::string_view basename,
                                                               std::span<const std::byte> contents,
                                                               std::uint32_t expected_crc32c,
                                                               std::stop_token stop) const {
#ifdef _WIN32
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
        const auto count = (std::min)(piece, contents.size() - offset);
        if (auto appended = file->append(contents.subspan(offset, count)); !appended) {
            return appended;
        }
    }
    if (file->checksum() != expected_crc32c) {
        return file->impl_->fail({ErrorCode::integrity_error, "content CRC32C mismatch"});
    }
    return file->commit(contents.size(), std::move(stop));
#else
    (void)basename;
    (void)contents;
    (void)expected_crc32c;
    (void)stop;
    return std::unexpected(unsupported());
#endif
}

std::expected<SafeOutputFile, Error>
SafeOutputDirectory::begin_file(std::string_view basename) const {
#ifdef _WIN32
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    if (auto admitted = impl_->admit((std::max)(name->size(), temporary_name_units), false);
        !admitted) {
        return std::unexpected(admitted.error());
    }
    if (auto absent = require_absent(impl_->handle.get(), *name); !absent) {
        return std::unexpected(absent.error());
    }
    auto temp_name = temporary_name();
    if (!temp_name) {
        return std::unexpected(temp_name.error());
    }
    auto file = relative_open(impl_->handle.get(), impl_->volume, *temp_name, false, true);
    if (!file) {
        return std::unexpected(file.error());
    }
    const auto id = object_id(file->get());
    if (!id) {
        return std::unexpected(id.error()); // the handle deletes the temporary when it closes
    }
    return SafeOutputFile{std::make_unique<SafeOutputFile::Impl>(
        impl_, std::move(*file), std::move(*temp_name), std::move(*name), *id)};
#else
    (void)basename;
    return std::unexpected(unsupported());
#endif
}

std::expected<SafeOutputDirectory, Error>
SafeOutputDirectory::create_staging_child(std::string_view final_basename) const {
#ifdef _WIN32
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(final_basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    // Budget with the longer of the two names so that the commit cannot push paths over budget.
    const auto units = (std::max)(name->size(), temporary_name_units);
    if (auto admitted = impl_->admit(units, true); !admitted) {
        return std::unexpected(admitted.error());
    }
    if (auto absent = require_absent(impl_->handle.get(), *name); !absent) {
        return std::unexpected(absent.error());
    }
    auto temp_name = temporary_name();
    if (!temp_name) {
        return std::unexpected(temp_name.error());
    }
    StagingSecurity security;
    if (auto built = init_staging_security(security); !built) {
        return std::unexpected(built.error());
    }
    auto child = relative_open(impl_->handle.get(), impl_->volume, *temp_name, true, true, true,
                               &security.descriptor);
    if (!child) {
        return std::unexpected(child.error());
    }
    auto staged = std::make_shared<Impl>(std::move(*child), impl_, impl_->volume, impl_->depth + 1,
                                         impl_->path_units + 1 + units, true);
    staged->staged_name = std::move(*name);
    staged->temporary = std::move(*temp_name);
    return SafeOutputDirectory{std::move(staged)};
#else
    (void)final_basename;
    return std::unexpected(unsupported());
#endif
}

void SafeOutputDirectory::set_next_name(NextName next) {
#ifdef _WIN32
    if (impl_) {
        impl_->next_name = std::move(next);
    }
#else
    (void)next;
#endif
}

std::optional<std::string> SafeOutputDirectory::staging_name() const {
#ifdef _WIN32
    if (!impl_ || impl_->discarded || impl_->staged_name.empty() || impl_->temporary.empty()) {
        return std::nullopt;
    }
    std::string out; // ".seedarc-" + hex + ".tmp": ASCII by construction
    for (const auto c : impl_->temporary) {
        out += static_cast<char>(c);
    }
    return out;
#else
    return std::nullopt;
#endif
}

std::expected<void, Error> SafeOutputDirectory::commit_staged() {
#ifdef _WIN32
    if (!impl_ || impl_->discarded || impl_->staged_name.empty()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "not an uncommitted staging directory"});
    }
    // A directory cannot be renamed while any object below it is open. Our own handles are closed
    // by contract, but indexers and scanners briefly open freshly written files, so a sharing
    // failure is retried for a bounded time (about 3 s) before it is reported.
    for (int attempt = 0;; ++attempt) {
        // A name longer than the one the tree was budgeted with can take paths past
        // max_output_path_units by less than one name, which still leaves them below NT's limit.
        const auto renamed = rename_to_free_name(
            impl_->handle.get(), impl_->staged_name, impl_->next_name,
            [&](std::size_t units) { return impl_->parent->admit(units, true); });
        if (renamed) {
            impl_->staged_name.clear();
            impl_->temporary.clear();
            return {};
        }
        if (attempt >= 30 || renamed.error().code != ErrorCode::io_error ||
            !transient_sharing_failure(GetLastError())) {
            return renamed;
        }
        Sleep(100);
    }
#else
    return std::unexpected(unsupported());
#endif
}

std::expected<ObjectId, Error> SafeOutputDirectory::identity() const {
#ifdef _WIN32
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    return object_id(impl_->handle.get());
#else
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error>
SafeOutputDirectory::require_exact_children(std::span<const std::string> basenames) const {
#ifdef _WIN32
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    std::vector<std::wstring> expected;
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
    if (auto streams = require_streams(impl_->handle.get(), true); !streams) {
        return streams;
    }
    std::vector<std::max_align_t> buffer(65536 / sizeof(std::max_align_t));
    const auto bytes = static_cast<DWORD>(buffer.size() * sizeof(std::max_align_t));
    auto info_class = FileFullDirectoryRestartInfo;
    // Each expected name is ticked off once (REV-002 4.2 item 7): a listing that repeated a name
    // could otherwise make up for a missing one in a plain count.
    std::vector<char> seen(expected.size(), 0);
    const auto malformed_listing = [] {
        return std::unexpected(Error{ErrorCode::io_error, "staged directory listing is malformed"});
    };
    for (;;) {
        if (!GetFileInformationByHandleEx(impl_->handle.get(), info_class, buffer.data(), bytes)) {
            if (GetLastError() == ERROR_NO_MORE_FILES) {
                break;
            }
            return std::unexpected(win_error("list staged directory"));
        }
        info_class = FileFullDirectoryInfo;
        const auto *base = reinterpret_cast<const std::byte *>(buffer.data());
        constexpr auto header = offsetof(FILE_FULL_DIR_INFO, FileName);
        for (std::size_t offset = 0;;) {
            // Every record, and the name in it, lies inside the buffer (REV-002 4.2 item 7).
            if (offset > bytes || bytes - offset < header) {
                return malformed_listing();
            }
            const auto *info = reinterpret_cast<const FILE_FULL_DIR_INFO *>(base + offset);
            if (info->FileNameLength > bytes - offset - header ||
                info->FileNameLength % sizeof(wchar_t) != 0) {
                return malformed_listing();
            }
            const std::wstring_view name{info->FileName, info->FileNameLength / sizeof(wchar_t)};
            if (name != L"." && name != L"..") {
                // Exact spelling: a name that differs only in case is still a foreign object.
                const auto at = std::ranges::lower_bound(expected, name);
                if (at == expected.end() || *at != name) {
                    return std::unexpected(
                        staged_changed("unexpected entry " + ascii_for_message(name)));
                }
                auto &mark = seen[static_cast<std::size_t>(at - expected.begin())];
                if (mark != 0) {
                    return std::unexpected(
                        staged_changed("repeated entry " + ascii_for_message(name)));
                }
                mark = 1;
            }
            if (info->NextEntryOffset == 0) {
                break;
            }
            if (info->NextEntryOffset < header || info->NextEntryOffset % alignof(LONGLONG) != 0) {
                return malformed_listing();
            }
            offset += info->NextEntryOffset;
        }
    }
    if (std::ranges::find(seen, 0) != seen.end()) {
        return std::unexpected(staged_changed("entry missing"));
    }
    return {};
#else
    (void)basenames;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error>
SafeOutputDirectory::verify_owned_file(std::string_view basename, const ObjectId &expected,
                                       std::uint64_t size, std::optional<std::uint32_t> crc32c,
                                       std::stop_token stop, const OwnedFileExtras &extras) const {
#ifdef _WIN32
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    // Sharing only reads: an existing writer or deleter makes the open fail, and none can start
    // while the file is being re-read.
    HANDLE raw = INVALID_HANDLE_VALUE;
    const auto status =
        nt_relative(impl_->handle.get(), *name, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                    FILE_SHARE_READ, FILE_OPEN,
                    FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT |
                        FILE_NON_DIRECTORY_FILE | FILE_SEQUENTIAL_ONLY,
                    0, OBJ_CASE_INSENSITIVE | OBJ_DONT_REPARSE, raw);
    if (status < 0) {
        return std::unexpected(nt_error("open staged file for verification", status));
    }
    const Handle file{raw};
    if (auto verified = verify_object(raw, impl_->volume, false); !verified) {
        return verified;
    }
    const auto id = object_id(raw);
    if (!id) {
        return std::unexpected(id.error());
    }
    if (*id != expected) {
        return std::unexpected(staged_changed("file replaced: " + ascii_for_message(*name)));
    }
    FILE_STANDARD_INFO standard{};
    if (!GetFileInformationByHandleEx(raw, FileStandardInfo, &standard, sizeof(standard))) {
        return std::unexpected(win_error("query staged file"));
    }
    if (standard.NumberOfLinks != 1 || standard.DeletePending || standard.EndOfFile.QuadPart < 0 ||
        static_cast<std::uint64_t>(standard.EndOfFile.QuadPart) != size) {
        return std::unexpected(staged_changed("file size or links: " + ascii_for_message(*name)));
    }
    if (auto streams = require_streams(raw, false, extras.zone_identifier); !streams) {
        return streams;
    }
    if (!crc32c) {
        return {}; // contents not re-read (ExtractOptions::recheck_contents)
    }
    Crc32c crc;
    std::vector<std::byte> buffer(static_cast<std::size_t>((std::min)(size, std::uint64_t{65536})));
    for (auto remaining = size; remaining != 0;) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "operation cancelled"});
        }
        DWORD read = 0;
        const auto count = static_cast<DWORD>((std::min)(remaining, std::uint64_t{buffer.size()}));
        if (!ReadFile(raw, buffer.data(), count, &read, nullptr) || read == 0 || read > count) {
            return std::unexpected(win_error("re-read staged file"));
        }
        crc.update(std::span{buffer}.first(read));
        remaining -= read;
    }
    const auto *faults = internal::active_write_faults();
    if (crc.value() != *crc32c || (faults != nullptr && faults->corrupt_verify)) {
        return std::unexpected(staged_changed("file content: " + ascii_for_message(*name)));
    }
    return {};
#else
    (void)basename;
    (void)expected;
    (void)size;
    (void)crc32c;
    (void)stop;
    (void)extras;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error> SafeOutputDirectory::set_modified_time(std::int64_t unix_nanoseconds) {
#ifdef _WIN32
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    // As SafeOutputFile::set_modified_time: 100 ns ticks since 1601, rounded down; 0 and -1 have
    // special meanings to the call, so the time is at least 1.
    constexpr std::int64_t epoch_ticks = 116'444'736'000'000'000;
    auto ticks = unix_nanoseconds / 100;
    if (unix_nanoseconds % 100 < 0) {
        --ticks;
    }
    FILE_BASIC_INFO info{}; // zero: leave the other times and the attributes as they are
    info.LastWriteTime.QuadPart = (std::max)(ticks + epoch_ticks, std::int64_t{1});
    if (!SetFileInformationByHandle(impl_->handle.get(), FileBasicInfo, &info, sizeof(info))) {
        return std::unexpected(win_error("set directory modification time"));
    }
    return {};
#else
    (void)unix_nanoseconds;
    return std::unexpected(unsupported());
#endif
}

std::expected<SafeOutputDirectory, Error>
SafeOutputDirectory::open_owned_child(std::string_view basename, const ObjectId &expected) const {
#ifdef _WIN32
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
    auto child = relative_open(impl_->handle.get(), impl_->volume, *name, true, false, true);
    if (!child) {
        return std::unexpected(child.error());
    }
    const auto id = object_id(child->get());
    if (!id) {
        return std::unexpected(id.error());
    }
    if (*id != expected) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "output directory was replaced by another object"});
    }
    return SafeOutputDirectory{std::make_shared<Impl>(std::move(*child), impl_, impl_->volume,
                                                      impl_->depth + 1,
                                                      impl_->path_units + 1 + name->size(), false)};
#else
    (void)basename;
    (void)expected;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error> SafeOutputDirectory::remove_owned_child(std::string_view basename,
                                                                   const ObjectId &expected,
                                                                   bool directory) const {
#ifdef _WIN32
    if (!impl_ || impl_->discarded) {
        return std::unexpected(closed_directory());
    }
    auto name = leaf(basename);
    if (!name) {
        return std::unexpected(name.error());
    }
    HANDLE raw = INVALID_HANDLE_VALUE;
    const auto status =
        nt_relative(impl_->handle.get(), *name, DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                    FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT |
                        (directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE),
                    0, OBJ_CASE_INSENSITIVE | OBJ_DONT_REPARSE, raw);
    if (status < 0) {
        return std::unexpected(nt_error("open object for removal", status));
    }
    const Handle handle{raw};
    if (auto verified = verify_object(raw, impl_->volume, directory); !verified) {
        return verified;
    }
    const auto id = object_id(raw);
    if (!id) {
        return std::unexpected(id.error());
    }
    if (*id != expected) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "refusing to remove an object this run did not create"});
    }
    return directory ? mark_delete_directory(raw) : mark_delete(raw);
#else
    (void)basename;
    (void)expected;
    (void)directory;
    return std::unexpected(unsupported());
#endif
}

std::expected<void, Error> SafeOutputDirectory::discard_empty() {
#ifdef _WIN32
    if (!impl_ || !impl_->created || impl_->discarded) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "cannot discard an existing or discarded directory"});
    }
    const auto result = mark_delete_directory(impl_->handle.get());
    if (result) {
        impl_->discarded = true;
        // The name goes only when the handle closes; until then the parent is not empty and
        // its own discard_empty would wait and fail (review 2026-12-14 R6). Nothing uses the
        // handle of a discarded directory.
        impl_->handle.close();
    }
    return result;
#else
    return std::unexpected(unsupported());
#endif
}
