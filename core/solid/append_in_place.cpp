// SPDX-License-Identifier: GPL-3.0-or-later
// append_in_place, recover_append and undo_append (ADR-0030 section 6): the only code that changes
// an existing archive.
//
// The order is what makes an interruption harmless: the marker is on the disk before the first
// byte is appended, the frames before the index that names them, the index before the marker goes.
// An encrypted archive (ADR-0034): everything sealed before the end mark. Its ends are known from
// the outside, so recovering and undoing need no password.
#include "filesystem/append_file.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/append_marker.hpp"
#include "solid/append_volumes.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/encryption.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/recovery.hpp"

#include <new>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace seedarc::experimental {
namespace {
using internal::AppendFile;
using solid::AppendMarker;
using solid::Index;

std::expected<std::filesystem::path, Error> absolute_path(const std::filesystem::path &archive) {
    std::error_code ec;
    auto path = std::filesystem::absolute(archive, ec);
    if (ec || !path.has_filename() || !path.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid archive path"});
    }
    return path;
}

// Whether the archive is encrypted; an error when its version is not 2.
std::expected<bool, Error> require_version_2(const AppendFile &file) {
    if (file.size() >= solid::header_bytes) {
        const auto head = file.read(0, solid::header_bytes);
        if (!head) {
            return std::unexpected(head.error());
        }
        if (solid::is_encrypted(*head)) {
            return true;
        }
        if (solid::is_version_2(*head)) {
            return false;
        }
    }
    return std::unexpected(Error{ErrorCode::unsupported_feature,
                                 "only archives of format version 2 can be appended to in place"});
}

solid::ReadAt reader_of(const AppendFile &file) {
    return [&file](std::uint64_t offset, std::uint64_t bytes) { return file.read(offset, bytes); };
}

// The archive as if it ended at `size`: where its additions end, as far as can be said without a
// password.
struct Contents {
    std::vector<solid::AdditionEnd> ends;
    std::optional<Index> index;                       // not encrypted
    std::optional<solid::EncryptedArchive> encrypted; // still locked
};
std::expected<Contents, Error> contents_at(const AppendFile &file, std::uint64_t size,
                                           bool encrypted) {
    if (size > file.size()) {
        return std::unexpected(
            Error{ErrorCode::malformed_archive, "the archive is shorter than before the append"});
    }
    try {
        Contents c;
        if (encrypted) {
            auto e = solid::EncryptedArchive::open(reader_of(file), size);
            if (!e) {
                return std::unexpected(e.error());
            }
            c.ends = solid::ends_of(*e);
            c.encrypted = std::move(*e);
            return c;
        }
        auto index = solid::read_index_v2(reader_of(file), size);
        if (!index) {
            return std::unexpected(index.error());
        }
        c.ends = solid::ends_of(*index);
        c.index = std::move(*index);
        return c;
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory reading the index"});
    }
}

// An append under way: the marker is there from begin() to finish(). Unless finished, the archive
// is cut back, by undo() or at the latest by the destructor.
class Transaction {
  public:
    Transaction(AppendFile &file, const std::filesystem::path &archive, const AppendMarker &marker)
        : file_(file), archive_(archive), marker_(marker) {}
    Transaction(const Transaction &) = delete;
    Transaction &operator=(const Transaction &) = delete;
    ~Transaction() {
        try {
            (void)roll_back();
        } catch (...) { // the marker stays: recover_append
        }
    }

    std::expected<void, Error> begin() {
        if (auto r = solid::write_marker(solid::marker_path(archive_), marker_); !r) {
            return r;
        }
        active_ = true;
        return {};
    }

    // `why`, with what is left to do when the archive could not be put back.
    std::unexpected<Error> undo(Error why) {
        if (auto r = roll_back(); !r) {
            why.message += "; and undoing it failed (" + r.error().message +
                           "): the archive still reads as before, and recovering it (seedarc "
                           "recover) removes the rest";
        }
        return std::unexpected(std::move(why));
    }

    // The archive is complete: what is left is only the marker. Returns why that stayed, if so.
    std::string finish() {
        active_ = false;
        const auto r = solid::remove_marker(solid::marker_path(archive_));
        return r ? std::string{} : "the append marker could not be removed: " + r.error().message;
    }

  private:
    std::expected<void, Error> roll_back() {
        if (!active_) {
            return {};
        }
        active_ = false;
        if (auto r = file_.truncate(marker_.size); !r) {
            return r;
        }
        return solid::remove_marker(solid::marker_path(archive_));
    }

    AppendFile &file_;
    const std::filesystem::path &archive_;
    AppendMarker marker_;
    bool active_ = false;
};

solid::ArchiveSink plain_sink(AppendFile &file, const std::filesystem::path &path) {
    return {[&file] { return file.size(); },
            [&file](std::span<const std::byte> bytes) { return file.append(bytes); },
            reader_of(file),
            [&path]() -> std::expected<SafeOutputFile, Error> {
                const auto directory = SafeOutputDirectory::open_existing(path.parent_path());
                return directory ? directory->begin_file(solid::scratch_name)
                                 : std::unexpected(directory.error());
            }};
}

// The one addition written to an encrypted archive; positions are those in the plain archive.
class SealedSink {
  public:
    static std::expected<SealedSink, Error> make(AppendFile &file,
                                                 const solid::EncryptedArchive &before, bool padded,
                                                 const solid::RecoverySetting &recovery) {
        auto e = before.continue_with(
            [&file](std::span<const std::byte> bytes) { return file.append(bytes); },
            codec::random_bytes);
        if (!e) {
            return std::unexpected(e.error());
        }
        if (auto r = e->begin_addition(padded, recovery); !r) {
            return std::unexpected(r.error());
        }
        return SealedSink{std::move(*e), before.size()};
    }
    // Uses this object, which must stay where it is.
    solid::ArchiveSink sink(AppendFile &file, const std::filesystem::path &path) {
        solid::ArchiveSink s;
        s.bytes_written = [this] { return at_; };
        s.append = [this](std::span<const std::byte> bytes) {
            auto r = encryptor_.append(bytes);
            at_ += r ? bytes.size() : 0;
            return r;
        };
        s.end_addition = [this, &file, &path](const std::stop_token &stop) {
            return encryptor_.end_addition(
                [&](const solid::Encryptor::OuterEnd &end) -> std::expected<void, Error> {
                    if (end.recovery) {
                        recovery_bytes_ = end.recovery->segment_bytes();
                        if (auto r = solid::write_recovery(plain_sink(file, path), *end.recovery,
                                                           end.mark, stop);
                            !r) {
                            return r;
                        }
                    }
                    return file.flush();
                });
        };
        s.sealed = true;
        return s;
    }
    [[nodiscard]] std::uint64_t recovery_bytes() const noexcept { return recovery_bytes_; }

  private:
    SealedSink(solid::Encryptor encryptor, std::uint64_t at)
        : encryptor_(std::move(encryptor)), at_(at) {}
    solid::Encryptor encryptor_;
    std::uint64_t at_;
    std::uint64_t recovery_bytes_ = 0;
};

// `encrypted`: the archive before, unlocked.
std::expected<solid::Appended, Error>
write_at_end(AppendFile &file, const std::filesystem::path &path, Index &index,
             const solid::EncryptedArchive *encrypted, bool padded, const solid::FileSource &source,
             const PackOptions &options, solid::ProgressReporter &progress,
             const std::stop_token &stop) {
    std::optional<SealedSink> sealed;
    if (encrypted != nullptr) {
        auto made = SealedSink::make(file, *encrypted, padded, index.additions.back().recovery);
        if (!made) {
            return std::unexpected(made.error());
        }
        sealed.emplace(std::move(*made));
    }
    const auto sink = sealed ? sealed->sink(file, path) : plain_sink(file, path);
    auto jobs = solid::write_generation(sink, index, source, options, progress, stop);
    if (!jobs) {
        return std::unexpected(jobs.error());
    }
    if (auto r = file.flush(); !r) {
        return std::unexpected(r.error());
    }
    progress.begin(ProgressPhase::checking, file.size());
    if (auto r = solid::write_addition_end(sink, index, stop); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = file.flush(); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = file.check_appended(stop); !r) {
        return std::unexpected(r.error());
    }
    std::optional<solid::OpenedArchive> opened;
    std::optional<Contents> contents;
    if (sealed) {
        auto r = solid::open_sealed(reader_of(file), file.size(), *options.password);
        if (!r) {
            return std::unexpected(r.error());
        }
        opened.emplace(std::move(*r));
    } else {
        auto r = contents_at(file, file.size(), false);
        if (!r) {
            return std::unexpected(r.error());
        }
        contents.emplace(std::move(*r));
    }
    if (!solid::same_contents(opened ? opened->file.index : *contents->index, index)) {
        return std::unexpected(Error{ErrorCode::integrity_error, "written index differs"});
    }
    progress.end();
    return solid::Appended{std::move(*jobs), file.size(),
                           sealed ? std::optional{sealed->recovery_bytes()} : std::nullopt};
}
} // namespace

std::expected<AppendSummary, Error> append_in_place(const std::filesystem::path &archive,
                                                    std::span<const std::filesystem::path> inputs,
                                                    const PackOptions &options,
                                                    std::stop_token stop) {
    solid::ProgressReporter progress{options.on_progress};
    progress.begin(ProgressPhase::preparing, 0);
    const auto path = absolute_path(archive);
    if (!path) {
        return std::unexpected(path.error());
    }
    if (solid::is_in_volumes(*path)) {
        return solid::append_volumes(*path, inputs, options, std::move(stop));
    }
    auto file = AppendFile::open(*path);
    if (!file) {
        return std::unexpected(file.error());
    }
    const auto encrypted = require_version_2(*file);
    if (!encrypted) {
        return std::unexpected(encrypted.error());
    }
    const auto marker = solid::read_marker(*path);
    if (!marker) {
        return std::unexpected(marker.error());
    }
    const auto contents = contents_at(*file, file->size(), *encrypted);
    // Before anything is changed, a marker included.
    std::optional<solid::OpenedArchive> opened;
    if (contents && *encrypted) {
        if (!options.password) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, std::string{password_needed}});
        }
        auto r = solid::open_sealed(reader_of(*file), file->size(), *options.password);
        if (!r) {
            return std::unexpected(r.error());
        }
        opened.emplace(std::move(*r));
    }
    if (*marker) {
        if ((*marker)->archive != file->identity() ||
            (contents && !marker_fits(**marker, contents->ends))) {
            return std::unexpected(
                Error{ErrorCode::output_conflict,
                      "an append marker that belongs to another archive lies beside this one (its "
                      "name with .seedarc-append)"});
        }
        if (!contents) {
            return std::unexpected(
                Error{ErrorCode::integrity_error,
                      "an earlier append to this archive was interrupted; recover it first "
                      "(seedarc recover), which removes what that append had written"});
        }
        // That append was complete but for its marker.
        if (auto r = solid::remove_marker(solid::marker_path(*path)); !r) {
            return std::unexpected(r.error());
        }
    }
    if (!contents) {
        return std::unexpected(contents.error());
    }
    const auto &before = opened ? opened->file.index : *contents->index;
    if (options.volume_size) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "an append in place cannot put the archive into volumes"});
    }
    const auto recipe = solid::check_append(before, options, *encrypted);
    if (!recipe) {
        return std::unexpected(recipe.error());
    }
    AppendUndo undo;
    undo.archive = file->identity();
    undo.old_bytes = file->size();
    undo.old_fingerprint = contents->ends.back().fingerprint;
    std::string leftover;
    auto summary = solid::append_with(
        before, file->size(), *recipe, inputs, options, std::span{&undo.archive, 1}, stop,
        [&](Index &index,
            const solid::FileSource &source) -> std::expected<solid::Appended, Error> {
            Transaction transaction{
                *file, *path, {undo.archive, undo.old_bytes, undo.old_fingerprint, 0}};
            if (auto r = transaction.begin(); !r) {
                return std::unexpected(r.error());
            }
            auto written = write_at_end(
                *file, *path, index, opened ? &opened->locked->archive : nullptr,
                options.padding.value_or(opened && opened->padded(before.additions.size() - 1)),
                source, options, progress, stop);
            if (!written) {
                return transaction.undo(written.error());
            }
            undo.new_bytes = written->archive_bytes;
            undo.new_fingerprint = index.additions.back().fingerprint;
            if (*encrypted) {
                const auto now = contents_at(*file, file->size(), true);
                if (!now) {
                    return transaction.undo(now.error());
                }
                undo.new_fingerprint = now->ends.back().fingerprint;
            }
            leftover = transaction.finish();
            return written;
        });
    if (summary) {
        summary->undo = undo;
        summary->leftover = std::move(leftover);
    }
    return summary;
}

std::expected<RecoverSummary, Error> recover_append(const std::filesystem::path &archive) {
    const auto path = absolute_path(archive);
    if (!path) {
        return std::unexpected(path.error());
    }
    if (solid::is_in_volumes(*path)) {
        return solid::recover_volumes(*path);
    }
    auto file = AppendFile::open(*path);
    if (!file) {
        return std::unexpected(file.error());
    }
    const auto encrypted = require_version_2(*file);
    if (!encrypted) {
        return std::unexpected(encrypted.error());
    }
    const auto marker = solid::read_marker(*path);
    if (!marker) {
        return std::unexpected(marker.error());
    }
    RecoverSummary s;
    s.archive_bytes = file->size();
    const auto now = contents_at(*file, file->size(), *encrypted);
    if (!*marker) {
        if (!now) {
            return std::unexpected(now.error()); // damaged, and nothing says by an append
        }
        return s;
    }
    if ((*marker)->archive != file->identity()) {
        return std::unexpected(Error{ErrorCode::output_conflict,
                                     "the append marker belongs to another file; nothing was "
                                     "changed"});
    }
    if (now && marker_fits(**marker, now->ends)) {
        s.action = RecoverSummary::Action::marker_removed;
    } else if (now) {
        return std::unexpected(Error{ErrorCode::output_conflict,
                                     "the append marker does not fit this archive; nothing was "
                                     "changed"});
    } else if (now.error().code != ErrorCode::malformed_archive &&
               now.error().code != ErrorCode::integrity_error) {
        return std::unexpected(now.error()); // out of memory or unreadable: says nothing
    } else {
        const auto before = contents_at(*file, (*marker)->size, *encrypted);
        if (!before) {
            return std::unexpected(before.error());
        }
        if (before->ends.back().fingerprint != (*marker)->fingerprint) {
            return std::unexpected(Error{ErrorCode::integrity_error,
                                         "the archive before the append is not the one the marker "
                                         "names; nothing was changed"});
        }
        s.action = RecoverSummary::Action::cut_back;
        s.removed_bytes = file->size() - (*marker)->size;
        if (auto r = file->truncate((*marker)->size); !r) {
            return std::unexpected(r.error());
        }
        s.archive_bytes = file->size();
    }
    if (auto r = solid::remove_marker(solid::marker_path(*path)); !r) {
        return std::unexpected(r.error());
    }
    return s;
}

std::expected<void, Error> undo_append(const std::filesystem::path &archive,
                                       const AppendUndo &undo) {
    const auto changed = [] {
        return std::unexpected(Error{ErrorCode::output_conflict,
                                     "the archive changed since the append; nothing was undone"});
    };
    const auto path = absolute_path(archive);
    if (!path) {
        return std::unexpected(path.error());
    }
    if (solid::is_in_volumes(*path)) {
        return solid::undo_volumes(*path, undo);
    }
    auto file = AppendFile::open(*path);
    if (!file) {
        return std::unexpected(file.error());
    }
    if (file->identity() != undo.archive || file->size() != undo.new_bytes ||
        undo.old_bytes >= undo.new_bytes) {
        return changed();
    }
    const auto encrypted = require_version_2(*file);
    if (!encrypted) {
        return changed();
    }
    const auto now = contents_at(*file, undo.new_bytes, *encrypted);
    const auto before = contents_at(*file, undo.old_bytes, *encrypted);
    if (!now || !before || now->ends.back().fingerprint != undo.new_fingerprint ||
        before->ends.back().fingerprint != undo.old_fingerprint ||
        before->ends.size() + 1 != now->ends.size()) {
        return changed();
    }
    return file->truncate(undo.old_bytes);
}
} // namespace seedarc::experimental
