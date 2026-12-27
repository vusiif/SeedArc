// SPDX-License-Identifier: GPL-3.0-or-later
// extract_archive (port plan P3; selections and consolidate_archive P7): a solid archive, or part
// of it, into a new directory through safe output.
//
// Frames hold files grouped by recipe, not in path order, so the tree is planned from the index
// first: every directory is created up front, then each file is written below its directory as
// its frame is decoded (the handles of the current directory chain stay open and are reopened by
// recorded identity when the chain changes). Before publication the staged tree is checked again
// as a whole; on failure everything this run created is removed by identity, newest first.
#include "codec/crypto.hpp"
#include "filesystem/safe_output_internal.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/decode.hpp"
#include "solid/history.hpp"
#include "solid/history_consolidate.hpp"
#include "solid/inspect.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/staging.hpp"
#include "solid/worker_errors.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seedarc::experimental {

namespace extraction {
// The staging directory for `target`, next to it.
std::expected<SafeOutputDirectory, Error> staging_for(const std::filesystem::path &target) {
    const auto parent = SafeOutputDirectory::open_existing(target.parent_path());
    if (!parent) {
        return std::unexpected(parent.error());
    }
    return parent->create_staging_child(solid::utf8(target.filename()));
}

// Plans, creates and writes the picked part of `a` below the staging directory; checks and
// publishes nothing (Staging::check / publish do, once).
std::expected<void, Error> stage(Staging &staging, solid::ArchiveFile &a, const solid::Pick &p,
                                 const ExtractOptions &options, ExtractSummary &s,
                                 solid::ProgressReporter &progress, std::uint64_t output,
                                 std::stop_token stop) {
    if (auto r = staging.plan(a.index, p.files, p.directories); !r) {
        return r;
    }
    auto made = staging.make_directories();
    if (!made) {
        return std::unexpected(made.error());
    }
    s.directories = *made;
    s.frames = static_cast<std::uint64_t>(std::ranges::count(p.frames, char{1}));
    std::optional<ParallelWrite> writers;
    if (options.write_jobs > 1) {
        writers.emplace(staging, options.write_jobs, 2, stop);
        if (!writers->started()) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "cannot start writing threads"});
        }
    }
    auto decode = solid::decode_options(options.decode_jobs, options.memory_budget);
    const auto *first = a.index.entries.data();
    decode.progress = &progress;
    decode.counted = [&staging, first](const solid::Entry &e) {
        return staging.picked(static_cast<std::size_t>(&e - first));
    };
    progress.begin(ProgressPhase::decoding, output, staging.entries());
    auto visited = solid::visit_files(
        a,
        [&](const solid::Entry &e, std::span<const std::byte> bytes,
            const solid::Piece &piece) -> std::expected<void, Error> {
            if (stop.stop_requested()) {
                return std::unexpected(cancelled());
            }
            const auto entry = static_cast<std::size_t>(&e - first);
            if (!staging.picked(entry)) {
                return {}; // shares a frame with a picked file
            }
            // The writing step runs under solid::catching on every thread, so an exception from
            // it is the same error for one writer as for several.
            if (auto w = writers ? writers->push(e, entry, bytes, piece)
                                 : solid::catching("writing a file",
                                                   [&] {
                                                       return staging.write(e, entry, bytes, piece,
                                                                            staging.main_lane());
                                                   });
                !w) {
                return w;
            }
            s.bytes += bytes.size();
            s.files += piece.last ? 1 : 0;
            progress.add(bytes.size(), piece.last ? 1U : 0U);
            return {};
        },
        stop, {}, p.frames, decode);
    // A write failure comes before any later decoding error: its piece was handed over first.
    if (writers) {
        auto written = writers->finish(visited.has_value());
        writers.reset();
        if (!written) {
            return written;
        }
    }
    if (!visited) {
        return visited;
    }
    if (s.files != staging.entries()) {
        return std::unexpected(
            Error{ErrorCode::integrity_error, "solid archive: not every file was in a frame"});
    }
    progress.end();
    return {};
}
} // namespace extraction

namespace {
using extraction::cancelled;
using extraction::stage;
using extraction::Staging;
using extraction::staging_for;

std::expected<void, Error> with_cleanup(std::expected<void, Error> r, Staging &staging) {
    if (r) {
        return r;
    }
    auto error = r.error();
    if (const auto leftover = staging.rollback(); !leftover.empty()) {
        error.message += "; " + leftover;
    }
    return std::unexpected(std::move(error));
}
} // namespace

std::expected<void, Error> extraction::extract_picked(const std::filesystem::path &target,
                                                      solid::ArchiveFile &a, const solid::Pick &p,
                                                      const ExtractOptions &options,
                                                      ExtractSummary &s,
                                                      solid::ProgressReporter &progress,
                                                      std::uint64_t output, std::stop_token stop) {
    auto staging_dir = staging_for(target);
    if (!staging_dir) {
        return std::unexpected(staging_dir.error());
    }
    staging_dir->set_next_name(options.next_name);
    Staging staging{std::move(*staging_dir), stop};
    auto r = stage(staging, a, p, options, s, progress, output, stop);
    if (r) {
        // The staged files' own bytes; directories and names are checked too, but cost little.
        progress.begin(ProgressPhase::checking, output, staging.entries());
        r = staging.publish(options.write_jobs, &progress, options.recheck_contents);
    }
    if (r) {
        progress.end();
    }
    return with_cleanup(std::move(r), staging);
}

std::expected<ExtractSummary, Error> extract_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     std::stop_token stop) {
    return extract_archive(archive, new_directory, {}, std::move(stop));
}

std::expected<ExtractSummary, Error> extract_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     std::span<const std::string> paths,
                                                     std::stop_token stop) {
    return extract_archive(archive, new_directory, paths, ExtractOptions{}, std::move(stop));
}

std::expected<ExtractSummary, Error> extract_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     std::span<const std::string> paths,
                                                     const ExtractOptions &options,
                                                     std::stop_token stop) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(new_directory, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output directory"});
    }
    auto opened = solid::open_with_password(archive, options.password);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    auto *a = &opened->file;
    if (a->index.history) {
        const auto target_gen = options.at_generation.value_or(
            static_cast<std::uint32_t>(a->index.generations.size() - 1));
        auto projected = solid::project_snapshot_index(a->index, target_gen);
        if (!projected) {
            return std::unexpected(projected.error());
        }
        a->index = std::move(*projected);
    } else if (options.at_generation.has_value()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "--at applies only to history archives"});
    }
    const auto picked = solid::pick(a->index, paths); // before anything is created
    if (!picked) {
        return std::unexpected(picked.error());
    }
    // What the selection will write, from the index (saturating: aliases of a split file can
    // declare more than 2^64 bytes); expansion-limits.md D3.
    std::uint64_t output = 0;
    for (std::size_t i = 0; i < a->index.entries.size(); ++i) {
        if (picked->files[i] != 0) {
            const auto size = a->index.entries[i].size;
            output = size > std::numeric_limits<std::uint64_t>::max() - output
                         ? std::numeric_limits<std::uint64_t>::max()
                         : output + size;
        }
    }
    // The limit first, as the header promises: a plan that will be refused is not offered to the
    // front end for confirmation.
    if (options.max_output_bytes && output > *options.max_output_bytes) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "extraction would write " + std::to_string(output) +
                                                 " bytes, more than the limit of " +
                                                 std::to_string(*options.max_output_bytes)});
    }
    if (stop.stop_requested()) {
        return std::unexpected(cancelled());
    }
    if (options.on_plan) {
        options.on_plan(output, opened->file_bytes);
    }
    // A front end refuses the plan by requesting a stop from on_plan (GUI-001), or the user
    // cancelled meanwhile: return before the staging directory exists, so nothing is created.
    if (stop.stop_requested()) {
        return std::unexpected(cancelled());
    }
    ExtractSummary s;
    s.unfinished_bytes = a->unfinished;
    solid::ProgressReporter progress{options.on_progress};
    if (auto done = extraction::extract_picked(target, *a, *picked, options, s, progress, output,
                                               std::move(stop));
        !done) {
        return std::unexpected(done.error());
    }
    return s;
}

std::expected<ConsolidateSummary, Error> consolidate_archive(const std::filesystem::path &archive,
                                                             const std::filesystem::path &output,
                                                             const PackOptions &options,
                                                             std::stop_token stop) {
    std::error_code ec;
    const auto target =
        std::filesystem::absolute(options.volume_size ? volume_path(output, 1) : output, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
    }
    if (!options.into.empty()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "consolidating keeps every path as it is"});
    }
    auto opened = solid::open_with_password(archive, options.password);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    auto *a = &opened->file;
    const auto &before = a->index;
    if (before.history) {
        if (options.history_keep == HistoryKeep::none) {
            return std::unexpected(solid::refuse_history_consolidate());
        }
        return solid::consolidate_history_archive(*opened, output, options, std::move(stop));
    }
    if (options.history_keep != HistoryKeep::none || options.drop_history) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument,
                  "--keep-latest, --keep-last and --drop-history apply only to history archives"});
    }
    if (auto ok = solid::check_encryption_options(opened->locked != nullptr, options.password,
                                                  options.padding);
        !ok) {
        return std::unexpected(ok.error());
    }
    ConsolidateSummary s;
    s.generations_before = static_cast<std::uint32_t>(before.generations.size());
    s.archive_bytes_before = opened->file_bytes;
    s.recipe_from_last = options.recipe.empty();
    PackOptions pack = options;
    const codec::WipeAtEnd wipe{pack.password};
    // The times come from the index (hooks.adjust below), not from the extracted files.
    pack.time_resolution_ns = exact_time_resolution_ns;
    pack.format = before.format;
    pack.allow_empty = before.format == solid::format_version_2;
    if (s.recipe_from_last) {
        pack.recipe = solid::recipe_text(before.generations.back().recipe);
    }
    const auto parsed =
        solid::parse_recipe(pack.recipe, pack.format); // before the extraction, not after it
    if (!parsed) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a solid recipe (canonical text or 0x Seed value)"});
    }
    const auto recipe = solid::with_small_blocks(*parsed, options, before.format);
    if (!recipe) {
        return std::unexpected(recipe.error());
    }
    s.recipe_from_last = s.recipe_from_last && *recipe == before.generations.back().recipe;
    std::map<std::string_view, const solid::Entry *, std::less<>> old;
    try {
        for (const auto &e : before.entries) {
            old.emplace(e.path, &e);
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory reading the index"});
    }
    const auto differs = [](std::string_view what) {
        return std::unexpected(Error{ErrorCode::integrity_error,
                                     "consolidate: the rebuilt archive differs from the old one: " +
                                         std::string{what}});
    };
    solid::PackHooks hooks;
    if (!before.additions.empty()) {
        hooks.recovery = before.additions.back().recovery;
    }
    // The extracted files carry the recorded times only as precisely as this file system keeps
    // them: the index's own values go into the new archive.
    hooks.adjust = [&](solid::Index &index) -> std::expected<void, Error> {
        if (index.entries.size() != before.entries.size()) {
            return differs("file count");
        }
        for (auto &e : index.entries) {
            const auto it = old.find(e.path);
            if (it == old.end() || it->second->size != e.size) {
                return differs(e.path);
            }
            e.modified = it->second->modified;
        }
        return {};
    };
    hooks.before_commit = [&](const solid::Index &index) -> std::expected<void, Error> {
        if (index.entries.size() != before.entries.size() ||
            index.directories != before.directories) {
            return differs("file count or empty directories");
        }
        for (const auto &e : index.entries) {
            const auto it = old.find(e.path);
            if (it == old.end() || it->second->size != e.size || it->second->crc != e.crc ||
                it->second->modified != e.modified) {
                return differs(e.path);
            }
        }
        return {};
    };

    if (opened->locked) { // no plain files on the disk (ADR-0034 section 10)
        pack.padding = options.padding.value_or(opened->padded(before.additions.size() - 1));
        hooks.encrypt.cost = opened->locked->archive.cost();
        hooks.directories = before.directories;
        auto scratch = solid::begin_output(target); // also: nothing there yet
        if (!scratch) {
            return std::unexpected(scratch.error());
        }
        try {
            const std::vector<char> all(before.entries.size(), 1);
            auto files = solid::SealedFiles::copy(
                *a, all, std::move(*scratch),
                solid::decode_options(options.jobs.value_or(1), options.memory_budget), nullptr,
                stop);
            if (!files) {
                return std::unexpected(files.error());
            }
            hooks.files = &*files;
            auto packed = solid::pack_tree_with({}, target, pack, hooks, stop);
            if (!packed) {
                return std::unexpected(packed.error());
            }
            s.packed = std::move(*packed);
            return s;
        } catch (const std::bad_alloc &) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "out of memory consolidating the archive"});
        }
    }

    auto staging_dir = staging_for(target);
    if (!staging_dir) {
        return std::unexpected(staging_dir.error());
    }
    Staging staging{std::move(*staging_dir), stop, true};
    ExtractSummary extracted;
    std::expected<PackSummary, Error> packed =
        std::unexpected(Error{ErrorCode::integrity_error, "not packed"});
    const auto everything = solid::pick(before, {});
    // consolidate_archive reports only its packing (PackOptions::on_progress), below.
    solid::ProgressReporter silent{ProgressCallback{}};
    auto r = everything
                 ? stage(staging, *a, *everything, ExtractOptions{}, extracted, silent, 0, stop)
                 : std::expected<void, Error>{std::unexpected(everything.error())};
    if (r) {
        r = staging.check(); // the tree is packed from where it stands, so checked first
    }
    if (r) {
        const auto name = staging.staging_name();
        if (!name) {
            r = std::unexpected(Error{ErrorCode::integrity_error, "staging directory has no name"});
        } else {
            const auto tree = target.parent_path() /
                              std::filesystem::path{std::u8string{name->begin(), name->end()}} /
                              std::filesystem::path{Staging::nested_name};
            packed = solid::pack_tree_with(std::span{&tree, 1}, target, pack, hooks, stop);
            if (!packed) {
                r = std::unexpected(packed.error());
            }
        }
    }
    // The staging tree is never published: removed by identity whether packing worked or not.
    const auto leftover = staging.rollback();
    if (!r) {
        auto error = r.error();
        if (!leftover.empty()) {
            error.message += "; " + leftover;
        }
        return std::unexpected(std::move(error));
    }
    s.packed = std::move(*packed);
    s.leftover = leftover;
    return s;
}
} // namespace seedarc::experimental