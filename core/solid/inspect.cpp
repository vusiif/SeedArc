// SPDX-License-Identifier: GPL-3.0-or-later
// Reading an archive without writing anything (moved out of solid_archive.cpp and extract.cpp
// unchanged, review 2026-12-14 batch 4): the selection extract uses (pick), describe_archive,
// list_archive with listing_of, and verify_archive.
#include "solid/inspect.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/decode.hpp"
#include "solid/encryption.hpp"
#include "solid/history.hpp"
#include "solid/progress.hpp"
#include "solid/recovery.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <new>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace seedarc::experimental {
namespace solid {
namespace {
std::string_view without_slashes(std::string_view path) {
    while (path.ends_with('/')) {
        path.remove_suffix(1);
    }
    return path;
}
} // namespace

std::expected<Pick, Error> pick(const Index &index, std::span<const std::string> paths) {
    Pick p;
    try {
        const bool all = paths.empty();
        p.files.assign(index.entries.size(), all ? 1 : 0);
        p.directories.assign(index.directories.size(), all ? 1 : 0);
        p.frames.assign(index.frames.size(), 0);
        // Looked up by path, not path by path: a front end may name every file (GUI-006 3.3).
        std::unordered_map<std::string_view, bool> wanted; // whether something has that path
        wanted.reserve(paths.size());
        for (const auto &given : paths) {
            wanted.emplace(without_slashes(given), false);
        }
        // The path itself, or a directory it is below, is wanted.
        const auto covered = [&wanted](std::string_view path) {
            bool any = false;
            for (std::size_t end = 0; end != std::string_view::npos;) {
                end = path.find('/', end + 1);
                if (const auto it = wanted.find(path.substr(0, end)); it != wanted.end()) {
                    it->second = any = true;
                }
            }
            return any;
        };
        if (!all) {
            for (std::size_t i = 0; i < index.entries.size(); ++i) {
                p.files[i] = covered(index.entries[i].path) ? 1 : 0;
            }
            for (std::size_t i = 0; i < index.directories.size(); ++i) {
                p.directories[i] = covered(index.directories[i]) ? 1 : 0;
            }
        }
        for (const auto &given : paths) {
            const auto want = without_slashes(given);
            if (want.empty()) {
                return std::unexpected(Error{ErrorCode::invalid_argument,
                                             "an empty path selects nothing: '" + given + "'"});
            }
            if (!wanted.find(want)->second) {
                return std::unexpected(
                    Error{ErrorCode::invalid_argument, "not in the archive: " + given});
            }
        }
        for (std::size_t i = 0; i < index.entries.size(); ++i) {
            if (p.files[i] != 0) {
                const auto &e = index.entries[i];
                std::fill_n(p.frames.begin() + e.frame, e.frames, char{1}); // ranges checked
            }
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory selecting files"});
    }
    return p;
}
} // namespace solid

std::expected<ArchiveDescription, Error>
describe_archive(const std::filesystem::path &archive, const std::optional<std::string> &password) {
    auto opened = solid::open_with_password(archive, password);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    const auto *a = &opened->file;
    const auto &m = a->index;
    ArchiveDescription d;
    d.archive_bytes = opened->file_bytes;
    if (opened->locked) {
        d.encrypted = true;
        d.decrypted_bytes = a->size;
    }
    d.unfinished_bytes = a->unfinished;
    if (const auto &volumes = opened->volumes()) {
        d.volumes = static_cast<std::uint32_t>(volumes->volumes().size());
        d.volume_size = volumes->volume_bytes();
    }
    d.format_version = m.format;
    d.experimental = m.format != solid::format_version; // version 1 is frozen (ADR-0017)
    d.history = m.history;
    d.trailer_level = m.trailer_level;
    d.recipe = solid::recipe_text(m.generations.back().recipe);
    d.recipe_seed = solid::encode_seed(m.generations.back().recipe);
    for (std::size_t g = 0; g < m.generations.size(); ++g) {
        const auto &gen = m.generations[g];
        GenerationDescription gd;
        gd.index = static_cast<std::uint32_t>(g);
        gd.files = gen.end_file - gen.first_file;
        gd.frames = gen.end_frame - gen.first_frame;
        for (auto f = gen.first_frame; f < gen.end_frame; ++f) {
            gd.raw_bytes += m.frames[f].raw;
        }
        gd.recipe = solid::recipe_text(gen.recipe);
        gd.recipe_seed = solid::encode_seed(gen.recipe);
        if (m.format == solid::format_version_2) {
            const auto &added = m.additions[g];
            for (const auto b : added.fingerprint) {
                constexpr std::string_view digits = "0123456789abcdef";
                gd.content_fingerprint += digits[std::to_integer<std::size_t>(b >> 4)];
                gd.content_fingerprint += digits[std::to_integer<std::size_t>(b & std::byte{15})];
            }
            gd.front_tables = !added.table_bytes.empty();
            gd.added_time = added.added_time;
            gd.note = added.note;
            gd.recovery = {added.recovery.kind, added.recovery.value};
            gd.recovery_volume_size = added.recovery.volume_bytes;
            gd.recovery_bytes = opened->recovery_bytes(g);
            gd.padded = opened->locked && opened->locked->archive.segments()[g].padded;
            if (m.history) {
                gd.ref_files = added.refs.size();
                gd.deleted_files = added.deleted_files.size();
                gd.deleted_dirs = added.deleted_dirs.size();
                d.stored_files += gd.files;
                d.ref_files += gd.ref_files;
            } else {
                gd.removed_files_from_here = added.change_log.removed_files_from_here;
                gd.omitted_change_log_entries = added.change_log.omitted_entries;
                gd.change_log = added.change_log.entries;
            }
        }
        d.generations.push_back(std::move(gd));
    }
    d.frames = m.frames.size();
    for (const auto &f : m.frames) {
        d.max_frame_raw_bytes = std::max(d.max_frame_raw_bytes, f.raw);
        d.raw_bytes += f.raw;
    }
    // ADR-0008 aliases: entries that repeat an earlier entry's frame and offset (size > 0).
    // Sums saturate: many aliases of a split file can declare more than 2^64 bytes.
    const auto add = [](std::uint64_t &sum, std::uint64_t value) {
        sum = value > std::numeric_limits<std::uint64_t>::max() - sum
                  ? std::numeric_limits<std::uint64_t>::max()
                  : sum + value;
    };
    std::set<std::pair<std::uint32_t, std::uint64_t>> seen;
    for (const auto &e : m.entries) {
        if (!m.history) {
            add(d.expanded_bytes, e.size);
        }
        if (e.size > 0 && !seen.emplace(e.frame, e.frame_offset).second) {
            ++d.alias_files;
            add(d.alias_bytes, e.size);
        }
    }
    if (m.history) {
        const auto snap =
            solid::resolve_snapshot(m, static_cast<std::uint32_t>(m.generations.size() - 1));
        if (!snap) {
            return std::unexpected(snap.error());
        }
        d.files = snap->files.size();
        d.empty_directories = snap->empty_directories.size();
        d.split_files = 0;
        for (const auto &lf : snap->files) {
            add(d.expanded_bytes, lf.size);
            if (m.entries[lf.global_entry].frames > 1) {
                ++d.split_files;
            }
        }
    } else {
        d.files = m.entries.size();
        d.empty_directories = m.directories.size();
        d.split_files = static_cast<std::uint64_t>(
            std::ranges::count_if(m.entries, [](const solid::Entry &e) { return e.frames > 1; }));
    }
    d.trailer_stored_bytes = m.trailer_stored_bytes;
    d.trailer_raw_bytes = m.trailer_raw_bytes;
    return d;
}

std::expected<ArchiveListing, Error> list_archive(const std::filesystem::path &archive,
                                                  const std::optional<std::string> &password) {
    ListOptions options;
    options.password = password;
    return list_archive(archive, options);
}

std::expected<ArchiveListing, Error> list_archive(const std::filesystem::path &archive,
                                                  const ListOptions &options) {
    const auto opened = solid::open_with_password(archive, options.password);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    const auto *a = &opened->file;
    auto listing = solid::listing_of(a->index, options.at_generation);
    if (listing) {
        listing->unfinished_bytes = a->unfinished;
    }
    return listing;
}

std::expected<ArchiveListing, Error> solid::listing_of(const Index &m,
                                                       std::optional<std::uint32_t> at_generation) {
    ArchiveListing out;
    try {
        if (!m.history) {
            if (at_generation.has_value()) {
                return std::unexpected(
                    Error{ErrorCode::invalid_argument, "--at applies only to history archives"});
            }
            out.files.reserve(m.entries.size());
            std::set<std::pair<std::uint32_t, std::uint64_t>>
                seen; // as describe_archive counts aliases
            std::uint32_t gen = 0;
            for (std::size_t i = 0; i < m.entries.size(); ++i) {
                const auto &e = m.entries[i];
                while (gen + 1 < m.generations.size() && i >= m.generations[gen].end_file) {
                    ++gen;
                }
                ListedFile f;
                f.path = e.path;
                f.size = e.size;
                f.modified = e.modified;
                f.first_frame = e.frame;
                f.frames = e.frames;
                // A split file's frames hold exactly its bytes (check_recipe_frames), so its decode
                // cost is its size: no walk over its frames per alias.
                f.decode_bytes = e.frames > 1 ? e.size : m.frames[e.frame].raw;
                f.generation = gen;
                f.alias = e.size > 0 && !seen.emplace(e.frame, e.frame_offset).second;
                out.files.push_back(std::move(f));
            }
            out.empty_directories = m.directories;
            return out;
        }
        const auto target =
            at_generation.value_or(static_cast<std::uint32_t>(m.generations.size() - 1));
        auto snap = resolve_snapshot(m, target);
        if (!snap) {
            return std::unexpected(snap.error());
        }
        std::vector<char> entry_alias(m.entries.size(), 0);
        {
            std::set<std::pair<std::uint32_t, std::uint64_t>> seen;
            for (std::size_t i = 0; i < m.entries.size(); ++i) {
                const auto &e = m.entries[i];
                if (e.size > 0 && !seen.emplace(e.frame, e.frame_offset).second) {
                    entry_alias[i] = 1;
                }
            }
        }
        out.history = true;
        out.snapshot_generation = target;
        out.files.reserve(snap->files.size());
        for (const auto &lf : snap->files) {
            const auto &src = m.entries[lf.global_entry];
            ListedFile f;
            f.path = std::string{lf.path};
            f.size = lf.size;
            f.modified = lf.modified;
            f.generation = lf.generation;
            if (lf.is_ref) {
                f.source_generation = lf.source_gen;
            }
            f.first_frame = src.frame;
            f.frames = src.frames;
            f.decode_bytes = src.frames > 1 ? src.size : m.frames[src.frame].raw;
            f.alias = !lf.is_ref && entry_alias[lf.global_entry] != 0;
            out.files.push_back(std::move(f));
        }
        out.empty_directories = std::move(snap->empty_directories);
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory listing the archive"});
    }
    return out;
}

std::expected<VerifySummary, Error> verify_archive(const std::filesystem::path &archive,
                                                   std::stop_token stop) {
    return verify_archive(archive, VerifyOptions{}, std::move(stop));
}

std::expected<VerifySummary, Error> verify_archive(const std::filesystem::path &archive,
                                                   const VerifyOptions &options,
                                                   std::stop_token stop) {
    auto opened = solid::open_with_password(archive, options.password);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    auto *a = &opened->file;
    VerifySummary s;
    if (auto &volumes = opened->volumes()) { // first, since it says which files to fetch again
        if (auto r = volumes->check_contents(stop); !r) {
            return std::unexpected(r.error());
        }
        s.volumes = static_cast<std::uint32_t>(volumes->volumes().size());
    }
    s.frames = a->index.frames.size();
    s.unfinished_bytes = a->unfinished;
    solid::ProgressReporter progress{options.on_progress};
    std::uint64_t total = 0; // every file's size, aliases included (saturating, as describe)
    for (const auto &e : a->index.entries) {
        total = e.size > std::numeric_limits<std::uint64_t>::max() - total
                    ? std::numeric_limits<std::uint64_t>::max()
                    : total + e.size;
    }
    progress.begin(ProgressPhase::decoding, total, a->index.entries.size());
    auto decode = solid::decode_options(options.jobs, options.memory_budget);
    decode.progress = &progress;
    auto r = solid::visit_archive(
        *a,
        [&](const solid::Entry &, std::span<const std::byte> bytes,
            const solid::Piece &piece) -> std::expected<void, Error> {
            s.bytes += bytes.size();
            s.files += piece.last ? 1 : 0;
            progress.add(bytes.size(), piece.last ? 1U : 0U);
            return {};
        },
        stop, {}, decode);
    if (!r) {
        return std::unexpected(r.error());
    }
    progress.end();
    if (opened->locked) { // what the plain archive does not hold
        if (auto ok = opened->locked->archive.check_padding(stop); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (auto ok = opened->locked ? opened->locked->archive.check_recovery(stop)
                                 : solid::check_recovery_data(*a, stop);
        !ok) {
        return std::unexpected(ok.error());
    }
    for (std::size_t g = 0; g < a->index.additions.size(); ++g) {
        s.recovery_bytes += opened->recovery_bytes(g);
    }
    return s;
}
} // namespace seedarc::experimental
