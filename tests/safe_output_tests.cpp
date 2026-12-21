// SPDX-License-Identifier: GPL-3.0-or-later
#include "expect_error.hpp"
#include "safe_output_internal.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/safe_output.hpp"
#include "win_test_support.hpp"

#include <aclapi.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace seedarc::experimental;
using seedarc::ErrorCode;
using seedarc_test::set_junction;
using test_error::failed_with;
using test_error::failed_with_any;

namespace {
int failures = 0;
void check(bool condition, const char *description) {
    if (!condition) {
        std::cerr << "FAIL: " << description << "; Windows error=" << GetLastError() << '\n';
        ++failures;
    }
}

std::string read(const fs::path &path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

// Removes an empty directory, waiting up to two seconds for files that another program (an
// on-access scanner) is still removing; reports what stays instead of throwing.
bool remove_empty_directory(const fs::path &directory) {
    std::error_code ec;
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (fs::remove(directory, ec) || (!ec && !fs::exists(directory, ec))) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    std::cerr << "cleanup: " << directory.string() << ": " << ec.message() << '\n';
    for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
        std::cerr << "  left: " << it->path().filename().string() << '\n';
    }
    return false;
}

// Whether `path` is gone, waiting up to two seconds: while a scanner still holds a deleted entry
// open it stays "delete pending" and asking about it is refused (access denied).
bool gone(const fs::path &path) {
    std::error_code ec;
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (!fs::exists(path, ec) && !ec) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    return false;
}

bool no_temporaries(const fs::path &directory) {
    for (const auto &item : fs::directory_iterator(directory)) {
        if (item.path().filename().wstring().starts_with(L".seedarc-")) {
            return false;
        }
    }
    return true;
}

std::size_t components_below_drive(const fs::path &path) {
    const auto relative = path.relative_path();
    return static_cast<std::size_t>(std::distance(relative.begin(), relative.end()));
}

void budget_and_volume_unit_tests() {
    using namespace seedarc::experimental::internal;
    check(is_volume_guid_root(L"\\\\?\\Volume{0a1b2c3d-4e5f-6789-abcd-ef0123456789}\\"),
          "volume GUID root accepted");
    check(is_volume_guid_root(L"\\\\?\\Volume{0A1B2C3D-4E5F-6789-ABCD-EF0123456789}\\"),
          "uppercase volume GUID root accepted");
    for (const auto *path :
         {L"\\\\?\\Volume{0a1b2c3d-4e5f-6789-abcd-ef0123456789}\\Users\\", // SUBST target
          L"\\\\?\\Volume{0a1b2c3d-4e5f-6789-abcd-ef0123456789}",          // no root slash
          L"\\\\?\\Volume{0a1b2c3d-4e5f-6789-abcd-ef012345678}\\",         // short GUID
          L"\\\\?\\Volume{0a1b2c3d_4e5f-6789-abcd-ef0123456789}\\",        // bad dash
          L"\\\\?\\Volume{0a1b2c3d-4e5f-6789-abcd-ef012345678g}\\",        // bad hex
          L"\\\\?\\UNC\\server\\share\\", L"C:\\", L""}) {
        check(!is_volume_guid_root(path), "non-root final path rejected");
    }
    check(admit_output_component(max_output_depth - 1, 2, 1, true).has_value(),
          "last allowed directory depth");
    const auto too_deep = admit_output_component(max_output_depth, 2, 1, true);
    check(!too_deep && too_deep.error().code == seedarc::ErrorCode::resource_limit,
          "directory depth limit");
    check(admit_output_component(max_output_depth, 2, 1, false).has_value(),
          "file allowed in deepest directory");
    check(admit_output_component(0, max_output_path_units - 256, 255, false).has_value(),
          "path units exactly at budget");
    check(failed_with(admit_output_component(0, max_output_path_units - 256, 256, false),
                      ErrorCode::resource_limit),
          "path units one over budget");
    check(failed_with(admit_output_component(0, max_output_path_units, 0, false),
                      ErrorCode::resource_limit),
          "path already at budget");
    check(failed_with(admit_output_component(0, static_cast<std::size_t>(-1), 1, false),
                      ErrorCode::resource_limit),
          "path units overflow guarded");
    check(failed_with(admit_output_component(0, 2, static_cast<std::size_t>(-1), false),
                      ErrorCode::resource_limit),
          "component units overflow guarded");
}

std::vector<std::byte> pattern(std::size_t size) {
    std::vector<std::byte> bytes(size);
    for (std::size_t i = 0; i < size; ++i) {
        bytes[i] = static_cast<std::byte>((i * 131 + 7) & 0xff);
    }
    return bytes;
}

void fault_injection_tests(const SafeOutputDirectory &directory, const fs::path &output) {
    using seedarc::experimental::internal::ScopedWriteFaults;
    using seedarc::experimental::internal::WriteFaults;
    const auto data = pattern(200'000);
    const auto crc = crc32c(data);
    {
        WriteFaults faults;
        faults.max_bytes_per_write = 7;
        const ScopedWriteFaults scope{faults};
        const auto result = directory.write_new_file("short-writes", data, crc);
        check(result.has_value(), "short writes are completed by the write loop");
        const auto stored = read(output / "short-writes");
        check(stored.size() == data.size() &&
                  std::equal(stored.begin(), stored.end(), data.begin(),
                             [](char a, std::byte b) { return static_cast<std::byte>(a) == b; }),
              "short-write result is byte exact");
    }
    const auto expect_clean_failure = [&](const char *name, const WriteFaults &faults,
                                          seedarc::ErrorCode code, std::stop_token stop,
                                          const char *description, std::string *message = nullptr) {
        const ScopedWriteFaults scope{faults};
        const auto result = directory.write_new_file(name, data, crc, stop);
        check(!result && result.error().code == code, description);
        check(!fs::exists(output / name), "failed write leaves no final file");
        check(no_temporaries(output), "failed write leaves no temporary file");
        if (message != nullptr && !result) {
            *message = result.error().message;
        }
    };
    {
        WriteFaults faults;
        faults.fail_write_at = 70'000; // after one full 64 KiB chunk reached the disk
        expect_clean_failure("disk-full", faults, seedarc::ErrorCode::io_error, {},
                             "I/O failure in the middle of a write");
    }
    {
        std::stop_source stop;
        std::uint64_t observed = 0;
        WriteFaults faults;
        faults.after_write = [&](std::uint64_t written) {
            observed = written;
            if (written >= 65'536) {
                stop.request_stop();
            }
        };
        expect_clean_failure("cancel-mid-write", faults, seedarc::ErrorCode::cancelled,
                             stop.get_token(), "cancellation after partial write");
        check(observed >= 65'536 && observed < data.size(), "cancellation happened mid-write");
    }
    {
        // Stop requested after the last byte: write, flush and read-back succeed, commit must not.
        std::stop_source stop;
        WriteFaults faults;
        faults.after_write = [&](std::uint64_t written) {
            if (written == data.size()) {
                stop.request_stop();
            }
        };
        std::string message;
        expect_clean_failure("cancel-before-commit", faults, seedarc::ErrorCode::cancelled,
                             stop.get_token(), "cancellation before commit", &message);
        check(message.find("before commit") != std::string::npos,
              "cancellation reached the pre-commit check");
    }
    {
        WriteFaults faults;
        faults.fail_flush = true;
        expect_clean_failure("flush-fails", faults, seedarc::ErrorCode::io_error, {},
                             "flush failure");
    }
    {
        WriteFaults faults;
        faults.corrupt_read_back = true;
        expect_clean_failure("readback-corrupt", faults, seedarc::ErrorCode::integrity_error, {},
                             "read-back verification failure");
    }
    {
        WriteFaults faults;
        faults.fail_commit = true;
        expect_clean_failure("commit-fails", faults, seedarc::ErrorCode::io_error, {},
                             "commit failure");
    }
    {
        WriteFaults faults;
        faults.fail_write_at = 0;
        faults.fail_explicit_cleanup = true;
        std::string message;
        expect_clean_failure("cleanup-fails", faults, seedarc::ErrorCode::io_error, {},
                             "write failure with failed explicit cleanup", &message);
        check(message.find("retried at handle close") != std::string::npos &&
                  message.find(".seedarc-") != std::string::npos,
              "failed cleanup is reported with the temporary name");
    }
    {
        // Faults are thread-local: another thread's write is unaffected.
        WriteFaults faults;
        faults.fail_write_at = 0;
        const ScopedWriteFaults scope{faults};
        bool other_thread_ok = false;
        std::thread{[&] {
            other_thread_ok = directory.write_new_file("other-thread", data, crc).has_value();
        }}.join();
        check(other_thread_ok, "fault injection does not leak across threads");
    }
}

// Review 2026-12-14 R6: a discarded child that is still held does not keep its name, so the
// parent can be discarded at once (it used to wait 2 s and fail with "not empty"); a committed
// file still held can be verified.
void held_handles_test(const SafeOutputDirectory &directory, const fs::path &output) {
    auto outer = directory.create_child("held-outer");
    auto inner = outer ? outer->create_child("held-inner") : std::move(outer);
    check(outer && inner, "create two nested directories");
    if (outer && inner) {
        check(inner->discard_empty().has_value(), "discard the inner directory");
        const auto started = std::chrono::steady_clock::now();
        check(outer->discard_empty().has_value(), "discard the outer one while the inner is held");
        check(std::chrono::steady_clock::now() - started < std::chrono::milliseconds(500),
              "without waiting for the inner handle");
        check(!fs::exists(output / "held-outer"), "both are gone");
    }
    const std::array<std::byte, 3> bytes{std::byte{'a'}, std::byte{'b'}, std::byte{'c'}};
    auto file = directory.begin_file("held-file");
    if (!file || !file->append(bytes) || !file->commit(bytes.size())) {
        check(false, "write a file and commit it");
        return;
    }
    const auto id = file->identity();
    check(directory.verify_owned_file("held-file", id, bytes.size(), crc32c(bytes)).has_value(),
          "a committed file can be verified while its object lives");
    check(directory.remove_owned_child("held-file", id, false).has_value(), "and removed");
}

void depth_limit_test(const SafeOutputDirectory &directory, const fs::path &output) {
    const auto start = components_below_drive(output);
    std::vector<SafeOutputDirectory> chain;
    chain.push_back(directory);
    std::expected<SafeOutputDirectory, seedarc::Error> next = chain.back().create_child("d");
    while (next && chain.size() <= max_output_depth) {
        chain.push_back(std::move(*next));
        next = chain.back().create_child("d");
    }
    check(!next && next.error().code == seedarc::ErrorCode::resource_limit &&
              next.error().message.find("depth") != std::string::npos,
          "real directory chain stops at the depth limit");
    check(chain.size() - 1 == max_output_depth - start, "depth limit counts from the drive root");
    const std::array<std::byte, 1> one{std::byte{'x'}};
    check(chain.back().write_new_file("leaf", one, crc32c(one)).has_value(),
          "file can still be written at maximum depth");
    // Unwind: remove the leaf file, then discard and close each directory deepest first.
    {
        auto leaf_path = output;
        for (std::size_t i = 1; i < chain.size(); ++i) {
            leaf_path /= "d";
        }
        std::error_code ignored;
        fs::remove(fs::path{L"\\\\?\\" + (leaf_path / "leaf").wstring()}, ignored);
        check(!ignored, "remove leaf file at maximum depth");
    }
    while (chain.size() > 1) {
        check(chain.back().discard_empty().has_value(), "discard chain directory");
        chain.pop_back();
    }
    check(!fs::exists(output / "d"), "depth chain fully removed");
}

template <class T>
void check_code(const std::expected<T, seedarc::Error> &result, seedarc::ErrorCode code,
                const char *description) {
    if (result || result.error().code != code) {
        std::cerr << "FAIL: " << description << " (got "
                  << (result ? std::string{"success"} : result.error().message) << ")\n";
        ++failures;
    }
}

const std::array<std::byte, 3> abc{std::byte{'a'}, std::byte{'b'}, std::byte{'c'}};

// The DACL of `path`: protected from inheritance, how many ACEs, and whether the first grants
// the current token user (the staging directory's own ACL lists the user, SYSTEM, Administrators).
struct DaclSummary {
    bool read = false;
    bool is_protected = false;
    DWORD aces = 0;
    bool first_is_user = false;
};

DaclSummary dacl_of(const fs::path &path) {
    DaclSummary out;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                              nullptr, &dacl, nullptr, &descriptor) != ERROR_SUCCESS) {
        return out;
    }
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    out.read = dacl != nullptr && GetSecurityDescriptorControl(descriptor, &control, &revision);
    out.is_protected = (control & SE_DACL_PROTECTED) != 0;
    out.aces = dacl != nullptr ? dacl->AceCount : 0;
    void *ace = nullptr;
    HANDLE token = nullptr;
    if (out.aces != 0 && GetAce(dacl, 0, &ace) &&
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        std::vector<std::max_align_t> user(256);
        DWORD needed = 0;
        if (GetTokenInformation(token, TokenUser, user.data(),
                                static_cast<DWORD>(user.size() * sizeof(std::max_align_t)),
                                &needed)) {
            auto *allowed = static_cast<ACCESS_ALLOWED_ACE *>(ace);
            out.first_is_user =
                allowed->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
                EqualSid(&allowed->SidStart, reinterpret_cast<TOKEN_USER *>(user.data())->User.Sid);
        }
        CloseHandle(token);
    }
    LocalFree(descriptor);
    return out;
}

// REV-002 2.5: the staged-tree primitives on Windows, as safe_output_posix_tests covers them on
// Linux: private DACL from creation, exact children, owned-file checks (identity, size, CRC,
// links, named data streams), identity-checked opening and removal, and the guarded rename.
// Leaves nothing in `output`.
void staging_tests(const SafeOutputDirectory &directory, const fs::path &output) {
    using seedarc::ErrorCode;
    const auto crc = crc32c(abc);
    auto staged = directory.create_staging_child("final");
    if (!staged) {
        check(false, "create staging directory");
        return;
    }
    const auto name = staged->staging_name();
    check(name && name->starts_with(".seedarc-") && name->ends_with(".tmp"),
          "staging name is the temporary basename");
    if (!name) {
        return;
    }
    const auto staging_path = output / *name;
    check(fs::is_directory(staging_path), "staging directory exists under its temporary name");
    const auto staging_dacl = dacl_of(staging_path);
    check(staging_dacl.read && staging_dacl.is_protected && staging_dacl.aces == 3 &&
              staging_dacl.first_is_user,
          "staging directory has the private protected DACL from creation");
    ObjectId file_id;
    {
        auto file = staged->begin_file("f");
        check(file.has_value(), "begin file in staging");
        if (file) {
            file_id = file->identity();
            check(file->append(abc).has_value() && file->commit(abc.size()).has_value(),
                  "commit staged file");
        }
    }
    const auto file_dacl = dacl_of(staging_path / "f");
    check(file_dacl.read && file_dacl.aces == 3 && file_dacl.first_is_user,
          "staged file inherits the private DACL");
    ObjectId sub_id;
    {
        auto child = staged->create_child("sub");
        check(child.has_value(), "create staged directory");
        if (child) {
            sub_id = *child->identity();
        }
    }
    const std::vector<std::string> expected{"f", "sub"};
    check(staged->require_exact_children(expected).has_value(), "exact children accepted");
    check(staged->verify_owned_file("f", file_id, abc.size(), crc).has_value(),
          "staged file verifies");
    check_code(staged->verify_owned_file("f", file_id, abc.size(), crc ^ 1),
               ErrorCode::integrity_error, "wrong CRC detected");
    check_code(staged->verify_owned_file("f", file_id, abc.size() + 1, crc),
               ErrorCode::integrity_error, "wrong size detected");
    {
        std::ofstream{staging_path / "g", std::ios::binary} << "foreign";
        check_code(staged->require_exact_children(expected), ErrorCode::integrity_error,
                   "foreign entry detected");
        fs::remove(staging_path / "g");
        check_code(staged->require_exact_children(std::vector<std::string>{"f"}),
                   ErrorCode::integrity_error, "unexpected entry detected");
        check_code(staged->require_exact_children(std::vector<std::string>{"f", "sub", "x"}),
                   ErrorCode::integrity_error, "missing entry detected");
        check_code(staged->require_exact_children(std::vector<std::string>{"f", "f"}),
                   ErrorCode::invalid_argument, "duplicate expected name refused");
    }
    {
        // A second link would let the content change after verification.
        const bool linked = CreateHardLinkW((output / "outside-link").c_str(),
                                            (staging_path / "f").c_str(), nullptr) != 0;
        check(linked, "create hard link to a staged file");
        check_code(staged->verify_owned_file("f", file_id, abc.size(), crc),
                   ErrorCode::integrity_error, "extra hard link detected");
        fs::remove(output / "outside-link");
    }
    {
        // Named data streams can hide data next to a verified file or directory.
        const auto stream = staging_path.wstring() + L"\\f:extra";
        std::ofstream{fs::path{stream}, std::ios::binary} << "hidden";
        check_code(staged->verify_owned_file("f", file_id, abc.size(), crc),
                   ErrorCode::integrity_error, "named stream on a staged file detected");
        check(DeleteFileW(stream.c_str()) != 0, "remove the file's named stream");
        const auto dir_stream = staging_path.wstring() + L"\\sub:extra";
        std::ofstream{fs::path{dir_stream}, std::ios::binary} << "hidden";
        {
            auto sub = staged->open_owned_child("sub", sub_id);
            check(sub.has_value(), "open owned staged directory");
            if (sub) {
                check_code(sub->require_exact_children({}), ErrorCode::integrity_error,
                           "named stream on a staged directory detected");
            }
        }
        check(DeleteFileW(dir_stream.c_str()) != 0, "remove the directory's named stream");
    }
    // While the staging directory is held (with DELETE access, without delete sharing), nobody
    // can rename an entry inside it by path: the rename has to reopen the directory for writing.
    check(!MoveFileExW((staging_path / "f").c_str(), (staging_path / "f.moved").c_str(), 0) &&
              GetLastError() == ERROR_SHARING_VIOLATION,
          "entries of a held staging directory cannot be renamed by path");
    {
        // Same name, different object: identity decides, for verification and for rollback.
        // Deleting and creating need no reopened parent, so a substitute can still appear.
        check(DeleteFileW((staging_path / "f").c_str()) != 0, "delete the staged file");
        std::ofstream{staging_path / "f", std::ios::binary} << "abc";
        check_code(staged->verify_owned_file("f", file_id, abc.size(), crc),
                   ErrorCode::integrity_error, "replaced file detected by identity");
        check_code(staged->remove_owned_child("f", file_id, false), ErrorCode::unsafe_path,
                   "rollback refuses to remove the substitute");
        check(fs::exists(staging_path / "f"), "substitute left in place");
        check(DeleteFileW((staging_path / "f").c_str()) != 0, "delete the substitute");
        auto again = staged->begin_file("f");
        check(again && again->append(abc).has_value() && again->commit(abc.size()).has_value(),
              "write the staged file again");
        if (again) {
            file_id = again->identity();
        }
    }
    {
        check(RemoveDirectoryW((staging_path / "sub").c_str()) != 0, "remove the staged directory");
        fs::create_directory(staging_path / "sub");
        fs::create_directory(staging_path / "sub-target");
        check(set_junction(staging_path / "sub", staging_path / "sub-target"),
              "junction substitute for a staged directory");
        // Opened without traversal and refused as a reparse object (unsafe_path), or refused by
        // the NT open itself under OBJ_DONT_REPARSE (STATUS_REPARSE_POINT_ENCOUNTERED, io_error):
        // which of the two depends on the Windows build.
        check(failed_with_any(staged->open_owned_child("sub", sub_id),
                              {ErrorCode::unsafe_path, ErrorCode::io_error}),
              "junction substitute rejected");
        check_code(staged->remove_owned_child("sub", sub_id, true), ErrorCode::unsafe_path,
                   "rollback refuses to remove the junction");
        check(RemoveDirectoryW((staging_path / "sub").c_str()) != 0 &&
                  RemoveDirectoryW((staging_path / "sub-target").c_str()) != 0,
              "remove the junction fixture");
        auto child = staged->create_child("sub");
        check(child.has_value(), "create the staged directory again");
        if (child) {
            sub_id = *child->identity();
        }
    }
    {
        fs::create_directory(output / "final");
        check_code(staged->commit_staged(), ErrorCode::output_conflict,
                   "commit does not replace an existing target");
        check(fs::is_empty(output / "final"), "existing target untouched");
        fs::remove(output / "final");
    }
    check(staged->commit_staged().has_value(), "commit staged directory");
    check(read(output / "final" / "f") == "abc" && fs::is_directory(output / "final" / "sub"),
          "published tree content");
    check(!fs::exists(staging_path) && !staged->staging_name(), "staging name gone after commit");
    const auto published = dacl_of(output / "final");
    check(published.read && published.is_protected && published.aces == 3,
          "published tree keeps the private DACL");
    check_code(staged->commit_staged(), ErrorCode::invalid_argument, "commit only once");
    check(staged->remove_owned_child("f", file_id, false).has_value(), "remove owned file");
    check_code(staged->remove_owned_child("sub", file_id, true), ErrorCode::unsafe_path,
               "wrong identity refused");
    check(staged->remove_owned_child("sub", sub_id, true).has_value(), "remove owned directory");
    check(staged->discard_empty().has_value(), "discard emptied published directory");
    // The directory goes when the handle closes, at the end of this function (checked in main).
}

// FMT-002: a Zone.Identifier stream written with a file and verified as exactly that; a
// directory's modification time set through its handle.
void extras_tests(const SafeOutputDirectory &directory, const fs::path &output) {
    using seedarc::ErrorCode;
    using seedarc::experimental::OwnedFileExtras;
    const auto crc = crc32c(abc);
    auto staged = directory.create_staging_child("extras");
    const auto name = staged ? staged->staging_name() : std::nullopt;
    check(name.has_value(), "create the extras staging directory");
    if (!name) {
        return;
    }
    const auto staging_path = output / *name;
    const std::string mark = "[ZoneTransfer]\r\nZoneId=3\r\n";
    const auto mark_bytes = std::as_bytes(std::span{mark});
    std::string other = mark;
    other.back() = '\t';
    ObjectId zoned_id;
    ObjectId plain_id;
    {
        auto file = staged->begin_file("z");
        check(file.has_value(), "begin the zoned file");
        if (file) {
            zoned_id = file->identity();
            check_code(file->set_zone_identifier({}), ErrorCode::invalid_argument,
                       "an empty zone identifier is refused");
            const std::vector<std::byte> huge(seedarc::experimental::max_zone_identifier_bytes + 1);
            check_code(file->set_zone_identifier(huge), ErrorCode::invalid_argument,
                       "a zone identifier over 64 KiB is refused");
            check(file->set_zone_identifier(mark_bytes).has_value() &&
                      file->set_executable(true).has_value() && file->append(abc).has_value() &&
                      file->commit(abc.size()).has_value(),
                  "commit a file with a zone identifier");
        }
        auto plain = staged->begin_file("p");
        check(plain && plain->append(abc).has_value() && plain->commit(abc.size()).has_value(),
              "commit a plain file");
        if (plain) {
            plain_id = plain->identity();
        }
    }
    check(read(fs::path{(staging_path / "z").wstring() + L":Zone.Identifier"}) == mark,
          "the stream holds the zone identifier");
    check(staged
              ->verify_owned_file("z", zoned_id, abc.size(), crc, {},
                                  OwnedFileExtras{true, mark_bytes})
              .has_value(),
          "a file with its zone identifier verifies");
    check_code(staged->verify_owned_file("z", zoned_id, abc.size(), crc),
               ErrorCode::integrity_error, "a zone identifier not expected is a stray stream");
    check_code(staged->verify_owned_file("z", zoned_id, abc.size(), crc, {},
                                         OwnedFileExtras{false, std::as_bytes(std::span{other})}),
               ErrorCode::integrity_error, "a changed zone identifier is detected");
    check_code(staged->verify_owned_file("p", plain_id, abc.size(), crc, {},
                                         OwnedFileExtras{false, mark_bytes}),
               ErrorCode::integrity_error, "a missing zone identifier is detected");
    ObjectId dir_id;
    {
        auto child = staged->create_child("d");
        check(child.has_value(), "create a staged directory");
        if (child) {
            dir_id = *child->identity();
            // 2020-01-02 03:04:05 UTC, the foreign fixtures' time.
            check(child->set_modified_time(std::int64_t{1577934245} * 1'000'000'000).has_value(),
                  "set the directory's modification time");
        }
    }
    {
        using namespace std::chrono;
        const auto t = clock_cast<system_clock>(fs::last_write_time(staging_path / "d"));
        check(duration_cast<seconds>(t.time_since_epoch()).count() == 1577934245,
              "the directory has the time set");
    }
    check(staged->remove_owned_child("z", zoned_id, false).has_value() &&
              staged->remove_owned_child("p", plain_id, false).has_value() &&
              staged->remove_owned_child("d", dir_id, true).has_value() &&
              staged->discard_empty().has_value(),
          "remove the extras staging directory");
}

// REV-002 2.5: reserve_prefix / write_prefix. The prefix is written later, left out of
// checksum() and compared byte for byte at commit.
void prefix_tests(const SafeOutputDirectory &directory, const fs::path &output) {
    using seedarc::ErrorCode;
    using seedarc::experimental::internal::ScopedWriteFaults;
    using seedarc::experimental::internal::WriteFaults;
    const std::array<std::byte, 8> header{std::byte{'H'}, std::byte{'E'}, std::byte{'A'},
                                          std::byte{'D'}, std::byte{'E'}, std::byte{'R'},
                                          std::byte{'0'}, std::byte{'1'}};
    {
        auto file = directory.begin_file("prefixed");
        check(file.has_value(), "begin prefixed file");
        if (file) {
            check_code(file->write_prefix(header), ErrorCode::invalid_argument,
                       "prefix written without a reservation refused");
            check_code(file->reserve_prefix(0), ErrorCode::invalid_argument,
                       "empty prefix refused");
            check_code(file->reserve_prefix(4097), ErrorCode::invalid_argument,
                       "prefix above 4096 bytes refused");
            check(file->reserve_prefix(header.size()).has_value(), "reserve prefix");
            check_code(file->reserve_prefix(header.size()), ErrorCode::invalid_argument,
                       "second reservation refused");
            check(file->append(abc).has_value(), "append after the prefix");
            check(file->checksum() == crc32c(abc) &&
                      file->bytes_written() == header.size() + abc.size(),
                  "prefix counted in bytes, not in the checksum");
            check_code(file->write_prefix(std::span{header}.first(7)), ErrorCode::invalid_argument,
                       "prefix of the wrong size refused");
            check(file->write_prefix(header).has_value(), "write prefix");
            check(file->commit(header.size() + abc.size()).has_value(), "commit prefixed file");
        }
    }
    check(read(output / "prefixed") == "HEADER01abc", "prefix and body in place");
    {
        // A moved-from session answers "nothing" instead of dereferencing (REV-002 4.2 item 9).
        auto file = directory.begin_file("moved-from");
        check(file && file->append(abc).has_value(), "begin a file to move");
        if (file) {
            auto moved = std::move(*file);
            check(file->bytes_written() == 0 && file->checksum() == 0 &&
                      file->identity() == ObjectId{} &&
                      failed_with(file->append(abc), ErrorCode::io_error),
                  "a moved-from session is empty and refuses writes");
            check(moved.bytes_written() == abc.size(), "the moved-to session keeps the state");
        }
    }
    check(!fs::exists(output / "moved-from"), "an uncommitted moved session leaves nothing");
    {
        auto file = directory.begin_file("late-prefix");
        check(file && file->append(abc).has_value(), "begin file for a late reservation");
        if (file) {
            check_code(file->reserve_prefix(4), ErrorCode::invalid_argument,
                       "reservation after data refused");
        }
    }
    {
        auto file = directory.begin_file("unwritten-prefix");
        check(file && file->reserve_prefix(4).has_value() && file->append(abc).has_value(),
              "reserve a prefix and append");
        if (file) {
            check_code(file->commit(4 + abc.size()), ErrorCode::invalid_argument,
                       "commit refuses a prefix never written");
        }
    }
    {
        WriteFaults faults;
        faults.corrupt_read_back = true;
        const ScopedWriteFaults scope{faults};
        auto file = directory.begin_file("corrupt-prefix");
        check(file && file->reserve_prefix(header.size()).has_value() &&
                  file->append(abc).has_value() && file->write_prefix(header).has_value(),
              "prepare prefixed file for a corrupted read-back");
        if (file) {
            check_code(file->commit(header.size() + abc.size()), ErrorCode::integrity_error,
                       "corrupted read-back of a prefixed file detected");
        }
    }
    check(!fs::exists(output / "late-prefix") && !fs::exists(output / "unwritten-prefix") &&
              !fs::exists(output / "corrupt-prefix") && no_temporaries(output),
          "refused prefixed files leave nothing behind");
    fs::remove(output / "prefixed");
}
} // namespace

int main(int argc, char *argv[]) {
    if (argc != 2) {
        return 1;
    }
    const auto base = fs::absolute(argv[1]).lexically_normal();
    fs::create_directories(base);
    const auto root = base / ("m1-io-" + std::to_string(GetCurrentProcessId()) + "-" +
                              std::to_string(GetTickCount64()));
    if (!fs::create_directory(root)) {
        return 1;
    }
    // Every cleanup below names a known file or empty directory; never recursively delete.
    const auto outside = root / "outside";
    const auto output = root / "output";
    fs::create_directory(outside);
    fs::create_directory(output);
    {
        std::ofstream{outside / "sentinel", std::ios::binary} << "unchanged";
    }
    {
        std::ofstream{output / "existing", std::ios::binary} << "original";
    }
    const bool hardlink_created = CreateHardLinkW((output / "hardlink").c_str(),
                                                  (outside / "sentinel").c_str(), nullptr) != 0;
    check(hardlink_created, "create real hardlink fixture");
    fs::create_directory(output / "junction");
    const bool junction_created = set_junction(output / "junction", outside);
    check(junction_created, "create real junction fixture");

    const std::array<std::byte, 3> bytes{std::byte{'a'}, std::byte{'b'}, std::byte{'c'}};
    const auto crc = crc32c(bytes);
    // Regression guard: kernel32 rename resolves bare names against the current directory.
    // Point it at `outside` so any such resolution is detected instead of polluting the build tree.
    const auto previous_cwd = fs::current_path();
    fs::current_path(outside);
    budget_and_volume_unit_tests();
    {
        std::ofstream{outside / "movable", std::ios::binary} << "moved";
    }
    // Another program already holding the output directory with write access must not block
    // pinning it (directories are pinned with read/write sharing, never delete sharing).
    const auto writer = CreateFileW(output.c_str(), FILE_ADD_FILE | SYNCHRONIZE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    check(writer != INVALID_HANDLE_VALUE, "open concurrent directory writer handle");
    // A lambda so that a failure to pin the root still reaches the cleanup below (REV-002 3.3).
    [&] {
        auto directory = SafeOutputDirectory::open_existing(output);
        if (!directory) {
            std::cerr << "FAIL: open root: " << directory.error().message << '\n';
            ++failures;
            return;
        }
        const auto written = directory->write_new_file("new", bytes, crc);
        if (!written) {
            std::cerr << "write new: " << written.error().message << '\n';
        }
        check(written.has_value(), "validated atomic no-replace commit");
        check(read(output / "new") == "abc", "persist exact bytes");
        check(directory->write_new_file("empty", {}, 0).has_value(), "empty file commit");
        check(failed_with(directory->write_new_file("existing", bytes, crc),
                          ErrorCode::output_conflict),
              "existing target rejected");
        check(failed_with(directory->write_new_file("hardlink", bytes, crc),
                          ErrorCode::output_conflict),
              "existing hardlink target rejected");
        check(failed_with(directory->write_new_file("junction", bytes, crc),
                          ErrorCode::output_conflict),
              "existing junction target rejected");
        // The existence probe does not traverse the junction (OBJ_DONT_REPARSE): still a name
        // that exists, reported as a conflict (REV-002 4.2 item 9).
        check_code(directory->create_staging_child("junction"), seedarc::ErrorCode::output_conflict,
                   "a junction at the staging target name is an existing name");
        check(failed_with(directory->write_new_file("../escaped", bytes, crc),
                          ErrorCode::unsafe_path),
              "traversal rejected");
        check(failed_with(directory->write_new_file("nested/file", bytes, crc),
                          ErrorCode::unsafe_path),
              "multiple components rejected");
        check(failed_with(directory->write_new_file("bad-crc", bytes, crc ^ 1),
                          ErrorCode::integrity_error),
              "checksum failure cleans temporary");
        std::stop_source stop;
        stop.request_stop();
        {
            const auto cancelled =
                directory->write_new_file("cancelled", bytes, crc, stop.get_token());
            check(!cancelled && cancelled.error().code == seedarc::ErrorCode::cancelled,
                  "cancel before write reports cancelled");
        }
        check(failed_with(directory->discard_empty(), ErrorCode::unsafe_path),
              "existing directory cannot be deleted by primitive");
        // FILE_CREATE on an existing name: STATUS_OBJECT_NAME_COLLISION, ERROR_ALREADY_EXISTS.
        check(failed_with(directory->create_child("existing"), ErrorCode::output_conflict),
              "directory create cannot replace file");
        // On a junction the name collision may be reported, or the reparse point met under
        // OBJ_DONT_REPARSE first (io_error), depending on the Windows build.
        check(failed_with_any(directory->create_child("junction"),
                              {ErrorCode::output_conflict, ErrorCode::io_error}),
              "directory create cannot follow junction");
        {
            auto child = directory->create_child("child");
            check(child.has_value(), "atomic new directory creation");
            if (child) {
                check(failed_with(child->write_new_file("bad", bytes, crc ^ 1),
                                  ErrorCode::integrity_error),
                      "child checksum cleanup");
                check(child->discard_empty().has_value(), "owned empty directory handle cleanup");
                check(failed_with(child->write_new_file("after-discard", bytes, crc),
                                  ErrorCode::io_error),
                      "reject discarded handle");
            }
        }
        check(!MoveFileExW(output.c_str(), (root / "renamed").c_str(), 0),
              "pinned parent cannot be renamed");
        check(MoveFileExW((outside / "movable").c_str(), (output / "moved-in").c_str(), 0) != 0,
              "other programs can still move files into a pinned directory");
        fault_injection_tests(*directory, output);
        held_handles_test(*directory, output);
        depth_limit_test(*directory, output);
        try { // the fixtures use std::filesystem, which throws; report it as a failure
            staging_tests(*directory, output);
            check(gone(output / "final"), "published directory removed by identity");
            prefix_tests(*directory, output);
            extras_tests(*directory, output);
        } catch (const std::exception &e) {
            std::cerr << "FAIL: exception in staging / prefix tests: " << e.what() << '\n';
            ++failures;
        }
        // As for the junction substitute in staging_tests: unsafe_path or, when the NT open
        // meets the reparse point first, io_error.
        check(failed_with_any(SafeOutputDirectory::open_existing(output / "junction"),
                              {ErrorCode::unsafe_path, ErrorCode::io_error}),
              "reject junction in output root");
        check(failed_with(SafeOutputDirectory::open_existing(output / ".." / "outside"),
                          ErrorCode::unsafe_path),
              "reject dot components in root");
        for (const auto name : {"C:relative", "\\\\server\\share", "\\\\?\\C:\\x"}) {
            check(failed_with(SafeOutputDirectory::open_existing(name), ErrorCode::unsafe_path),
                  "reject unsupported root namespace");
        }
        {
            auto mutation = directory->create_child("mutation");
            check(mutation.has_value(), "create reparse mutation target");
            if (mutation) {
                const bool changed =
                    set_junction(output / "mutation", outside, FILE_WRITE_ATTRIBUTES);
                const auto result = mutation->write_new_file("escape", bytes, crc);
                check(!fs::exists(outside / "escape"),
                      "attributes-only reparse change cannot redirect relative write");
                if (changed) {
                    std::cout << "attributes-only reparse mutation succeeded; relative operation "
                              << (result ? "remained on pinned object" : "failed closed") << '\n';
                } else {
                    std::cout << "attributes-only reparse mutation rejected, error="
                              << GetLastError() << '\n';
                }
            }
        }
        for (const auto &item : fs::directory_iterator(output)) {
            check(!item.path().filename().wstring().starts_with(L".seedarc-"),
                  "no temporary leftovers");
        }
        check(!fs::exists(output / "bad-crc") && !fs::exists(output / "cancelled"),
              "no failed final files");
        check(read(output / "existing") == "original", "existing target unchanged");
        check(read(outside / "sentinel") == "unchanged", "outside hardlink sentinel unchanged");
        for (const auto &item : fs::directory_iterator(outside)) {
            check(item.path().filename() == "sentinel",
                  "no output resolved against the process current directory");
        }
    }();
    fs::current_path(previous_cwd);
    if (writer != INVALID_HANDLE_VALUE) {
        CloseHandle(writer);
    }
    // Non-recursive cleanup after all pinned handles have closed; reparse links removed as links.
    std::error_code ignored; // a file still held by a scanner is left for the checks below
    const auto mutation_attrs = GetFileAttributesW((output / "mutation").c_str());
    if (mutation_attrs != INVALID_FILE_ATTRIBUTES &&
        (mutation_attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        fs::remove(output / "mutation" / "escape", ignored);
    }
    RemoveDirectoryW((output / "mutation").c_str());
    RemoveDirectoryW((output / "junction").c_str());
    for (const auto name :
         {"new", "empty", "existing", "hardlink", "moved-in", "short-writes", "other-thread"}) {
        fs::remove(output / name, ignored);
    }
    fs::remove(outside / "sentinel", ignored);
    fs::remove(outside / "movable", ignored); // only present if the move-in check failed
    // Another program (most likely an on-access scanner) may briefly add a copy such as
    // "PREFIXED.tmp" next to a file just written, so a directory can still be non-empty for a
    // moment: retry, bounded, and never let the cleanup throw (it once ended the test with
    // 0xC0000409 through terminate).
    check(remove_empty_directory(output), "remove the emptied output directory");
    check(remove_empty_directory(outside), "remove the emptied outside directory");
    check(remove_empty_directory(root), "remove only owned empty test root");
    return failures == 0 ? 0 : 1;
}
