// SPDX-License-Identifier: GPL-3.0-or-later
// RAR 5 / RAR 7 through unrarun (ADR-0024). unrarun decodes; everything written goes through the
// same rules as the 7-Zip formats (run.hpp, OutputTree): unrarun's own extract_all and its path
// checks are not used. Entries come in archive order from Archive::extract_stream, which keeps
// the solid decoder state across entries and verifies each file's checksum before on_end.
#include "foreign/rar.hpp"

#include <unrarun/unrarun.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace seedarc::experimental::foreign {
namespace {
constexpr std::array<std::byte, 8> rar5_magic{std::byte{0x52}, std::byte{0x61}, std::byte{0x72},
                                              std::byte{0x21}, std::byte{0x1A}, std::byte{0x07},
                                              std::byte{0x01}, std::byte{0x00}};
constexpr std::array<std::byte, 7> rar4_magic{std::byte{0x52}, std::byte{0x61}, std::byte{0x72},
                                              std::byte{0x21}, std::byte{0x1A}, std::byte{0x07},
                                              std::byte{0x00}};
constexpr std::array<std::byte, 4> rar14_magic{std::byte{0x52}, std::byte{0x45}, std::byte{0x7E},
                                               std::byte{0x5E}};

template <std::size_t N>
bool starts_with(std::span<const std::byte> head, const std::array<std::byte, N> &magic) {
    return head.size() >= N && std::ranges::equal(head.first(N), magic);
}

Error to_error(const unrarun::Error &e) {
    using C = unrarun::ErrorCode;
    switch (e.code) {
    case C::NotRarArchive:
    case C::UnsupportedFormat:
    case C::UnsupportedFeature:
        return {ErrorCode::unsupported_feature, "rar: " + e.message};
    case C::CorruptHeader:
    case C::CorruptData:
    case C::UnexpectedEof:
        return {ErrorCode::malformed_archive, "rar: " + e.message};
    case C::ChecksumMismatch:
        return {ErrorCode::integrity_error,
                "checksum mismatch (damaged archive or wrong password)"};
    case C::PasswordRequired:
        return {ErrorCode::invalid_argument, std::string{foreign_password_needed}};
    case C::WrongPassword:
        return {ErrorCode::invalid_argument, std::string{foreign_wrong_password}};
    case C::LimitExceeded:
        return {ErrorCode::resource_limit, "rar: " + e.message};
    case C::InvalidPath:
        return {ErrorCode::unsafe_path, "rar: " + e.message};
    case C::InvalidArgument:
        return {ErrorCode::invalid_argument, "rar: " + e.message};
    case C::Cancelled:
        return cancelled();
    case C::MissingVolume:
    case C::IoError:
    default:
        return {ErrorCode::io_error, "rar: " + e.message};
    }
}

// What a SeedArc refusal inside a callback tells unrarun; the real error is in Run::error.
unrarun::Error halted() {
    return unrarun::make_error(unrarun::ErrorCode::Cancelled, "stopped by SeedArc");
}

std::optional<std::int64_t> modified_ns(const unrarun::EntryInfo &e) {
    if (!e.mtime_unix_seconds || e.mtime_nanoseconds >= 1'000'000'000U) {
        return std::nullopt;
    }
    constexpr std::int64_t billion = 1'000'000'000;
    const auto s = *e.mtime_unix_seconds;
    if (s > (std::numeric_limits<std::int64_t>::max() - billion) / billion ||
        s < std::numeric_limits<std::int64_t>::min() / billion + 1) {
        return std::nullopt; // outside about 1677..2262: treated as absent
    }
    return s * billion + static_cast<std::int64_t>(e.mtime_nanoseconds);
}

// unrarun reports symbolic links, junctions and hard links alike (is_link), without the type;
// they are listed as symlinks. A file copy (WinRAR -oi) is a regular file whose bytes unrarun
// decodes from its source entry.
ForeignEntry to_entry(const unrarun::EntryInfo &e) {
    ForeignEntry out;
    out.path = e.name;
    if (e.is_directory) {
        while (out.path.size() > 1 && out.path.back() == '/') {
            out.path.pop_back(); // unrarun ends directory names with '/'; the other formats do not
        }
    }
    out.kind = e.is_directory ? ForeignEntryKind::directory
               : e.is_link    ? ForeignEntryKind::symlink
                              : ForeignEntryKind::file;
    if (out.kind == ForeignEntryKind::file && !e.size_unknown) {
        out.size = e.unpacked_size;
    }
    out.modified = modified_ns(e);
    out.encrypted = e.is_encrypted;
    return out;
}

// The file from byte `start` on, as unrarun sees a stream.
class OffsetStream final : public unrarun::SeekableStream {
  public:
    OffsetStream(std::unique_ptr<unrarun::FileStream> file, std::uint64_t start)
        : file_(std::move(file)), start_(start) {}
    unrarun::Result<std::size_t> read(std::span<std::byte> out) override {
        return file_->read(out);
    }
    unrarun::VoidResult seek(std::uint64_t offset) override {
        if (offset > std::numeric_limits<std::uint64_t>::max() - start_) {
            return std::unexpected(
                unrarun::make_error(unrarun::ErrorCode::InvalidArgument, "seek past the end"));
        }
        return file_->seek(start_ + offset);
    }
    unrarun::Result<std::uint64_t> tell() const override {
        auto at = file_->tell();
        if (!at) {
            return at;
        }
        return *at < start_ ? 0 : *at - start_; // seeks never go below start_
    }
    unrarun::Result<std::uint64_t> size() const override {
        auto n = file_->size();
        if (!n) {
            return n;
        }
        return *n - start_; // read_rar checked start <= size
    }

  private:
    std::unique_ptr<unrarun::FileStream> file_;
    std::uint64_t start_;
};

class FileSink final : public unrarun::Sink {
  public:
    FileSink(Run &run, Writing &writing) : run_(run), writing_(writing) {}

    unrarun::VoidResult write(std::span<const std::byte> data) override {
        try {
            if (run_.stopped()) {
                return std::unexpected(halted());
            }
            if (auto r = append(run_, writing_, data); !r) {
                run_.fail(r.error());
                return std::unexpected(halted());
            }
            return {};
        } catch (const std::bad_alloc &) {
            run_.fail(Error{ErrorCode::resource_limit, "out of memory writing a file"});
            return std::unexpected(halted());
        }
    }

  private:
    Run &run_;
    Writing &writing_;
};
} // namespace

RarSignature rar_signature(std::span<const std::byte> head) noexcept {
    if (starts_with(head, rar5_magic)) {
        return RarSignature::rar5;
    }
    if (starts_with(head, rar4_magic) || starts_with(head, rar14_magic)) {
        return RarSignature::old;
    }
    return RarSignature::none;
}

std::expected<void, Error> read_rar(const std::filesystem::path &path, Run &run,
                                    std::uint64_t start) {
    std::atomic<bool> cancel{false};
    const std::stop_callback on_stop(run.stop, [&cancel] { cancel.store(true); });

    unrarun::OpenOptions open;
    if (run.password != nullptr && run.password->has_value()) {
        open.password = **run.password;
    }
    open.limits.max_dictionary_bytes = run.limits.max_dictionary_bytes;
    open.limits.max_entries = run.limits.max_entries;
    // unrarun counts what it decodes (skipped solid members too); Run::count_bytes still checks
    // what is written. 0 means no limit to unrarun: with a selection the skipped members are not
    // output, so only Run::count_bytes applies.
    open.limits.max_total_unpacked_bytes =
        run.selection.everything() ? run.limits.max_output_bytes.value_or(0) : 0;
    open.allow_sfx = false; // only byte 0 of what unrarun is given
    open.open_volumes = true;
    open.cancel_flag = &cancel;

    auto archive = [&]() -> unrarun::Result<unrarun::Archive> {
        if (start == 0) {
            return unrarun::Archive::open(path, open);
        }
        // An archive further in (find_embedded): unrarun reads it from where it starts, through a
        // view of the file, so that no earlier bytes that look like a signature can be taken for
        // it. A view is one file: the other volumes of a set are not opened.
        auto file = unrarun::FileStream::open(path);
        if (!file) {
            return std::unexpected(file.error());
        }
        auto size = (*file)->size();
        if (!size) {
            return std::unexpected(size.error());
        }
        if (start > *size) {
            return std::unexpected(
                unrarun::make_error(unrarun::ErrorCode::NotRarArchive, "start past the end"));
        }
        if (auto at = (*file)->seek(start); !at) { // the view starts positioned at its byte 0
            return std::unexpected(at.error());
        }
        return unrarun::Archive::open(std::make_shared<OffsetStream>(std::move(*file), start),
                                      open);
    }();
    if (!archive) {
        return std::unexpected(to_error(archive.error()));
    }
    if (run.mode == Run::Mode::list) {
        std::uint64_t chain = 0; // the solid chain up to this entry
        for (const auto &e : archive->entries()) {
            if (run.stopped()) {
                return std::unexpected(*run.error);
            }
            if (auto r = run.count_entry(); !r) {
                return r;
            }
            auto entry = to_entry(e);
            chain = add_sizes(e.is_solid ? chain : 0, entry.size.value_or(0));
            entry.decode_bytes = entry.kind == ForeignEntryKind::file ? chain : 0;
            run.listing->push_back(std::move(entry));
        }
        return {};
    }
    const auto &entries = archive->entries();
    std::vector<bool> wanted(entries.size(), false);
    std::size_t end_of_wanted = 0; // one past the last wanted entry
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto e = to_entry(entries[i]);
        if (run.selection.wants(e.path)) {
            wanted[i] = true;
            end_of_wanted = i + 1;
            total = add_sizes(total, e.size.value_or(0));
        }
    }
    if (auto r = run.selection.all_met(); !r) {
        return r;
    }
    if (archive->needs_password()) {
        if (!open.password) {
            return std::unexpected(to_error(
                unrarun::make_error(unrarun::ErrorCode::PasswordRequired, "archive is encrypted")));
        }
        if (auto r = archive->verify_password(); !r) {
            return std::unexpected(to_error(r.error()));
        }
    }

    std::optional<Writing> current;
    std::optional<FileSink> sink;
    bool finished = false;
    const auto begin = [&](std::size_t index,
                           const unrarun::EntryInfo &info) -> unrarun::Result<unrarun::Sink *> {
        auto halt = [&](Error e) {
            run.fail(std::move(e));
            return std::unexpected(halted());
        };
        if (run.stopped()) {
            return std::unexpected(halted());
        }
        if (index >= end_of_wanted) {
            finished = true; // or unrarun would decode the rest of a solid chain
            return std::unexpected(halted());
        }
        if (!wanted[index]) {
            return nullptr;
        }
        if (auto r = run.count_entry(); !r) {
            return halt(r.error());
        }
        auto e = to_entry(info);
        switch (e.kind) {
        case ForeignEntryKind::directory: {
            auto parts = components_for(e.path, run);
            if (!parts) {
                return halt(parts.error());
            }
            if (!parts->empty()) {
                auto made = run.tree->make_directory(*parts, e.modified);
                if (!made) {
                    return halt(made.error());
                }
                run.summary.directories += *made;
            }
            return nullptr;
        }
        case ForeignEntryKind::file: {
            auto parts = components_for(e.path, run);
            if (!parts) {
                return halt(parts.error());
            }
            if (parts->empty()) {
                return halt(malformed("archive has a file without a name"));
            }
            auto file = run.tree->begin_file(*parts);
            if (!file) {
                return halt(file.error());
            }
            run.summary.directories += file->directories_made;
            current.emplace(Writing{std::move(file->session), file->file, e.modified, e.size});
            sink.emplace(run, *current);
            return &*sink;
        }
        default:
            run.summary.skipped.push_back(ForeignSkipped{e.path, e.kind});
            return nullptr;
        }
    };
    const auto end = [&](std::size_t, const unrarun::EntryInfo &) -> unrarun::VoidResult {
        if (!current) {
            return {}; // a directory or a skipped link
        }
        sink.reset();
        auto w = std::move(*current);
        current.reset();
        if (auto r = finish_file(run, w); !r) {
            run.fail(r.error());
            return std::unexpected(halted());
        }
        return {};
    };

    if (run.progress != nullptr) {
        run.progress->begin(ProgressPhase::decoding, total);
    }
    unrarun::ExtractOptions extract;
    extract.verify_checksum = true;
    extract.preserve_mtime = false; // set by finish_file
    extract.cancel_flag = &cancel;
    const auto r = archive->extract_stream(begin, end, extract);
    if (run.error) {
        return std::unexpected(*run.error);
    }
    if (!r && !finished) {
        return std::unexpected(to_error(r.error()));
    }
    if (run.progress != nullptr) {
        run.progress->end();
    }
    return {};
}
} // namespace seedarc::experimental::foreign
