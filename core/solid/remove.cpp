// SPDX-License-Identifier: GPL-3.0-or-later
// remove_from_archive and check_remove (ADR-0021): write a new archive of the same version with
// selected paths removed, processed per generation (copy untouched gens, stage-and-repack touched
// gens with their own recipe and recorded modification times, drop emptied gens).
#include "solid/remove.hpp"

#include "seedarc/checked_arithmetic.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/addition_writer.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/encode.hpp"
#include "solid/history.hpp"
#include "solid/input_source.hpp"
#include "solid/inspect.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/recipe.hpp"
#include "solid/recovery.hpp"
#include "solid/splice.hpp"
#include "solid/staging.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace seedarc::experimental {
namespace {

std::uint64_t saturating_add(std::uint64_t a, std::uint64_t b) noexcept {
    return b > std::numeric_limits<std::uint64_t>::max() - a
               ? std::numeric_limits<std::uint64_t>::max()
               : a + b;
}

Error out_of_memory() {
    return {ErrorCode::resource_limit, "out of memory planning archive removal"};
}

Error cancelled_error() { return {ErrorCode::cancelled, "remove cancelled"}; }

std::string_view without_slashes(std::string_view path) noexcept {
    while (path.ends_with('/')) {
        path.remove_suffix(1);
    }
    return path;
}

void add_issue(std::vector<PlanIssue> &issues, ErrorCode code, std::string message) {
    PlanIssue i;
    i.code = code;
    i.message = std::move(message);
    issues.push_back(std::move(i));
}

void check_output_path(std::vector<PlanIssue> &issues, const std::filesystem::path &output) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(output, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        add_issue(issues, ErrorCode::invalid_argument, "invalid output path");
        return;
    }
    const auto status = std::filesystem::symlink_status(target, ec);
    if (!ec && status.type() != std::filesystem::file_type::not_found) {
        add_issue(issues, ErrorCode::output_conflict, "the output already exists");
        return;
    }
    if (!std::filesystem::is_directory(target.parent_path(), ec)) {
        add_issue(issues, ErrorCode::invalid_argument, "the output's folder does not exist");
    }
}

RemovePlan make_public_plan(const solid::RemovalSelection &sel, std::uint64_t archive_bytes,
                            std::vector<PlanIssue> issues) {
    RemovePlan plan;
    plan.issues = std::move(issues);
    plan.input_archive_bytes = archive_bytes;
    if (plan.issues.empty()) {
        plan.generations = sel.generations;
        plan.removed_files = sel.removed_file_count;
        plan.removed_bytes = sel.removed_bytes;
        plan.removed_empty_directories = sel.removed_empty_directories;
        plan.added_empty_directories = sel.added_empty_directories;
        plan.kept_files = sel.kept_files;
        plan.kept_bytes = sel.kept_bytes;
        plan.kept_empty_directories = sel.new_directories.size();
        plan.staging_bytes = sel.staging_bytes;
        plan.copied_frame_bytes = sel.copied_frame_bytes;
    }
    return plan;
}

// Version 2: which addition brings which empty directory once the paths `wanted` are gone. Each
// keeps its own, less those removed; a directory only now empty goes to the last addition that had
// something below it, where nothing recorded before it can contradict it.
std::vector<std::vector<std::string>> plan_directories(const solid::Index &index,
                                                       const solid::RemovalSelection &sel,
                                                       const std::set<std::string_view> &wanted) {
    const auto removed = [&](std::string_view path) {
        for (auto end = path.size(); end != std::string_view::npos && end != 0;
             end = path.rfind('/', end - 1)) {
            if (wanted.contains(path.substr(0, end))) {
                return true;
            }
        }
        return false;
    };
    std::vector<std::vector<std::string>> out(index.generations.size());
    std::set<std::string_view> kept;
    std::map<std::string_view, std::uint32_t> gone; // path -> its addition
    for (std::uint32_t g = 0; g < index.generations.size(); ++g) {
        for (const auto &d : index.additions[g].directories) {
            if (removed(d)) {
                gone.insert_or_assign(d, g);
            } else {
                kept.insert(d);
                out[g].push_back(d);
            }
        }
        for (auto i = index.generations[g].first_file; i < index.generations[g].end_file; ++i) {
            if (sel.removed_files[i] != 0) {
                gone.insert_or_assign(index.entries[i].path, g);
            }
        }
    }
    for (const auto &d : sel.new_directories) {
        if (kept.contains(d)) {
            continue;
        }
        const auto below = d + "/";
        std::uint32_t last = 0;
        for (auto it = gone.lower_bound(below); it != gone.end() && it->first.starts_with(below);
             ++it) {
            last = std::max(last, it->second);
        }
        out[last].push_back(d);
    }
    for (auto &list : out) {
        std::ranges::sort(list);
    }
    return out;
}

std::uint32_t saturating_add_u32(std::uint32_t a, std::uint64_t b) noexcept {
    constexpr auto max_u32 = std::numeric_limits<std::uint32_t>::max();
    return b >= max_u32 - a ? max_u32 : static_cast<std::uint32_t>(a + b);
}

void omit_oldest(solid::ChangeLog &log, std::size_t count) {
    log.entries.erase(log.entries.begin(),
                      log.entries.begin() + static_cast<std::ptrdiff_t>(count));
    log.omitted_entries = saturating_add_u32(log.omitted_entries, count);
}

// Counted first and erased at once: a crafted archive can have very many entries to merge.
std::uint32_t trim_addition_log(solid::ChangeLog &log, std::size_t keep_tail) {
    auto bytes = solid::change_log_bytes(log);
    std::size_t gone = 0;
    while (log.entries.size() - gone > keep_tail &&
           (log.entries.size() - gone > solid::max_change_log_entries ||
            bytes > solid::max_change_log_addition_bytes)) {
        bytes -= solid::change_log_entry_bytes(log.entries[gone++]);
    }
    omit_oldest(log, gone);
    return static_cast<std::uint32_t>(gone);
}

std::uint32_t trim_archive_logs(std::vector<solid::ChangeLog> &logs, std::size_t archive_limit,
                                std::size_t protect_last_tail) {
    std::uint64_t total = 0;
    for (const auto &log : logs) {
        total += solid::change_log_bytes(log);
    }
    std::size_t dropped = 0;
    for (std::size_t s = 0; s < logs.size() && total > archive_limit; ++s) {
        auto &log = logs[s];
        const std::size_t min_keep = s + 1 == logs.size() ? protect_last_tail : 0;
        std::size_t gone = 0;
        while (total > archive_limit && log.entries.size() - gone > min_keep) {
            total -= solid::change_log_entry_bytes(log.entries[gone++]);
        }
        omit_oldest(log, gone);
        dropped += gone;
    }
    return static_cast<std::uint32_t>(dropped);
}

std::expected<void, Error> check_change_log_options(const solid::Index &index,
                                                    const std::optional<ChangeLogRecord> &record) {
    if (!record) {
        return {};
    }
    if (record->kind != ChangeLogKind::removed && record->kind != ChangeLogKind::replaced) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid change log kind"});
    }
    if (index.format != solid::format_version_2) {
        return std::unexpected(
            Error{ErrorCode::unsupported_feature,
                  "recording a change log requires an archive of format version 2"});
    }
    return {};
}

} // namespace

solid::ChangeLogPlan solid::plan_change_logs(const Index &index, const RemovalSelection &sel,
                                             std::span<const std::string> paths,
                                             const std::optional<ChangeLogRecord> &record,
                                             std::size_t archive_limit) {
    ChangeLogPlan plan;
    if (index.format != format_version_2 || index.history || sel.generations.empty()) {
        return plan;
    }
    std::size_t surviving = 0;
    std::optional<std::size_t> first_surviving;
    for (std::size_t g = 0; g < sel.generations.size(); ++g) {
        if (sel.generations[g].action != RemoveAction::drop) {
            if (!first_surviving) {
                first_surviving = g;
            }
            ++surviving;
        }
    }
    if (!first_surviving || surviving == 0) {
        return plan;
    }

    // Carry existing logs forward; dropped additions merge into the previous surviving addition,
    // or into the first surviving addition if none precedes them, preserving chronological order.
    std::vector<ChangeLog> base(surviving);
    std::size_t target_s = 0;
    for (std::size_t g = 0; g < sel.generations.size(); ++g) {
        const auto &old_log = index.additions[g].change_log;
        if (g < *first_surviving) {
            base[0].omitted_entries =
                saturating_add_u32(base[0].omitted_entries, old_log.omitted_entries);
            base[0].entries.insert(base[0].entries.end(), old_log.entries.begin(),
                                   old_log.entries.end());
        } else if (sel.generations[g].action != RemoveAction::drop) {
            const auto s = static_cast<std::size_t>(*sel.generations[g].new_generation);
            base[s].removed_files_from_here = old_log.removed_files_from_here;
            base[s].omitted_entries =
                saturating_add_u32(base[s].omitted_entries, old_log.omitted_entries);
            base[s].entries.insert(base[s].entries.end(), old_log.entries.begin(),
                                   old_log.entries.end());
            target_s = s;
        } else {
            base[target_s].omitted_entries =
                saturating_add_u32(base[target_s].omitted_entries, old_log.omitted_entries);
            base[target_s].entries.insert(base[target_s].entries.end(), old_log.entries.begin(),
                                          old_log.entries.end());
        }
    }

    std::uint32_t base_omitted = 0;
    for (auto &log : base) {
        base_omitted = saturating_add_u32(base_omitted, trim_addition_log(log, 0));
    }
    base_omitted = saturating_add_u32(base_omitted, trim_archive_logs(base, archive_limit, 0));

    if (!record) {
        plan.logs = std::move(base);
        plan.omitted = base_omitted;
        return plan;
    }

    // Outermost selected paths in UTF-8 byte order (deduplicated, nested paths dropped).
    std::set<std::string_view> want_set;
    for (const auto &given : paths) {
        if (const auto w = without_slashes(given); !w.empty()) {
            want_set.insert(w);
        }
    }
    struct TargetInfo {
        bool is_file = false;
        std::uint32_t files = 0;
    };
    std::vector<std::string_view> minimal;
    std::unordered_map<std::string_view, TargetInfo> info;
    info.reserve(want_set.size());
    for (const std::string_view w : want_set) {
        bool covered = false;
        for (std::size_t pos = w.find('/'); pos != std::string_view::npos;
             pos = w.find('/', pos + 1)) {
            if (want_set.contains(w.substr(0, pos))) {
                covered = true;
                break;
            }
        }
        if (!covered) {
            minimal.push_back(w);
            info.emplace(w, TargetInfo{});
        }
    }
    for (const auto &e : index.entries) {
        if (const auto exact = info.find(e.path); exact != info.end()) {
            exact->second.is_file = true;
            exact->second.files = 1;
            continue;
        }
        for (std::size_t pos = e.path.find('/'); pos != std::string::npos;
             pos = e.path.find('/', pos + 1)) {
            if (const auto it = info.find(std::string_view{e.path}.substr(0, pos));
                it != info.end()) {
                ++it->second.files;
                break;
            }
        }
    }

    ChangeLogEntry entry;
    entry.kind = record->kind;
    entry.time = record->time;
    entry.file_count = static_cast<std::uint32_t>(sel.removed_file_count);
    entry.empty_dir_count = static_cast<std::uint32_t>(sel.removed_empty_directories);
    std::size_t listed_path_bytes = 0;
    for (const std::string_view w : minimal) {
        if (entry.targets.size() >= max_change_log_targets ||
            w.size() > max_change_log_target_bytes - listed_path_bytes) {
            break;
        }
        const auto &ti = info.at(w);
        ChangeLogTarget t;
        t.kind = ti.is_file ? ChangeLogTargetKind::file : ChangeLogTargetKind::directory;
        t.files = ti.files;
        t.path.assign(w);
        listed_path_bytes += w.size();
        entry.targets.push_back(std::move(t));
    }

    auto with_new = base;
    for (std::size_t g = 0; g < sel.generations.size(); ++g) {
        if (sel.generations[g].action != RemoveAction::drop) {
            const auto s = static_cast<std::size_t>(*sel.generations[g].new_generation);
            with_new[s].removed_files_from_here = saturating_add_u32(
                with_new[s].removed_files_from_here, sel.generations[g].removed_files);
        }
    }
    with_new.back().entries.push_back(std::move(entry));

    std::uint32_t omitted = saturating_add_u32(base_omitted, trim_addition_log(with_new.back(), 1));
    omitted = saturating_add_u32(omitted, trim_archive_logs(with_new, archive_limit, 1));

    std::uint64_t total = 0;
    for (const auto &log : with_new) {
        total += change_log_bytes(log);
    }
    if (total > archive_limit || with_new.back().entries.size() > max_change_log_entries ||
        change_log_bytes(with_new.back()) > max_change_log_addition_bytes) {
        plan.logs = std::move(base);
        plan.dropped = true;
        plan.omitted = base_omitted;
        return plan;
    }
    plan.logs = std::move(with_new);
    plan.omitted = omitted;
    return plan;
}

solid::RemovalSelection solid::plan_removal(const Index &index,
                                            std::span<const std::string> paths) {
    RemovalSelection sel;
    if (index.history) {
        const auto err = refuse_history_remove();
        add_issue(sel.issues, err.code, err.message);
        return sel;
    }
    sel.removed_files.assign(index.entries.size(), 0);
    sel.removed_dirs.assign(index.directories.size(), 0);

    if (paths.empty()) {
        add_issue(sel.issues, ErrorCode::invalid_argument, "remove requires at least one path");
        return sel;
    }

    // Looked up by path, not path by path: a front end may name every file (as solid::pick).
    std::unordered_map<std::string_view, bool> wanted; // whether something has that path
    wanted.reserve(paths.size());
    for (const auto &given : paths) {
        if (const auto want = without_slashes(given); !want.empty()) {
            wanted.emplace(want, false);
        }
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
    for (std::size_t i = 0; i < index.entries.size(); ++i) {
        sel.removed_files[i] = covered(index.entries[i].path) ? 1 : 0;
    }
    for (std::size_t i = 0; i < index.directories.size(); ++i) {
        sel.removed_dirs[i] = covered(index.directories[i]) ? 1 : 0;
    }

    std::set<std::string_view> want_set;
    std::uint64_t path_errors = 0;
    for (const auto &given : paths) {
        const auto want = without_slashes(given);
        if (want.empty()) {
            if (++path_errors <= max_listed_conflicts) {
                add_issue(sel.issues, ErrorCode::invalid_argument,
                          "an empty path selects nothing: '" + given + "'");
            }
            continue;
        }
        if (!wanted.find(want)->second) {
            if (++path_errors <= max_listed_conflicts) {
                add_issue(sel.issues, ErrorCode::invalid_argument, "not in the archive: " + given);
            }
            continue;
        }
        want_set.insert(want);
    }
    if (path_errors > max_listed_conflicts) {
        add_issue(sel.issues, ErrorCode::invalid_argument,
                  std::to_string(path_errors - max_listed_conflicts) +
                      " more paths are empty or not in the archive");
    }

    // D2: for each minimal uncovered selected path w, its parent Q (if not top-level) is a
    // candidate empty directory; combine with surviving recorded empty directories and keep only
    // leaf directories with no kept files or deeper candidate directories below them.
    std::vector<std::string> candidates;
    for (const std::string_view w : want_set) {
        bool covered_by_ancestor = false;
        for (std::size_t pos = w.find('/'); pos != std::string_view::npos;
             pos = w.find('/', pos + 1)) {
            if (want_set.contains(w.substr(0, pos))) {
                covered_by_ancestor = true;
                break;
            }
        }
        if (covered_by_ancestor) {
            continue;
        }
        const auto slash = w.rfind('/');
        if (slash != std::string_view::npos) {
            candidates.emplace_back(w.substr(0, slash));
        }
    }

    std::uint64_t kept_old_dirs = 0;
    for (std::size_t i = 0; i < index.directories.size(); ++i) {
        if (sel.removed_dirs[i] == 0) {
            candidates.push_back(index.directories[i]);
            ++kept_old_dirs;
        } else {
            ++sel.removed_empty_directories;
        }
    }

    std::vector<std::string_view> kept_file_paths;
    kept_file_paths.reserve(index.entries.size());
    for (std::size_t i = 0; i < index.entries.size(); ++i) {
        if (sel.removed_files[i] == 0) {
            kept_file_paths.emplace_back(index.entries[i].path);
            ++sel.kept_files;
            sel.kept_bytes = saturating_add(sel.kept_bytes, index.entries[i].size);
        } else {
            ++sel.removed_file_count;
            sel.removed_bytes = saturating_add(sel.removed_bytes, index.entries[i].size);
        }
    }

    sel.new_directories = solid::empty_directories(std::move(candidates), kept_file_paths);
    sel.added_empty_directories = sel.new_directories.size() - kept_old_dirs;

    const bool v2 = index.format == format_version_2;
    if (v2) {
        sel.addition_directories = plan_directories(index, sel, want_set);
    }

    // D4: format version 1 forbids an archive with neither files nor recorded empty directories;
    // version 2 has empty archives (ADR-0030 section 5).
    if (!v2 && sel.kept_files == 0 && sel.new_directories.empty()) {
        add_issue(sel.issues, ErrorCode::invalid_argument,
                  "removing those paths would leave an empty archive (format version 1 does not "
                  "allow empty archives); delete the archive file instead");
    }

    // D1: classify each old generation as copy, rebuild or drop.
    sel.generations.reserve(index.generations.size());
    for (std::uint32_t g = 0; g < index.generations.size(); ++g) {
        const auto &old_g = index.generations[g];
        RemoveGenerationPlan gp;
        gp.old_generation = g;
        gp.recipe = recipe_text(old_g.recipe);
        for (auto i = old_g.first_file; i < old_g.end_file; ++i) {
            if (sel.removed_files[i] == 0) {
                ++gp.kept_files;
                gp.kept_bytes = saturating_add(gp.kept_bytes, index.entries[i].size);
            } else {
                ++gp.removed_files;
                gp.removed_bytes = saturating_add(gp.removed_bytes, index.entries[i].size);
            }
        }
        if (gp.removed_files == 0) {
            gp.action = RemoveAction::copy;
        } else if (gp.kept_files > 0) {
            gp.action = RemoveAction::rebuild;
        } else {
            gp.action = RemoveAction::drop;
        }
        if (v2 && gp.kept_files == 0) {
            // Without files it stays for its empty directories, or when it had nothing before.
            const auto &old_dirs = index.additions[g].directories;
            if (!sel.addition_directories[g].empty()) {
                gp.action = gp.removed_files == 0 ? RemoveAction::copy : RemoveAction::rebuild;
            } else {
                gp.action = gp.removed_files == 0 && old_dirs.empty() ? RemoveAction::copy
                                                                      : RemoveAction::drop;
            }
        }
        sel.generations.push_back(std::move(gp));
    }

    // Version 2: nothing left at all is an empty archive, of generation 0 without files.
    if (v2 && std::ranges::all_of(sel.generations, [](const RemoveGenerationPlan &gp) {
            return gp.action == RemoveAction::drop;
        })) {
        sel.generations[0].action = RemoveAction::rebuild;
    }

    // Format v1 requires at least 1 generation; generation 0 may hold 0 files when recorded empty
    // directories remain. If every file across all generations was removed yet empty directories
    // remain, keep generation 0 as a 0-file generation (rebuild if it previously held files, copy
    // if it already held 0 files) and drop all later generations.
    if (!v2 && sel.kept_files == 0 && !sel.new_directories.empty() && !sel.generations.empty()) {
        if (sel.generations[0].action == RemoveAction::drop) {
            sel.generations[0].action = RemoveAction::rebuild;
        }
        for (std::size_t g = 1; g < sel.generations.size(); ++g) {
            sel.generations[g].action = RemoveAction::drop;
        }
    }

    std::uint32_t next_gen = 0;
    for (std::size_t g = 0; g < sel.generations.size(); ++g) {
        auto &gp = sel.generations[g];
        if (gp.action == RemoveAction::drop) {
            continue;
        }
        gp.new_generation = next_gen++;
        if (gp.action == RemoveAction::rebuild) {
            sel.staging_bytes = std::max(sel.staging_bytes, gp.kept_bytes);
        } else {
            const auto &old_g = index.generations[g];
            for (auto f = old_g.first_frame; f < old_g.end_frame; ++f) {
                sel.copied_frame_bytes =
                    saturating_add(sel.copied_frame_bytes, index.frames[f].stored);
            }
        }
    }

    return sel;
}

RemovePlan check_remove(const std::filesystem::path &archive, std::span<const std::string> paths,
                        const std::filesystem::path &output, std::stop_token stop,
                        const std::optional<std::string> &password) {
    RemoveOptions options;
    options.password = password;
    return check_remove(archive, paths, output, options, std::move(stop));
}

RemovePlan check_remove(const std::filesystem::path &archive, std::span<const std::string> paths,
                        const std::filesystem::path &output, const RemoveOptions &options,
                        std::stop_token stop) {
    try {
        std::vector<PlanIssue> issues;
        if (stop.stop_requested()) {
            add_issue(issues, ErrorCode::cancelled, cancelled_error().message);
            return make_public_plan({}, 0, std::move(issues));
        }
        check_output_path(issues, output);
        auto opened = solid::open_with_password(archive, options.password);
        if (!opened) {
            add_issue(issues, opened.error().code, opened.error().message);
            return make_public_plan({}, 0, std::move(issues));
        }
        const auto archive_bytes = opened->file_bytes;
        opened->file.stream.close();
        if (auto ok = solid::check_encryption_options(opened->locked != nullptr, options.password,
                                                      options.padding);
            !ok) {
            add_issue(issues, ok.error().code, ok.error().message);
        }
        if (stop.stop_requested()) {
            add_issue(issues, ErrorCode::cancelled, cancelled_error().message);
            return make_public_plan({}, archive_bytes, std::move(issues));
        }
        const auto sel = solid::plan_removal(opened->file.index, paths);
        for (const auto &i : sel.issues) {
            issues.push_back(i);
        }
        if (auto ok = check_change_log_options(opened->file.index, options.change_log); !ok) {
            add_issue(issues, ok.error().code, ok.error().message);
        }
        return make_public_plan(sel, archive_bytes, std::move(issues));
    } catch (const std::bad_alloc &) {
        RemovePlan p;
        add_issue(p.issues, ErrorCode::resource_limit, out_of_memory().message);
        return p;
    }
}

std::expected<RemoveSummary, Error> remove_from_archive(const std::filesystem::path &archive,
                                                        std::span<const std::string> paths,
                                                        const std::filesystem::path &output,
                                                        const RemoveOptions &options,
                                                        std::stop_token stop) {
    try {
        if (options.jobs && (*options.jobs < 1 || *options.jobs > solid::max_encode_jobs)) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "jobs must be between 1 and 16"});
        }
        if (!options.memory_budget &&
            (options.memory_budget_percent == 0 || options.memory_budget_percent > 100)) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "memory_budget_percent must be between 1 and 100"});
        }
        if (stop.stop_requested()) {
            return std::unexpected(cancelled_error());
        }

        std::vector<PlanIssue> issues;
        const auto first_file = options.volume_size ? volume_path(output, 1) : output;
        check_output_path(issues, first_file);
        auto source_archive = solid::open_with_password(archive, options.password);
        if (!source_archive) {
            if (!issues.empty()) {
                return std::unexpected(Error{issues.front().code, issues.front().message});
            }
            return std::unexpected(source_archive.error());
        }
        const bool encrypted = source_archive->locked != nullptr;
        auto *opened = &source_archive->file;
        const auto &before = opened->index;
        const auto input_archive_bytes = source_archive->file_bytes;
        const auto padded = [&](std::size_t g) {
            return options.padding.value_or(source_archive->padded(g));
        };
        const auto sel = solid::plan_removal(before, paths);
        for (const auto &i : sel.issues) {
            issues.push_back(i);
        }
        if (!issues.empty()) {
            return std::unexpected(Error{issues.front().code, issues.front().message});
        }

        std::error_code ec;
        const auto target = std::filesystem::absolute(first_file, ec);
        if (ec || !target.has_filename() || !target.has_parent_path()) {
            return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
        }

        // Last surviving generation determines the header's trailer_level.
        std::optional<std::size_t> last_surviving;
        for (std::size_t g = 0; g < sel.generations.size(); ++g) {
            if (sel.generations[g].action != RemoveAction::drop) {
                last_surviving = g;
            }
        }
        if (!last_surviving) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "removing those paths would leave an empty archive"});
        }

        std::vector<solid::RecoverySetting> recovery;
        for (const auto &a : before.additions) {
            const auto chosen =
                solid::choose_recovery(options.recovery, a.recovery, options.volume_size);
            if (!chosen) {
                return std::unexpected(chosen.error());
            }
            recovery.push_back(*chosen);
        }
        if (auto ok = solid::check_encryption_options(encrypted, options.password, options.padding);
            !ok) {
            return std::unexpected(ok.error());
        }
        if (options.recovery && before.format != solid::format_version_2) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "recovery data needs an archive of format version 2"});
        }
        if (auto ok = check_change_log_options(before, options.change_log); !ok) {
            return std::unexpected(ok.error());
        }
        const auto log_plan = solid::plan_change_logs(before, sel, paths, options.change_log);
        auto out = solid::ArchiveOutput::begin(target, options.volume_size, before.format);
        if (!out) {
            return std::unexpected(out.error());
        }

        if (encrypted) {
            const auto first = static_cast<std::size_t>(
                std::ranges::find_if(
                    sel.generations,
                    [](const auto &gp) { return gp.action != RemoveAction::drop; }) -
                sel.generations.begin());
            if (auto r = out->encrypt(*options.password, padded(first), recovery[first],
                                      {source_archive->locked->archive.cost()});
                !r) {
                return std::unexpected(r.error());
            }
        }

        const bool v2 = before.format == solid::format_version_2;
        solid::Index new_index;
        new_index.format = before.format;
        new_index.trailer_level = solid::trailer_level(before.generations[*last_surviving].recipe);
        if (auto r = out->append(v2 ? solid::header_v2() : solid::header(new_index.trailer_level));
            !r) {
            return std::unexpected(r.error());
        }
        solid::AdditionWriter writer{solid::sink_of(*out), new_index};
        // Version 2: a rebuilt generation's addition keeps its note, time and planned change log.
        const auto new_addition = [&](std::size_t g,
                                      std::uint32_t new_g_idx) -> std::expected<void, Error> {
            if (auto r = writer.next(stop); !r) {
                return r;
            }
            out->next_addition(padded(g), recovery[g]);
            solid::Addition a;
            a.directories = sel.addition_directories[g];
            a.added_time = before.additions[g].added_time;
            a.note = before.additions[g].note;
            a.recovery = recovery[g];
            if (new_g_idx < log_plan.logs.size()) {
                a.change_log = log_plan.logs[new_g_idx];
            }
            new_index.additions.push_back(std::move(a));
            return {};
        };

        const auto decode_threads =
            std::clamp<std::size_t>(options.jobs.value_or(std::min<unsigned>(
                                        std::max(1U, std::thread::hardware_concurrency()), 8U)),
                                    1, solid::max_encode_jobs);
        auto decode_opts = solid::decode_options(decode_threads, options.memory_budget);

        solid::ProgressReporter progress{options.on_progress};
        decode_opts.progress = &progress;
        const bool any_rebuild =
            std::ranges::any_of(sel.generations, [](const RemoveGenerationPlan &gp) {
                return gp.action == RemoveAction::rebuild && gp.kept_files > 0;
            });
        std::uint64_t total_copied_bytes = 0;
        std::uint64_t total_copied_files = 0;
        if (!any_rebuild) {
            for (const auto &gp : sel.generations) {
                if (gp.action == RemoveAction::copy) {
                    total_copied_bytes = saturating_add(total_copied_bytes, gp.kept_bytes);
                    total_copied_files += gp.kept_files;
                }
            }
            progress.begin(ProgressPhase::decoding, total_copied_bytes, total_copied_files);
        }

        const solid::VisitFile count_bytes = [&](const solid::Entry &,
                                                 std::span<const std::byte> bytes,
                                                 solid::Piece piece) -> std::expected<void, Error> {
            progress.add(bytes.size(), piece.last ? 1U : 0U);
            return {};
        };

        std::string leftover;
        const auto add_leftover = [&](const std::string &l) {
            if (!l.empty()) {
                if (!leftover.empty()) {
                    leftover += "; ";
                }
                leftover += l;
            }
        };

        std::vector<const solid::Entry *> expected_entries;
        expected_entries.reserve(static_cast<std::size_t>(sel.kept_files));
        std::vector<solid::Recipe> expected_recipes;
        expected_recipes.reserve(sel.generations.size());

        for (std::size_t g = 0; g < sel.generations.size(); ++g) {
            if (stop.stop_requested()) {
                return std::unexpected(cancelled_error());
            }
            const auto &gp = sel.generations[g];
            if (gp.action == RemoveAction::drop) {
                continue;
            }
            const auto &old_g = before.generations[g];
            const auto new_g_idx = *gp.new_generation;
            expected_recipes.push_back(old_g.recipe);

            if (gp.action == RemoveAction::copy && v2) {
                for (auto i = old_g.first_file; i < old_g.end_file; ++i) {
                    expected_entries.push_back(&before.entries[i]);
                }
                if (any_rebuild) {
                    progress.begin(ProgressPhase::decoding, gp.kept_bytes, gp.kept_files);
                }
                std::vector<solid::AdditionCopy> part;
                solid::AdditionCopy cp;
                cp.generation = static_cast<std::uint32_t>(g);
                cp.directories = sel.addition_directories[g];
                cp.recovery = recovery[g];
                cp.padded = padded(g);
                if (new_g_idx < log_plan.logs.size()) {
                    cp.override_change_log = log_plan.logs[new_g_idx];
                }
                part.push_back(std::move(cp));
                if (auto r = writer.copy(*opened, std::move(part), count_bytes, stop, decode_opts);
                    !r) {
                    return std::unexpected(r.error());
                }
                if (any_rebuild) {
                    progress.end();
                }
                continue;
            }
            if (gp.action == RemoveAction::copy) {
                solid::Generation gen = old_g;
                gen.record_offset = out->bytes_written();
                gen.first_file = static_cast<std::uint32_t>(new_index.entries.size());
                gen.end_file = gen.first_file + (old_g.end_file - old_g.first_file);
                gen.first_frame = static_cast<std::uint32_t>(new_index.frames.size());
                gen.end_frame = gen.first_frame + (old_g.end_frame - old_g.first_frame);
                solid::patch_body(gen.body, gen.record_offset, new_g_idx, gen.first_file);
                if (auto r = out->append(solid::gen_record(gen.body)); !r) {
                    return std::unexpected(r.error());
                }
                const auto data_start = out->bytes_written();
                const auto old_start = old_g.data_start();
                std::uint64_t expected_span = 0;
                for (auto f = old_g.first_frame; f < old_g.end_frame; ++f) {
                    auto frame = before.frames[f];
                    const auto rel = frame.offset - old_start;
                    const auto off = checked_add(data_start, rel);
                    if (!off) {
                        return std::unexpected(off.error());
                    }
                    frame.offset = *off;
                    frame.generation = new_g_idx;
                    const auto next_span = checked_add(expected_span, frame.stored);
                    if (!next_span) {
                        return std::unexpected(next_span.error());
                    }
                    expected_span = *next_span;
                    new_index.frames.push_back(frame);
                }
                for (auto i = old_g.first_file; i < old_g.end_file; ++i) {
                    auto e = before.entries[i];
                    e.frame = gen.first_frame + (e.frame - old_g.first_frame);
                    new_index.entries.push_back(std::move(e));
                    expected_entries.push_back(&before.entries[i]);
                }
                new_index.generations.push_back(std::move(gen));

                if (old_g.first_frame < old_g.end_frame) {
                    if (any_rebuild) {
                        progress.begin(ProgressPhase::decoding, gp.kept_bytes, gp.kept_files);
                    }
                    std::vector<char> wanted(before.frames.size(), 0);
                    std::fill(wanted.begin() + old_g.first_frame, wanted.begin() + old_g.end_frame,
                              char{1});
                    const auto first_new_frame = new_index.generations.back().first_frame;
                    const solid::VisitStored copy_stored =
                        [&](std::size_t f,
                            std::span<const std::byte> stored) -> std::expected<void, Error> {
                        const auto &frame =
                            new_index.frames[first_new_frame + (f - old_g.first_frame)];
                        if (out->bytes_written() != frame.offset || stored.size() != frame.stored) {
                            return std::unexpected(
                                Error{ErrorCode::integrity_error, "copy out of step"});
                        }
                        return out->append(stored);
                    };
                    if (auto r = solid::visit_files(*opened, count_bytes, stop, copy_stored, wanted,
                                                    decode_opts);
                        !r) {
                        return std::unexpected(r.error());
                    }
                    const auto expected_end = checked_add(data_start, expected_span);
                    if (!expected_end || out->bytes_written() != *expected_end) {
                        return std::unexpected(
                            Error{ErrorCode::integrity_error, "copy out of step"});
                    }
                    if (any_rebuild) {
                        progress.end();
                    }
                }
                continue;
            }

            // Rebuild generation (D1 / D5).
            if (gp.kept_files == 0) {
                // All files removed: only empty directories, or (version 2) nothing.
                if (v2) {
                    if (auto r = new_addition(g, new_g_idx); !r) {
                        return std::unexpected(r.error());
                    }
                }
                solid::Generation gen;
                gen.recipe = old_g.recipe;
                gen.grouping = solid::grouping_by_bytes(gen.recipe.plan, {});
                gen.record_offset = out->bytes_written();
                gen.first_file = static_cast<std::uint32_t>(new_index.entries.size());
                gen.end_file = gen.first_file;
                gen.first_frame = static_cast<std::uint32_t>(new_index.frames.size());
                gen.end_frame = gen.first_frame;
                if (!v2) { // always generation 0
                    gen.body = solid::gen_body(gen.recipe, gen.grouping, gen.record_offset, 0, 0);
                    if (auto r = out->append(solid::gen_record(gen.body)); !r) {
                        return std::unexpected(r.error());
                    }
                }
                new_index.generations.push_back(std::move(gen));
                continue;
            }

            // Stage only this generation's kept files into a private directory next to `target`.
            solid::Pick gen_pick;
            gen_pick.files.assign(before.entries.size(), 0);
            gen_pick.directories.assign(before.directories.size(), 0);
            gen_pick.frames.assign(before.frames.size(), 0);
            std::map<std::string_view, const solid::Entry *> gen_kept_map;
            std::size_t gen_kept_count = 0;
            for (auto i = old_g.first_file; i < old_g.end_file; ++i) {
                if (sel.removed_files[i] == 0) {
                    gen_pick.files[i] = 1;
                    const auto &e = before.entries[i];
                    std::fill_n(gen_pick.frames.begin() + e.frame, e.frames, char{1});
                    gen_kept_map.emplace(e.path, &e);
                    expected_entries.push_back(&e);
                    ++gen_kept_count;
                }
            }

            // The generation from its files, which `files` lists as they are in the archive.
            const auto pack_gen = [&](const std::vector<internal::InputEntry> &files,
                                      solid::PackSource &source) -> std::expected<void, Error> {
                if (files.size() != gen_kept_count) {
                    return std::unexpected(Error{
                        ErrorCode::integrity_error,
                        "remove: staged files differ from the archive's kept entries (count)"});
                }

                PackOptions gen_pack;
                gen_pack.recipe = solid::recipe_text(old_g.recipe);
                gen_pack.jobs = options.jobs;
                gen_pack.memory_budget = options.memory_budget;
                gen_pack.memory_budget_percent = options.memory_budget_percent;
                if (v2) {
                    gen_pack.format = solid::format_version_2;
                    gen_pack.front_tables = !before.additions[g].table_bytes.empty();
                    gen_pack.added_time = before.additions[g].added_time;
                    gen_pack.note = before.additions[g].note;
                }

                auto store_flags = solid::probe_if_needed(source, old_g.recipe, gen_pack, stop);
                if (!store_flags) {
                    return std::unexpected(store_flags.error());
                }

                if (v2) {
                    if (auto r = new_addition(g, new_g_idx); !r) {
                        return r;
                    }
                }
                solid::Generation gen;
                gen.recipe = old_g.recipe;
                gen.grouping = solid::grouping_of(gen.recipe, files, *store_flags);
                gen.first_file = static_cast<std::uint32_t>(new_index.entries.size());
                gen.end_file = gen.first_file + static_cast<std::uint32_t>(files.size());
                new_index.generations.push_back(std::move(gen));
                const auto &active = new_index.generations.back();

                for (std::size_t i = 0; i < files.size(); ++i) {
                    const auto &f = files[i];
                    const auto it = gen_kept_map.find(f.path);
                    if (it == gen_kept_map.end() || it->second->size != f.size) {
                        return std::unexpected(Error{ErrorCode::integrity_error,
                                                     "remove: staged file differs: " + f.path});
                    }
                    solid::Entry e;
                    e.path = f.path;
                    e.size = f.size;
                    e.modified = it->second->modified; // exact recorded archive mtime
                    e.group = (!store_flags->empty() && (*store_flags)[i] != 0)
                                  ? solid::store_group
                                  : active.grouping.of(active.recipe.plan.rule, f.path, f.size);
                    new_index.entries.push_back(std::move(e));
                }

                auto jobs =
                    solid::write_generation(*out, new_index, source, gen_pack, progress, stop);
                if (!jobs) {
                    return std::unexpected(jobs.error());
                }
                return {};
            };

            if (encrypted) { // no plain files on the disk (ADR-0034 section 10)
                auto scratch = out->scratch();
                if (!scratch) {
                    return std::unexpected(scratch.error());
                }
                progress.begin(ProgressPhase::decoding, gp.kept_bytes, gp.kept_files);
                auto files = solid::SealedFiles::copy(*opened, gen_pick.files, std::move(*scratch),
                                                      decode_opts, &progress, stop);
                if (!files) {
                    return std::unexpected(files.error());
                }
                progress.end();
                progress.begin(ProgressPhase::preparing, 0);
                if (auto r = pack_gen(files->files(), *files); !r) {
                    return std::unexpected(r.error());
                }
                continue;
            }

            auto staging_dir = extraction::staging_for(target);
            if (!staging_dir) {
                return std::unexpected(staging_dir.error());
            }
            extraction::Staging staging{std::move(*staging_dir), stop, /*nested=*/true};

            const auto rebuild_gen = [&]() -> std::expected<void, Error> {
                ExtractOptions ext_opts;
                ext_opts.decode_jobs = decode_threads;
                ext_opts.write_jobs = decode_threads;
                ext_opts.memory_budget = options.memory_budget;
                ExtractSummary extracted;
                if (auto r = extraction::stage(staging, *opened, gen_pick, ext_opts, extracted,
                                               progress, gp.kept_bytes, stop);
                    !r) {
                    return r;
                }
                if (auto r = staging.check(decode_threads, nullptr, /*contents=*/true); !r) {
                    return r;
                }
                const auto name = staging.staging_name();
                if (!name) {
                    return std::unexpected(
                        Error{ErrorCode::integrity_error, "staging directory has no name"});
                }
                const auto tree = target.parent_path() /
                                  std::filesystem::path{std::u8string{name->begin(), name->end()}} /
                                  std::filesystem::path{extraction::Staging::nested_name};

                progress.begin(ProgressPhase::preparing, 0);
                auto listing = solid::list_input(std::span{&tree, 1}, &out->identity(),
                                                 max_archive_files, stop);
                if (!listing) {
                    return std::unexpected(listing.error());
                }
                solid::TreeFiles source{listing->trees, listing->files, listing->owner};
                return pack_gen(listing->files, source);
            };

            auto rebuilt = rebuild_gen();
            const auto gen_leftover = staging.rollback();
            if (!rebuilt) {
                auto err = rebuilt.error();
                if (!gen_leftover.empty()) {
                    err.message += "; " + gen_leftover;
                }
                return std::unexpected(std::move(err));
            }
            add_leftover(gen_leftover);
        }

        if (!any_rebuild) {
            progress.end();
        }

        new_index.directories = sel.new_directories;
        if (auto ok = solid::check_index_limits(new_index); !ok) {
            return std::unexpected(ok.error());
        }
        if (auto ok = solid::check_paths(new_index); !ok) {
            return std::unexpected(
                Error{ErrorCode::integrity_error,
                      "remove: the rebuilt archive's paths clash: " + ok.error().message});
        }

        // Before publication: verify the re-read index matches the exact kept files, sizes, CRCs,
        // modification times, empty directories and recipes (ADR-0021 §1 item 4).
        const auto before_commit = [&](const solid::Index &reread) -> std::expected<void, Error> {
            const auto differs = [](std::string_view what) {
                return std::unexpected(
                    Error{ErrorCode::integrity_error,
                          "remove: the new archive differs from the expected result: " +
                              std::string{what}});
            };
            if (reread.entries.size() != expected_entries.size() ||
                reread.directories != sel.new_directories ||
                reread.generations.size() != expected_recipes.size()) {
                return differs("file count, generation count or empty directories");
            }
            for (std::size_t i = 0; i < expected_recipes.size(); ++i) {
                if (reread.generations[i].recipe != expected_recipes[i]) {
                    return differs("generation recipe");
                }
            }
            for (std::size_t i = 0; i < expected_entries.size(); ++i) {
                const auto &got = reread.entries[i];
                const auto &want = *expected_entries[i];
                if (got.path != want.path || got.size != want.size || got.crc != want.crc ||
                    got.modified != want.modified) {
                    return differs(got.path);
                }
            }
            return {};
        };

        const auto archive_bytes =
            solid::finish_archive(*out, new_index, before_commit, progress, stop);
        if (!archive_bytes) {
            return std::unexpected(archive_bytes.error());
        }

        RemoveSummary summary;
        summary.generations = sel.generations;
        summary.removed_files = sel.removed_file_count;
        summary.removed_bytes = sel.removed_bytes;
        summary.removed_empty_directories = sel.removed_empty_directories;
        summary.added_empty_directories = sel.added_empty_directories;
        summary.files = new_index.entries.size();
        summary.empty_directories = new_index.directories.size();
        summary.frames = new_index.frames.size();
        summary.archive_bytes = *archive_bytes;
        summary.volumes = out->volumes();
        summary.input_archive_bytes = input_archive_bytes;
        summary.leftover = std::move(leftover);
        summary.change_log_dropped = log_plan.dropped;
        summary.change_log_omitted = log_plan.omitted;
        return summary;
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}

} // namespace seedarc::experimental
