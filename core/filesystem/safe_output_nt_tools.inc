// SPDX-License-Identifier: GPL-3.0-or-later
// Windows NT helpers, included inside safe_output.cpp (moved verbatim, REF-003).
// FileRenameInformation from the WDK FILE_INFORMATION_CLASS enumeration.
#ifdef __MINGW32__
// MinGW-w64 declares NtSetInformationFile with its complete FILE_INFORMATION_CLASS enumeration.
constexpr FILE_INFORMATION_CLASS file_rename_information = FileRenameInformation;
static_assert(FileRenameInformation == 10);
#else
constexpr ULONG file_rename_information = 10;
#endif
// Pinned directories allow concurrent readers and writers (other programs may keep creating or
// moving files into them) but never FILE_SHARE_DELETE, so they cannot be renamed or removed while
// held. Files being written are opened without any sharing.
constexpr DWORD directory_share = FILE_SHARE_READ | FILE_SHARE_WRITE;

std::expected<std::wstring, Error> leaf(std::string_view name) {
    auto components = validate_archive_path(name);
    if (!components) {
        return std::unexpected(components.error());
    }
    if (components->size() != 1) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "output operation requires one basename"});
    }
    return std::move(components->front());
}

// Rejects reparse points, objects of the wrong kind and objects on another volume.
std::expected<void, Error> verify_object(HANDLE handle, std::uint64_t volume, bool directory) {
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info))) {
        return std::unexpected(win_error("read object attributes"));
    }
    if ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        ((info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "reparse or unexpected output object type"});
    }
    const auto id = object_id(handle);
    if (!id) {
        return std::unexpected(id.error());
    }
    if (id->volume != volume) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "output object is not on the pinned root volume"});
    }
    return {};
}

// Directories this library creates or owns are also opened with FILE_LIST_DIRECTORY so that the
// staged tree can be enumerated before it is published, and with FILE_WRITE_ATTRIBUTES for
// SafeOutputDirectory::set_modified_time; pre-existing parents need only traversal.
std::expected<Handle, Error> relative_open(HANDLE parent, std::uint64_t volume,
                                           const std::wstring &name, bool directory, bool create,
                                           bool owned = false,
                                           PSECURITY_DESCRIPTOR security = nullptr) {
    const ACCESS_MASK access =
        directory ? FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE | (create ? DELETE : 0) |
                        (create || owned ? FILE_LIST_DIRECTORY | FILE_WRITE_ATTRIBUTES : 0)
                  : FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | DELETE | SYNCHRONIZE |
                        (create ? FILE_WRITE_ATTRIBUTES : 0); // set_modified_time
    // Creation never opens a pre-existing object. Existing directories are opened as
    // reparse objects first and checked, rather than traversing their targets.
    const ULONG options = FILE_SYNCHRONOUS_IO_NONALERT |
                          (directory && create ? FILE_DIRECTORY_FILE : FILE_OPEN_REPARSE_POINT) |
                          (!directory ? FILE_NON_DIRECTORY_FILE : 0);
    HANDLE raw = INVALID_HANDLE_VALUE;
    const auto status = nt_relative(parent, name, access, directory ? directory_share : 0,
                                    create ? FILE_CREATE : FILE_OPEN, options,
                                    directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL,
                                    OBJ_CASE_INSENSITIVE | OBJ_DONT_REPARSE, raw, security);
    if (status < 0) {
        return std::unexpected(nt_error("relative create/open", status));
    }
    Handle handle{raw, create};
    if (auto verified = verify_object(raw, volume, directory); !verified) {
        return std::unexpected(verified.error());
    }
    return handle;
}

// The final name of a commit must be free. The commit itself never replaces, so this is an early,
// cheap failure rather than the safety mechanism. The object itself is probed, never its target.
std::expected<void, Error> require_absent(HANDLE parent, const std::wstring &name) {
    HANDLE raw = INVALID_HANDLE_VALUE;
    const auto status = nt_relative(
        parent, name, FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT, 0,
        OBJ_CASE_INSENSITIVE | OBJ_DONT_REPARSE, raw); // never traverse, as everywhere else
    if (status >= 0) {
        CloseHandle(raw);
        return std::unexpected(Error{ErrorCode::output_conflict, "output name already exists"});
    }
    // A reparse point at the name (refused by OBJ_DONT_REPARSE) is an existing name too.
    if (status == internal::status_reparse_point_encountered) {
        return std::unexpected(Error{ErrorCode::output_conflict, "output name already exists"});
    }
    if (status == internal::status_object_name_not_found) {
        return {};
    }
    return std::unexpected(nt_error("probe output name", status));
}

std::expected<void, Error> mark_delete(HANDLE handle) {
    FILE_DISPOSITION_INFO disposition{TRUE};
    if (!SetFileInformationByHandle(handle, FileDispositionInfo, &disposition,
                                    sizeof(disposition))) {
        return std::unexpected(win_error("handle cleanup failed"));
    }
    return {};
}

std::expected<void, Error> rename_in_place_no_replace(HANDLE file, const std::wstring &name) {
    // Call the NT API directly. kernel32's SetFileInformationByHandle(FileRenameInfo) rewrites
    // names itself: with RootDirectory == NULL a bare name was observed to resolve against the
    // process current directory (moving the file out of the pinned parent), and with a
    // RootDirectory it failed with ERROR_INVALID_PARAMETER.
    // At the NT layer, RootDirectory == NULL plus a name without separators renames the file
    // within the directory that currently holds it. The file was created relative to the pinned
    // parent and is opened without sharing, and the parent is opened without FILE_SHARE_DELETE,
    // so neither can move. Passing the parent as RootDirectory would make the I/O manager reopen
    // the parent for the rename target, which is unnecessary for an in-place rename.
    if (name.empty() || name.find_first_of(L"\\/") != std::wstring::npos) {
        return std::unexpected(Error{ErrorCode::unsafe_path, "rename requires one basename"});
    }
    // FILE_RENAME_INFO has the same layout as the NT FILE_RENAME_INFORMATION structure.
    const auto bytes = sizeof(FILE_RENAME_INFO) + name.size() * sizeof(wchar_t);
    std::vector<std::max_align_t> storage((bytes + sizeof(std::max_align_t) - 1) /
                                          sizeof(std::max_align_t));
    auto *info = new (storage.data()) FILE_RENAME_INFO{};
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = nullptr;
    info->FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
    std::memcpy(info->FileName, name.data(), info->FileNameLength);
    IO_STATUS_BLOCK io{};
    const auto status =
        NtSetInformationFile(file, &io, info, static_cast<ULONG>(bytes), file_rename_information);
    if (status < 0) {
        auto error = nt_error("commit without replacement", status);
        SetLastError(RtlNtStatusToDosError(status)); // lets the caller classify the failure
        return std::unexpected(std::move(error));
    }
    return {};
}

// The same, going on to the names `next` gives while `name` is taken; `name` is then the one it
// got. `admit`: whether a name of that many units may be used.
template <typename Admit>
std::expected<void, Error> rename_to_free_name(HANDLE file, std::wstring &name,
                                               const NextName &next, const Admit &admit) {
    for (int n = 0;; ++n) {
        auto renamed = rename_in_place_no_replace(file, name);
        if (renamed || renamed.error().code != ErrorCode::output_conflict) {
            return renamed;
        }
        const auto other =
            n < internal::max_next_names ? internal::ask_next_name(next) : std::nullopt;
        if (!other) {
            return std::unexpected(internal::name_taken());
        }
        auto valid = leaf(*other);
        if (!valid) {
            return std::unexpected(valid.error());
        }
        if (auto admitted = admit(valid->size()); !admitted) {
            return admitted;
        }
        name = std::move(*valid);
    }
}

bool transient_sharing_failure(DWORD code) noexcept {
    return code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION;
}

// Removing a directory can fail while a just-deleted child is still held open by a scanner or
// indexer (its name disappears only when that handle closes). Retried for about 2 s.
std::expected<void, Error> mark_delete_directory(HANDLE handle) {
    for (int attempt = 0;; ++attempt) {
        auto result = mark_delete(handle);
        if (result || attempt >= 20 || GetLastError() != ERROR_DIR_NOT_EMPTY) {
            return result;
        }
        Sleep(100);
    }
}

constexpr std::size_t temporary_name_units = 9 + 32 + 4; // ".seedarc-" + 32 hex + ".tmp"

std::expected<std::wstring, Error> temporary_name() {
    std::array<UCHAR, 16> random{};
    const auto status = BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()),
                                        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status < 0) {
        return std::unexpected(
            win_error("temporary name randomness", RtlNtStatusToDosError(status)));
    }
    std::wstring name = L".seedarc-";
    constexpr wchar_t digits[] = L"0123456789abcdef";
    for (auto byte : random) {
        name += digits[byte >> 4];
        name += digits[byte & 15];
    }
    return name + L".tmp";
}

// Security for a staging directory: a protected DACL that grants full access only to the current
// token user, SYSTEM and Administrators, inherited by every object created below it. It is set by
// the creating NtCreateFile call, so other principals that can write into the target's parent can
// never open, add to or change the staged tree, from creation through publication. The DACL stays
// on the published tree (no inheritance from the target parent).
struct StagingSecurity {
    std::vector<std::max_align_t> token_user;
    std::vector<std::max_align_t> acl;
    SECURITY_DESCRIPTOR descriptor{};
};

std::expected<void, Error> init_staging_security(StagingSecurity &out) {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) {
        return std::unexpected(win_error("open process token"));
    }
    const Handle token{raw};
    DWORD needed = 0;
    (void)GetTokenInformation(token.get(), TokenUser, nullptr, 0, &needed);
    if (needed == 0) {
        return std::unexpected(win_error("query token user size"));
    }
    out.token_user.resize((needed + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
    if (!GetTokenInformation(token.get(), TokenUser, out.token_user.data(), needed, &needed)) {
        return std::unexpected(win_error("query token user"));
    }
    constexpr auto sid_slots =
        (SECURITY_MAX_SID_SIZE + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t);
    std::array<std::max_align_t, sid_slots> system_sid{};
    std::array<std::max_align_t, sid_slots> admins_sid{};
    DWORD system_size = SECURITY_MAX_SID_SIZE;
    DWORD admins_size = SECURITY_MAX_SID_SIZE;
    if (!CreateWellKnownSid(WinLocalSystemSid, nullptr, system_sid.data(), &system_size) ||
        !CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admins_sid.data(),
                            &admins_size)) {
        return std::unexpected(win_error("build well-known SID"));
    }
    const std::array<PSID, 3> sids{reinterpret_cast<TOKEN_USER *>(out.token_user.data())->User.Sid,
                                   system_sid.data(), admins_sid.data()};
    DWORD acl_bytes = sizeof(ACL);
    for (auto *sid : sids) {
        acl_bytes += sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(sid);
    }
    out.acl.resize((acl_bytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
    auto *acl = reinterpret_cast<PACL>(out.acl.data());
    if (!InitializeAcl(acl, acl_bytes, ACL_REVISION)) {
        return std::unexpected(win_error("initialize staging ACL"));
    }
    for (auto *sid : sids) {
        if (!AddAccessAllowedAceEx(acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                                   FILE_ALL_ACCESS, sid)) {
            return std::unexpected(win_error("build staging ACL"));
        }
    }
    if (!InitializeSecurityDescriptor(&out.descriptor, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&out.descriptor, TRUE, acl, FALSE) ||
        !SetSecurityDescriptorControl(&out.descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED)) {
        return std::unexpected(win_error("build staging security descriptor"));
    }
    return {};
}

Error staged_changed(std::string what) {
    return {ErrorCode::integrity_error,
            "staged output changed before publication: " + std::move(what)};
}

// The named stream of SafeOutputFile::set_zone_identifier: opened relative to the file's handle.
constexpr std::wstring_view zone_stream = L":Zone.Identifier";

// Writes the Zone.Identifier stream of `file` (which must not have one yet).
std::expected<void, Error> write_zone_stream(HANDLE file, std::span<const std::byte> contents) {
    HANDLE raw = INVALID_HANDLE_VALUE;
    const auto status =
        nt_relative(file, zone_stream, FILE_WRITE_DATA | SYNCHRONIZE, FILE_SHARE_DELETE,
                    FILE_CREATE, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                    FILE_ATTRIBUTE_NORMAL, OBJ_CASE_INSENSITIVE, raw);
    if (status < 0) {
        return std::unexpected(nt_error("create Zone.Identifier stream", status));
    }
    const Handle stream{raw};
    for (std::size_t offset = 0; offset < contents.size();) {
        DWORD done = 0;
        const auto count = static_cast<DWORD>(contents.size() - offset); // at most 64 KiB
        if (!WriteFile(raw, contents.data() + offset, count, &done, nullptr) || done == 0 ||
            done > count) {
            return std::unexpected(win_error("write Zone.Identifier stream"));
        }
        offset += done;
    }
    return {};
}

// A staged file must carry its unnamed data stream and, when `zone` is not empty, a
// Zone.Identifier stream holding exactly `zone`; nothing else. A staged directory carries none.
std::expected<void, Error> require_streams(HANDLE handle, bool directory,
                                           std::span<const std::byte> zone = {}) {
    std::array<std::max_align_t, 1024 / sizeof(std::max_align_t)> buffer{};
    constexpr auto bytes = static_cast<DWORD>(sizeof(buffer));
    if (!GetFileInformationByHandleEx(handle, FileStreamInfo, buffer.data(), bytes)) {
        const auto code = GetLastError();
        if (directory && code == ERROR_HANDLE_EOF) {
            return {};
        }
        if (code == ERROR_MORE_DATA) {
            return std::unexpected(staged_changed("unexpected data streams"));
        }
        return std::unexpected(win_error("query data streams", code));
    }
    if (directory) {
        return std::unexpected(staged_changed("unexpected data streams"));
    }
    bool data = false;
    bool zoned = false;
    const auto *base = reinterpret_cast<const std::byte *>(buffer.data());
    constexpr auto header = offsetof(FILE_STREAM_INFO, StreamName);
    for (std::size_t offset = 0;;) {
        if (offset > bytes || bytes - offset < header) {
            return std::unexpected(Error{ErrorCode::io_error, "stream listing is malformed"});
        }
        const auto *info = reinterpret_cast<const FILE_STREAM_INFO *>(base + offset);
        if (info->StreamNameLength > bytes - offset - header ||
            info->StreamNameLength % sizeof(wchar_t) != 0) {
            return std::unexpected(Error{ErrorCode::io_error, "stream listing is malformed"});
        }
        const std::wstring_view name{info->StreamName, info->StreamNameLength / sizeof(wchar_t)};
        if (name == L"::$DATA" && !data) {
            data = true;
        } else if (!zone.empty() && !zoned && name.size() == zone_stream.size() + 6 &&
                   name.starts_with(zone_stream) && name.ends_with(L":$DATA") &&
                   info->StreamSize.QuadPart == static_cast<LONGLONG>(zone.size())) {
            zoned = true;
        } else {
            return std::unexpected(staged_changed("unexpected data streams"));
        }
        if (info->NextEntryOffset == 0) {
            break;
        }
        if (info->NextEntryOffset < header || info->NextEntryOffset % alignof(LARGE_INTEGER) != 0) {
            return std::unexpected(Error{ErrorCode::io_error, "stream listing is malformed"});
        }
        offset += info->NextEntryOffset;
    }
    if (!data || zoned != !zone.empty()) {
        return std::unexpected(staged_changed("data streams missing"));
    }
    if (!zoned) {
        return {};
    }
    // Writers are excluded while the stream is compared.
    HANDLE raw = INVALID_HANDLE_VALUE;
    const auto status = nt_relative(handle, zone_stream, FILE_READ_DATA | SYNCHRONIZE,
                                    FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_OPEN,
                                    FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, 0,
                                    OBJ_CASE_INSENSITIVE, raw);
    if (status < 0) {
        return std::unexpected(nt_error("open Zone.Identifier stream", status));
    }
    const Handle stream{raw};
    std::vector<std::byte> read(zone.size() + 1);
    std::size_t got = 0;
    for (;;) {
        DWORD done = 0;
        if (!ReadFile(raw, read.data() + got, static_cast<DWORD>(read.size() - got), &done,
                      nullptr)) {
            return std::unexpected(win_error("read Zone.Identifier stream"));
        }
        if (done == 0) {
            break;
        }
        got += done;
        if (got == read.size()) {
            break;
        }
    }
    if (got != zone.size() || !std::ranges::equal(std::span{read}.first(got), zone)) {
        return std::unexpected(staged_changed("Zone.Identifier stream"));
    }
    return {};
}
