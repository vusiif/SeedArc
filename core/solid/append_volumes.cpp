// SPDX-License-Identifier: GPL-3.0-or-later
// The marker is on the disk before the first new volume, every new volume is written and flushed
// under a temporary name, and they get their names from the last to the first: until the first one
// has its name the archive reads as before, with the marker's help.
#include "solid/append_volumes.hpp"

#include "filesystem/append_file.hpp"
#include "solid/append_marker.hpp"
#include "solid/decode.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/volumes.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seedarc::experimental::solid {
namespace {
using internal::AppendFile;

Error conflict(std::string what) { return {ErrorCode::output_conflict, std::move(what)}; }

// Volume 1, kept open so that no other append or recovery runs meanwhile. It is not written to.
std::expected<AppendFile, Error> lock(const std::filesystem::path &archive) {
    return AppendFile::open(volume_path(archive, 1));
}

struct State {
    std::filesystem::path marker_file;
    std::optional<AppendMarker> marker;
    std::expected<ArchiveFile, Error> now; // with every volume there is
};
std::expected<State, Error> look(const std::filesystem::path &archive, const ObjectId &first) {
    auto marker = read_volume_marker(archive);
    if (!marker) {
        return std::unexpected(marker.error());
    }
    State s{volume_marker_path(archive), *marker, open_volumes(archive)};
    if (s.marker &&
        (s.marker->archive != first || (s.now && !marker_fits(*s.marker, s.now->index)))) {
        return std::unexpected(conflict("the append marker beside the volumes (their name with "
                                        ".seedarc-append) belongs to another archive; nothing was "
                                        "changed"));
    }
    return s;
}

// The archive before the append the marker tells of.
std::expected<ArchiveFile, Error> before_append(const std::filesystem::path &archive,
                                                const AppendMarker &marker) {
    auto a = open_volumes(archive, marker.volumes);
    if (a &&
        (a->size != marker.size || a->index.additions.back().fingerprint != marker.fingerprint)) {
        return std::unexpected(Error{ErrorCode::integrity_error,
                                     "the archive before the append is not the one the marker "
                                     "names; nothing was changed"});
    }
    return a;
}
} // namespace

std::expected<AppendSummary, Error> append_volumes(const std::filesystem::path &archive,
                                                   std::span<const std::filesystem::path> inputs,
                                                   const PackOptions &given, std::stop_token stop) {
    ProgressReporter progress{given.on_progress};
    progress.begin(ProgressPhase::preparing, 0);
    const auto locked = lock(archive);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    auto state = look(archive, locked->identity());
    if (!state) {
        return std::unexpected(state.error());
    }
    if (!state->now) {
        return std::unexpected(
            state->marker ? Error{ErrorCode::integrity_error,
                                  "an earlier append to this archive was interrupted; recover it "
                                  "first (seedarc recover), which removes what that append had "
                                  "written"}
                          : state->now.error());
    }
    if (state->marker) { // that append was complete, or had not named a volume yet
        if (auto r = remove_marker(state->marker_file); !r) {
            return std::unexpected(r.error());
        }
    }
    auto &old = *state->now;
    auto options = given;
    options.volume_size = old.volumes->volume_bytes();
    if (given.volume_size && given.volume_size != options.volume_size) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "an append in place keeps the archive's volume size"});
    }
    const auto recipe = check_append(old.index, options);
    if (!recipe) {
        return std::unexpected(recipe.error());
    }
    std::vector<ObjectId> skip;
    for (const auto &v : old.volumes->volumes()) {
        const auto id = AppendFile::identity_of(v.path);
        if (!id) {
            return std::unexpected(id.error());
        }
        skip.push_back(*id);
    }
    AppendUndo undo;
    undo.archive = locked->identity();
    undo.old_bytes = old.size;
    undo.old_fingerprint = old.index.additions.back().fingerprint;
    undo.old_volumes = static_cast<std::uint32_t>(old.volumes->volumes().size());
    const AppendMarker marker{undo.archive, undo.old_bytes, undo.old_fingerprint, undo.old_volumes};
    std::uint32_t written = 0, spanned = 0;
    std::string leftover;
    auto summary = append_with(
        old.index, old.size, *recipe, inputs, options, skip, stop,
        [&](Index &index, const FileSource &source) -> std::expected<Appended, Error> {
            if (auto r = write_marker(state->marker_file, marker); !r) {
                return std::unexpected(r.error());
            }
            std::optional<ArchiveOutput> out;
            const auto write = [&]() -> std::expected<Appended, Error> {
                auto begun = ArchiveOutput::continue_after(*old.volumes);
                if (!begun) {
                    return std::unexpected(begun.error());
                }
                out = std::move(*begun);
                auto jobs = write_generation(*out, index, source, options, progress, stop);
                if (!jobs) {
                    return std::unexpected(jobs.error());
                }
                const auto bytes = finish_archive(*out, index, {}, progress, stop, reader_of(old));
                if (!bytes) {
                    return std::unexpected(bytes.error());
                }
                const auto reread = open_volumes(archive);
                if (!reread) {
                    return std::unexpected(reread.error());
                }
                if (!same_contents(reread->index, index)) {
                    return std::unexpected(
                        Error{ErrorCode::integrity_error, "written index differs"});
                }
                return Appended{std::move(*jobs), *bytes};
            };
            auto r = write();
            const auto undone = r || !out ? std::expected<void, Error>{} : out->remove_published();
            if (!undone) { // the marker stays
                r.error().message += "; and undoing it failed (" + undone.error().message +
                                     "): the archive still reads as before, and recovering it "
                                     "(seedarc recover) removes the rest";
                return r;
            }
            const auto cleared = remove_marker(state->marker_file);
            if (r) {
                written = out->volumes();
                spanned = out->most_volumes(index);
                undo.new_bytes = r->archive_bytes;
                undo.new_fingerprint = index.additions.back().fingerprint;
            }
            if (!cleared) {
                const auto why =
                    "the append marker could not be removed: " + cleared.error().message;
                if (r) {
                    leftover = why;
                } else {
                    r.error().message += "; " + why;
                }
            }
            return r;
        });
    if (summary) {
        summary->added.volumes = written;
        summary->added.max_frame_volumes = spanned;
        summary->undo = undo;
        summary->leftover = std::move(leftover);
    }
    return summary;
}

std::expected<RecoverSummary, Error> recover_volumes(const std::filesystem::path &archive) {
    const auto locked = lock(archive);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    const auto state = look(archive, locked->identity());
    if (!state) {
        return std::unexpected(state.error());
    }
    RecoverSummary s;
    if (!state->marker) {
        if (!state->now) {
            return std::unexpected(state->now.error());
        }
        s.archive_bytes = state->now->size;
        return s;
    }
    if (state->now) {
        s.action = RecoverSummary::Action::marker_removed;
        s.archive_bytes = state->now->size;
    } else if (const auto code = state->now.error().code;
               code != ErrorCode::malformed_archive && code != ErrorCode::integrity_error) {
        return std::unexpected(state->now.error()); // says nothing about the archive
    } else {
        const auto before = before_append(archive, *state->marker);
        if (!before) {
            return std::unexpected(before.error());
        }
        const auto removed = before->volumes->remove_newer();
        if (!removed) {
            return std::unexpected(removed.error());
        }
        s.action = RecoverSummary::Action::cut_back;
        s.removed_bytes = *removed;
        s.archive_bytes = before->size;
    }
    if (auto r = remove_marker(state->marker_file); !r) {
        return std::unexpected(r.error());
    }
    return s;
}

std::expected<void, Error> undo_volumes(const std::filesystem::path &archive,
                                        const AppendUndo &undo) {
    const auto changed = [] {
        return std::unexpected(
            conflict("the archive changed since the append; nothing was undone"));
    };
    const auto locked = lock(archive);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    const auto state = look(archive, locked->identity());
    if (!state) {
        return std::unexpected(state.error());
    }
    const auto &now = state->now;
    if (locked->identity() != undo.archive || undo.old_volumes == 0 || !now ||
        now->size != undo.new_bytes || now->volumes->volumes().size() <= undo.old_volumes ||
        now->index.additions.back().fingerprint != undo.new_fingerprint) {
        return changed();
    }
    const AppendMarker marker{undo.archive, undo.old_bytes, undo.old_fingerprint, undo.old_volumes};
    const auto before = before_append(archive, marker);
    if (!before || before->index.additions.size() + 1 != now->index.additions.size()) {
        return changed();
    }
    // Interrupted from here on, recover_volumes finishes it.
    if (state->marker) {
        if (auto r = remove_marker(state->marker_file); !r) {
            return r;
        }
    }
    if (auto r = write_marker(state->marker_file, marker); !r) {
        return r;
    }
    if (const auto r = before->volumes->remove_newer(); !r) {
        return std::unexpected(Error{r.error().code, r.error().message +
                                                         "; recovering the archive (seedarc "
                                                         "recover) finishes it"});
    }
    return remove_marker(state->marker_file);
}
} // namespace seedarc::experimental::solid
