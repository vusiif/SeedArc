// SPDX-License-Identifier: GPL-3.0-or-later
// check_erase and erase_from_archive (ADR-0035 §6.2, H2):
// Permanently erase matching paths across all snapshots of a history archive:
//   LiveFiles_new(k) = { (p, v) in LiveFiles_old(k) | p not in M }
//   LiveEmptyDirs_new(k) = (LiveEmptyDirs_old(k) \ M) U deepest newly emptied non-M ancestors
// Compacts no-op generations and reports old->new --at generation mapping, re-homes/materializes
// surviving H3 references before dropping erased data, copies untouched generation frames verbatim,
// detects and lists all surviving identical-content paths (H3 refs, intra-gen aliases, and
// independent byte-identical copies), and reports retained non-empty generation notes.

#include "codec/crypto.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/addition_writer.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/encode.hpp"
#include "solid/encryption.hpp"
#include "solid/history.hpp"
#include "solid/input_source.hpp"
#include "solid/inspect.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/recipe.hpp"
#include "solid/recovery.hpp"
#include "solid/sealed_files.hpp"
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
#include <unordered_set>
#include <utility>
#include <vector>

namespace seedarc::experimental {
namespace {
using solid::CrossRef;
using solid::Entry;
using solid::Index;

struct PhysKey {
    std::uint32_t gen = 0;
    std::uint32_t frame = 0;
    std::uint64_t frame_offset = 0;
    std::uint64_t size = 0;
    bool operator==(const PhysKey &) const = default;
    auto operator<=>(const PhysKey &) const = default;
};

struct NewLoc {
    std::uint32_t gen = 0;
    std::uint32_t entry_idx = 0;
    std::uint64_t size = 0;
    std::uint32_t crc = 0;
};

struct TargetFileState {
    std::uint64_t size = 0;
    std::int64_t modified = 0;
    std::uint32_t crc = 0;
    std::uint32_t src_global_entry = 0;
    PhysKey src_phys;
    bool operator==(const TargetFileState &o) const noexcept {
        return size == o.size && modified == o.modified && crc == o.crc && src_phys == o.src_phys;
    }
};

struct RebuildItem {
    std::string path;
    std::int64_t modified = 0;
    std::uint32_t src_global_entry = 0;
    PhysKey src_phys;
};

struct GenDeltaPlan {
    std::uint32_t old_g = 0;
    std::optional<std::uint32_t> new_g;
    RemoveAction action = RemoveAction::copy;
    std::vector<RebuildItem> stored_items; // when action == rebuild (sorted by path)
    std::vector<std::string> directories;  // D_new
    std::vector<std::string> deleted_files;
    std::vector<std::string> deleted_dirs;
    std::vector<CrossRef> refs; // filled with placeholder targets during plan, resolved in build
    // Surviving refs before target resolution: (path, modified, size, crc, src_global, src_phys).
    struct PendingRef {
        std::string path;
        std::int64_t modified = 0;
        std::uint64_t size = 0;
        std::uint32_t crc = 0;
        std::uint32_t src_global_entry = 0;
        PhysKey src_phys;
    };
    std::vector<PendingRef> pending_refs;
    std::uint64_t kept_stored = 0;
    std::uint64_t erased_stored = 0;
    std::uint64_t materialized = 0;
    bool has_note = false;
};

struct InternalErasePlan {
    std::vector<PlanIssue> issues;
    std::vector<GenDeltaPlan> gen_plans; // per old gen k
    std::uint64_t erased_stored_files = 0;
    std::uint64_t erased_refs = 0;
    std::uint64_t kept_stored_files = 0;
    std::vector<std::string> same_content_survivors;
    std::vector<std::uint32_t> retained_note_generations;
    std::uint64_t input_archive_bytes = 0;
};

std::uint64_t saturating_add(std::uint64_t a, std::uint64_t b) noexcept {
    return b > std::numeric_limits<std::uint64_t>::max() - a
               ? std::numeric_limits<std::uint64_t>::max()
               : a + b;
}

std::string_view without_slashes(std::string_view p) noexcept {
    while (p.ends_with('/')) {
        p.remove_suffix(1);
    }
    return p;
}

class PathMatcher {
  public:
    explicit PathMatcher(std::span<const std::string> paths) {
        wanted_.reserve(paths.size());
        for (const auto &given : paths) {
            if (const auto w = without_slashes(given); !w.empty()) {
                wanted_.emplace(w, false);
            }
        }
    }

    bool match_and_mark(std::string_view p) {
        bool hit = false;
        for (std::size_t end = 0; end != std::string_view::npos;) {
            end = p.find('/', end + 1);
            if (const auto it = wanted_.find(p.substr(0, end)); it != wanted_.end()) {
                it->second = hit = true;
            }
        }
        return hit;
    }

    [[nodiscard]] bool matches(std::string_view p) const {
        for (std::size_t end = 0; end != std::string_view::npos;) {
            end = p.find('/', end + 1);
            if (wanted_.contains(p.substr(0, end))) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::optional<std::string_view> deepest_non_m_ancestor(std::string_view p) const {
        for (std::size_t slash = p.rfind('/'); slash != std::string_view::npos;
             slash = slash == 0 ? std::string_view::npos : p.rfind('/', slash - 1)) {
            const auto anc = p.substr(0, slash);
            if (!matches(anc)) {
                return anc;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] bool was_matched(std::string_view trimmed) const {
        const auto it = wanted_.find(trimmed);
        return it != wanted_.end() && it->second;
    }

  private:
    std::unordered_map<std::string_view, bool> wanted_;
};

// Incremental erase state machine: advances S_new(g) = (LiveFiles_old(g) \ M, LiveEmptyDirs_new(g))
// one generation at a time in O(N_live) memory instead of storing all G full snapshots.
// Tracks exact deltas since the last checkpoint (`prev_kept`) so no-op generation detection,
// per-generation diffs, and pre-commit verification operate strictly incrementally.
class IncrementalEraseState {
  public:
    std::map<std::string_view, TargetFileState> new_files;
    std::set<std::string, std::less<>> live_new_dirs;
    std::map<std::string_view, std::optional<TargetFileState>> file_before;
    std::map<std::string, bool, std::less<>> dir_before;

    struct AdvanceStats {
        std::uint64_t kept_stored = 0;
        std::uint64_t erased_stored = 0;
        std::uint64_t erased_refs = 0;
        std::set<std::string_view> orig_stored_paths;
        std::vector<RebuildItem> orig_stored_kept;
    };

    AdvanceStats advance(const Index &before, std::uint32_t g, PathMatcher &matcher, bool mark_hits,
                         std::map<PhysKey, std::uint32_t> *erased_phys_global,
                         std::map<PhysKey, std::set<std::string_view>> *surviving_paths_by_phys,
                         std::map<PhysKey, std::uint32_t> *surviving_phys_global) {
        AdvanceStats stats;
        const auto &old_gen = before.generations[g];
        const auto &old_add = before.additions[g];
        std::set<std::string, std::less<>> dirty_dirs;

        const auto in_m = [&](std::string_view p) {
            return mark_hits ? matcher.match_and_mark(p) : matcher.matches(p);
        };
        const auto mark_ancestors_dirty = [&](std::string_view p, bool include_self) {
            if (include_self) {
                dirty_dirs.emplace(p);
            }
            for (std::size_t slash = p.rfind('/'); slash != std::string_view::npos;
                 slash = slash == 0 ? std::string_view::npos : p.rfind('/', slash - 1)) {
                dirty_dirs.emplace(p.substr(0, slash));
            }
        };
        const auto add_cand = [&](std::string_view d) {
            auto it = cand_refcount_.find(d);
            if (it == cand_refcount_.end()) {
                cand_refcount_.emplace(std::string{d}, 1U);
                mark_ancestors_dirty(d, true);
            } else {
                ++it->second;
            }
        };
        const auto sub_cand = [&](std::string_view d) {
            if (const auto it = cand_refcount_.find(d); it != cand_refcount_.end()) {
                if (--it->second == 0) {
                    cand_refcount_.erase(it);
                    mark_ancestors_dirty(d, true);
                }
            }
        };
        const auto clear_old_ancestor_dirs = [&](std::string_view p) {
            for (std::size_t slash = p.rfind('/'); slash != std::string_view::npos;
                 slash = slash == 0 ? std::string_view::npos : p.rfind('/', slash - 1)) {
                const auto anc = p.substr(0, slash);
                if (old_dirs_.erase(anc) > 0) {
                    if (matcher.matches(anc)) {
                        if (const auto non_m = matcher.deepest_non_m_ancestor(anc)) {
                            sub_cand(*non_m);
                        }
                    } else {
                        sub_cand(anc);
                    }
                    return;
                }
            }
        };
        const auto record_file_before = [&](std::string_view p) {
            if (!file_before.contains(p)) {
                const auto it = new_files.find(p);
                file_before.emplace(p, it == new_files.end() ? std::nullopt
                                                             : std::optional{it->second});
            }
        };

        // 1. Deleted files & deleted empty directories.
        for (const auto &p : old_add.deleted_files) {
            if (matcher.matches(p)) {
                if (old_erased_files_.erase(p) > 0) {
                    if (const auto non_m = matcher.deepest_non_m_ancestor(p)) {
                        sub_cand(*non_m);
                    }
                }
            } else {
                record_file_before(p);
                if (new_files.erase(p) > 0) {
                    mark_ancestors_dirty(p, false);
                }
            }
        }
        for (const auto &d : old_add.deleted_dirs) {
            if (old_dirs_.erase(d) > 0) {
                if (matcher.matches(d)) {
                    if (const auto non_m = matcher.deepest_non_m_ancestor(d)) {
                        sub_cand(*non_m);
                    }
                } else {
                    sub_cand(d);
                }
            }
        }

        // 2. Stored files F_g.
        for (auto i = old_gen.first_file; i < old_gen.end_file; ++i) {
            const auto &oe = before.entries[i];
            const PhysKey pk{g, oe.frame, oe.frame_offset, oe.size};
            clear_old_ancestor_dirs(oe.path);
            if (in_m(oe.path)) {
                ++stats.erased_stored;
                if (erased_phys_global != nullptr) {
                    erased_phys_global->try_emplace(pk, i);
                }
                if (old_erased_files_.insert(oe.path).second) {
                    if (const auto non_m = matcher.deepest_non_m_ancestor(oe.path)) {
                        add_cand(*non_m);
                    }
                }
            } else {
                ++stats.kept_stored;
                stats.orig_stored_paths.insert(oe.path);
                stats.orig_stored_kept.push_back(RebuildItem{oe.path, oe.modified, i, pk});
                if (surviving_paths_by_phys != nullptr) {
                    (*surviving_paths_by_phys)[pk].emplace(oe.path);
                }
                if (surviving_phys_global != nullptr) {
                    surviving_phys_global->try_emplace(pk, i);
                }
                record_file_before(oe.path);
                const TargetFileState st{oe.size, oe.modified, oe.crc, i, pk};
                const auto [_, inserted] = new_files.insert_or_assign(oe.path, st);
                if (inserted) {
                    mark_ancestors_dirty(oe.path, false);
                }
            }
        }

        // 3. Cross-generation references R_g.
        for (const auto &r : old_add.refs) {
            const auto t_global = before.generations[r.target_gen].first_file + r.target_entry;
            const auto &te = before.entries[t_global];
            const PhysKey pk{r.target_gen, te.frame, te.frame_offset, te.size};
            clear_old_ancestor_dirs(r.path);
            if (in_m(r.path)) {
                ++stats.erased_refs;
                if (erased_phys_global != nullptr) {
                    erased_phys_global->try_emplace(pk, t_global);
                }
                if (old_erased_files_.insert(r.path).second) {
                    if (const auto non_m = matcher.deepest_non_m_ancestor(r.path)) {
                        add_cand(*non_m);
                    }
                }
            } else {
                if (surviving_paths_by_phys != nullptr) {
                    (*surviving_paths_by_phys)[pk].emplace(r.path);
                }
                if (surviving_phys_global != nullptr) {
                    surviving_phys_global->try_emplace(pk, t_global);
                }
                record_file_before(r.path);
                const TargetFileState st{r.size, r.modified, r.crc, t_global, pk};
                const auto [_, inserted] = new_files.insert_or_assign(r.path, st);
                if (inserted) {
                    mark_ancestors_dirty(r.path, false);
                }
            }
        }

        // 4. Added empty directories D_g.
        for (const auto &d : old_add.directories) {
            clear_old_ancestor_dirs(d);
            old_dirs_.insert(d);
            if (in_m(d)) {
                if (const auto non_m = matcher.deepest_non_m_ancestor(d)) {
                    add_cand(*non_m);
                }
            } else {
                add_cand(d);
            }
        }

        // 5. Recompute membership in `live_new_dirs` ONLY for affected candidate directories.
        for (const auto &d : dirty_dirs) {
            const bool should_exist = cand_refcount_.contains(d) && !has_below(new_files, d) &&
                                      !has_below(cand_refcount_, d);
            const bool existed = live_new_dirs.contains(d);
            if (should_exist != existed) {
                if (!dir_before.contains(d)) {
                    dir_before.emplace(d, existed);
                }
                if (should_exist) {
                    live_new_dirs.insert(d);
                } else {
                    live_new_dirs.erase(d);
                }
            }
        }
        return stats;
    }

    [[nodiscard]] bool unchanged_since_checkpoint() const {
        for (const auto &[p, before_opt] : file_before) {
            const auto it = new_files.find(p);
            const bool now_exists = it != new_files.end();
            if (now_exists != before_opt.has_value()) {
                return false;
            }
            if (now_exists && !(it->second == *before_opt)) {
                return false;
            }
        }
        for (const auto &[d, before_existed] : dir_before) {
            if (live_new_dirs.contains(d) != before_existed) {
                return false;
            }
        }
        return true;
    }

    void clear_checkpoint() {
        file_before.clear();
        dir_before.clear();
    }

  private:
    template <class Map> bool has_below(const Map &m, std::string_view dir) const {
        prefix_buf_.clear();
        prefix_buf_.reserve(dir.size() + 1);
        prefix_buf_.append(dir);
        prefix_buf_.push_back('/');
        const auto it = m.lower_bound(std::string_view{prefix_buf_});
        return it != m.end() && std::string_view{it->first}.starts_with(prefix_buf_);
    }

    std::set<std::string_view> old_dirs_;
    std::unordered_set<std::string_view> old_erased_files_;
    std::map<std::string, std::uint32_t, std::less<>> cand_refcount_;
    mutable std::string prefix_buf_;
};

void add_issue(std::vector<PlanIssue> &issues, ErrorCode code, std::string msg) {
    issues.push_back(PlanIssue{code, std::move(msg), std::nullopt});
}

void check_output_path(std::vector<PlanIssue> &issues, const std::filesystem::path &output) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(output, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        add_issue(issues, ErrorCode::invalid_argument, "invalid output path");
        return;
    }
    const auto st = std::filesystem::symlink_status(target, ec);
    if (!ec && st.type() != std::filesystem::file_type::not_found) {
        add_issue(issues, ErrorCode::output_conflict, "the output already exists");
        return;
    }
    if (!std::filesystem::is_directory(target.parent_path(), ec)) {
        add_issue(issues, ErrorCode::invalid_argument, "the output's folder does not exist");
    }
}

// Builds the complete erase plan incrementally (O(N_live) memory, never holding all G full
// snapshots simultaneously) and performs bounded-memory byte-for-byte identical-content survivor
// detection.
InternalErasePlan build_erase_plan(solid::ArchiveFile &archive, std::span<const std::string> paths,
                                   std::uint64_t input_archive_bytes, const std::stop_token &stop) {
    InternalErasePlan plan;
    plan.input_archive_bytes = input_archive_bytes;
    const auto &before = archive.index;

    if (!before.history || before.format != solid::format_version_2) {
        add_issue(plan.issues, ErrorCode::unsupported_feature,
                  "erase applies only to format version 2 history archives (use seedarc remove "
                  "for non-history archives)");
        return plan;
    }
    if (paths.empty()) {
        add_issue(plan.issues, ErrorCode::invalid_argument, "erase requires at least one path");
        return plan;
    }

    PathMatcher matcher{paths};
    const auto G = static_cast<std::uint32_t>(before.generations.size());
    plan.gen_plans.resize(G);

    // Track erased vs surviving physical entries and surviving paths for same-content warning.
    std::map<PhysKey, std::uint32_t> erased_phys_global;
    std::map<PhysKey, std::set<std::string_view>> surviving_paths_by_phys;
    std::map<PhysKey, std::uint32_t> surviving_phys_global;

    // Single incremental pass over g = 0 .. G - 1: advance S_new(g), compact no-op generations,
    // and compute exact copy/rebuild + materialization + delta lists using only the current live
    // state and changes since `prev_kept`.
    IncrementalEraseState state;
    std::set<PhysKey> available_phys; // physical contents already stored in earlier kept gens
    bool has_prev_kept = false;
    std::uint32_t next_new_g = 0;

    for (std::uint32_t g = 0; g < G; ++g) {
        if (stop.stop_requested()) {
            add_issue(plan.issues, ErrorCode::cancelled, "erase cancelled");
            return plan;
        }
        auto stats = state.advance(before, g, matcher, /*mark_hits=*/true, &erased_phys_global,
                                   &surviving_paths_by_phys, &surviving_phys_global);
        plan.erased_stored_files += stats.erased_stored;
        plan.erased_refs += stats.erased_refs;

        auto &gp = plan.gen_plans[g];
        gp.old_g = g;
        gp.has_note = !before.additions[g].note.empty();
        gp.erased_stored = stats.erased_stored;
        gp.kept_stored = stats.kept_stored;

        if (has_prev_kept && state.unchanged_since_checkpoint()) {
            gp.action = RemoveAction::drop;
            continue;
        }

        const std::uint32_t new_g = next_new_g++;
        gp.new_g = new_g;
        if (gp.has_note) {
            plan.retained_note_generations.push_back(new_g);
        }

        std::vector<RebuildItem> extra_materialized;
        if (!has_prev_kept) {
            // Generation 0: every surviving file in `new_files` is either originally stored in g=0
            // (already in orig_stored_kept) or would be materialized; every surviving empty dir is
            // in D_0.
            for (const auto &[p, tf] : state.new_files) {
                if (stats.orig_stored_paths.contains(p)) {
                    continue;
                }
                if (available_phys.contains(tf.src_phys)) {
                    gp.pending_refs.push_back(
                        GenDeltaPlan::PendingRef{std::string{p}, tf.modified, tf.size, tf.crc,
                                                 tf.src_global_entry, tf.src_phys});
                } else {
                    extra_materialized.push_back(
                        RebuildItem{std::string{p}, tf.modified, tf.src_global_entry, tf.src_phys});
                    ++gp.materialized;
                }
            }
            gp.directories.assign(state.live_new_dirs.begin(), state.live_new_dirs.end());
        } else {
            // Incremental diff against `prev_kept` using ONLY `file_before` & `dir_before`.
            for (const auto &[p, before_opt] : state.file_before) {
                const auto cur_it = state.new_files.find(p);
                if (cur_it == state.new_files.end()) {
                    if (before_opt.has_value()) {
                        gp.deleted_files.emplace_back(p);
                    }
                    continue;
                }
                if (before_opt.has_value() && *before_opt == cur_it->second) {
                    continue; // unchanged since prev_kept
                }
                if (stats.orig_stored_paths.contains(p)) {
                    continue; // already in orig_stored_kept
                }
                const auto &tf = cur_it->second;
                if (available_phys.contains(tf.src_phys)) {
                    gp.pending_refs.push_back(
                        GenDeltaPlan::PendingRef{std::string{p}, tf.modified, tf.size, tf.crc,
                                                 tf.src_global_entry, tf.src_phys});
                } else {
                    extra_materialized.push_back(
                        RebuildItem{std::string{p}, tf.modified, tf.src_global_entry, tf.src_phys});
                    ++gp.materialized;
                }
            }
            for (const auto &[d, before_existed] : state.dir_before) {
                if (!before_existed && state.live_new_dirs.contains(d)) {
                    gp.directories.push_back(d);
                }
            }
        }
        std::ranges::sort(gp.deleted_files);
        std::ranges::sort(gp.directories);

        // Decide copy vs rebuild.
        const auto &old_gen = before.generations[g];
        if (gp.erased_stored == 0 && extra_materialized.empty()) {
            gp.action = RemoveAction::copy;
            for (const auto &it : stats.orig_stored_kept) {
                available_phys.insert(it.src_phys);
            }
            plan.kept_stored_files += stats.orig_stored_kept.size();
        } else {
            gp.action = RemoveAction::rebuild;
            gp.stored_items = std::move(stats.orig_stored_kept);
            gp.stored_items.insert(gp.stored_items.end(),
                                   std::make_move_iterator(extra_materialized.begin()),
                                   std::make_move_iterator(extra_materialized.end()));
            std::ranges::sort(gp.stored_items, {}, &RebuildItem::path);
            for (const auto &it : gp.stored_items) {
                available_phys.insert(it.src_phys);
            }
            plan.kept_stored_files += gp.stored_items.size();
        }

        // Compute DelD_new: previously live empty dirs that disappeared and have NO child in
        // Put_new U D_new.
        if (has_prev_kept) {
            std::vector<std::string_view> put_paths;
            if (gp.action == RemoveAction::copy) {
                for (auto i = old_gen.first_file; i < old_gen.end_file; ++i) {
                    put_paths.emplace_back(before.entries[i].path);
                }
            } else {
                for (const auto &it : gp.stored_items) {
                    put_paths.emplace_back(it.path);
                }
            }
            for (const auto &pr : gp.pending_refs) {
                put_paths.emplace_back(pr.path);
            }
            for (const auto &d : gp.directories) {
                put_paths.emplace_back(d);
            }
            std::ranges::sort(put_paths);
            for (const auto &[old_d, before_existed] : state.dir_before) {
                if (!before_existed || state.live_new_dirs.contains(old_d)) {
                    continue;
                }
                const std::string prefix = old_d + "/";
                const auto it = std::ranges::lower_bound(put_paths, prefix);
                if (it == put_paths.end() || !it->starts_with(prefix)) {
                    gp.deleted_dirs.push_back(old_d);
                }
            }
            std::ranges::sort(gp.deleted_dirs);
        }

        state.clear_checkpoint();
        has_prev_kept = true;
    }

    // Validate every requested path matched at least one entry/dir in the archive.
    std::uint64_t path_errors = 0;
    for (const auto &given : paths) {
        const auto w = without_slashes(given);
        if (w.empty()) {
            if (++path_errors <= max_listed_conflicts) {
                add_issue(plan.issues, ErrorCode::invalid_argument,
                          "an empty path selects nothing: '" + given + "'");
            }
            continue;
        }
        if (!matcher.was_matched(w)) {
            if (++path_errors <= max_listed_conflicts) {
                add_issue(plan.issues, ErrorCode::invalid_argument, "not in the archive: " + given);
            }
        }
    }
    if (!plan.issues.empty()) {
        return plan;
    }

    // Step 3: Detect all surviving paths holding byte-identical content to any erased file
    // (ADR-0035 §6.2 #3a: H3 refs, intra-gen aliases, AND independent copies via (size, crc) +
    // bounded-memory literal byte-for-byte comparison).
    std::set<std::string> survivor_set;
    std::map<std::pair<std::uint64_t, std::uint32_t>, std::vector<std::uint32_t>>
        erased_by_size_crc;
    for (const auto &[pk, ge] : erased_phys_global) {
        if (const auto sit = surviving_paths_by_phys.find(pk);
            sit != surviving_paths_by_phys.end()) {
            for (const auto sv : sit->second) {
                survivor_set.emplace(sv);
            }
        }
        const auto &e = before.entries[ge];
        erased_by_size_crc[{e.size, e.crc}].push_back(ge);
    }

    std::vector<PhysKey> query_pks;
    std::vector<solid::ByteMatchQuery> queries;
    for (const auto &[pk, ge] : surviving_phys_global) {
        if (erased_phys_global.contains(pk)) {
            continue; // already reported above
        }
        const auto &e = before.entries[ge];
        const auto eit = erased_by_size_crc.find({e.size, e.crc});
        if (eit == erased_by_size_crc.end()) {
            continue;
        }
        if (e.size == 0) {
            for (const auto sv : surviving_paths_by_phys[pk]) {
                survivor_set.emplace(sv);
            }
            continue;
        }
        query_pks.push_back(pk);
        queries.push_back(solid::ByteMatchQuery{ge, eit->second});
    }
    if (!queries.empty()) {
        const auto matched = solid::match_archive_entries_batch(archive, queries, stop);
        if (!matched) {
            add_issue(plan.issues, matched.error().code, matched.error().message);
            return plan;
        }
        for (std::size_t qi = 0; qi < queries.size(); ++qi) {
            if ((*matched)[qi]) {
                for (const auto sv : surviving_paths_by_phys[query_pks[qi]]) {
                    survivor_set.emplace(sv);
                }
            }
        }
    }
    plan.same_content_survivors.assign(survivor_set.begin(), survivor_set.end());
    return plan;
}

ErasePlan to_public_plan(const Index *index, const InternalErasePlan &ip) {
    ErasePlan out;
    out.issues = ip.issues;
    out.input_archive_bytes = ip.input_archive_bytes;
    if (!out.issues.empty() || index == nullptr) {
        return out;
    }
    out.erased_stored_files = ip.erased_stored_files;
    out.erased_refs = ip.erased_refs;
    out.kept_stored_files = ip.kept_stored_files;
    out.same_content_survivors = ip.same_content_survivors;
    out.retained_note_generations = ip.retained_note_generations;
    out.generations.reserve(ip.gen_plans.size());
    for (const auto &gp : ip.gen_plans) {
        EraseGenerationPlan eg;
        eg.old_generation = gp.old_g;
        eg.new_generation = gp.new_g;
        eg.action = gp.action;
        eg.kept_stored_files = gp.kept_stored;
        eg.erased_stored_files = gp.erased_stored;
        eg.materialized_files = gp.materialized;
        eg.has_note = gp.has_note;
        eg.recipe = solid::recipe_text(index->generations[gp.old_g].recipe);
        out.generations.push_back(std::move(eg));
    }
    return out;
}

std::expected<void, Error>
pack_erase_rebuilt_gen(solid::ArchiveFile &src, bool encrypted, const std::filesystem::path &target,
                       solid::ArchiveOutput &out, Index &new_index, const solid::Recipe &recipe,
                       const std::vector<RebuildItem> &items, const PackOptions &gen_pack,
                       std::size_t decode_threads, solid::ProgressReporter &progress,
                       std::string &leftover, std::stop_token stop) {
    const auto add_leftover = [&](const std::string &l) {
        if (!l.empty()) {
            if (!leftover.empty()) {
                leftover += "; ";
            }
            leftover += l;
        }
    };
    if (items.empty()) {
        solid::Generation gen;
        gen.recipe = recipe;
        gen.grouping = solid::grouping_by_bytes(gen.recipe.plan, {});
        gen.record_offset = out.bytes_written();
        gen.first_file = static_cast<std::uint32_t>(new_index.entries.size());
        gen.end_file = gen.first_file;
        gen.first_frame = static_cast<std::uint32_t>(new_index.frames.size());
        gen.end_frame = gen.first_frame;
        new_index.generations.push_back(std::move(gen));
        return {};
    }

    solid::ArchiveFile temp;
    temp.other = solid::reader_of(src);
    temp.size = src.size;
    temp.index.format = src.index.format;
    temp.index.history = false;
    temp.index.generations = src.index.generations;
    temp.index.frames = src.index.frames;
    temp.index.facts = src.index.facts;
    temp.index.additions = src.index.additions;
    temp.index.trailer_level = src.index.trailer_level;
    temp.index.entries.reserve(items.size());

    std::map<std::string_view, const RebuildItem *> item_by_path;
    std::uint64_t total_bytes = 0;
    for (const auto &it : items) {
        Entry e = src.index.entries[it.src_global_entry];
        e.path = it.path;
        e.modified = it.modified;
        total_bytes = saturating_add(total_bytes, e.size);
        temp.index.entries.push_back(std::move(e));
        item_by_path.emplace(it.path, &it);
    }

    const auto pack_gen = [&](const std::vector<internal::InputEntry> &files,
                              solid::PackSource &source) -> std::expected<void, Error> {
        if (files.size() != items.size()) {
            return std::unexpected(
                Error{ErrorCode::integrity_error, "erase: staged file count mismatch"});
        }
        auto store_flags = solid::probe_if_needed(source, recipe, gen_pack, stop);
        if (!store_flags) {
            return std::unexpected(store_flags.error());
        }
        solid::Generation gen;
        gen.recipe = recipe;
        gen.grouping = solid::grouping_of(gen.recipe, files, *store_flags);
        gen.first_file = static_cast<std::uint32_t>(new_index.entries.size());
        gen.end_file = gen.first_file + static_cast<std::uint32_t>(files.size());
        new_index.generations.push_back(std::move(gen));
        const auto &active = new_index.generations.back();

        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto &f = files[i];
            const auto it = item_by_path.find(f.path);
            if (it == item_by_path.end() ||
                src.index.entries[it->second->src_global_entry].size != f.size) {
                return std::unexpected(
                    Error{ErrorCode::integrity_error, "erase: staged file differs: " + f.path});
            }
            Entry e;
            e.path = f.path;
            e.size = f.size;
            e.modified = it->second->modified;
            e.group = (!store_flags->empty() && (*store_flags)[i] != 0)
                          ? solid::store_group
                          : active.grouping.of(active.recipe.plan.rule, f.path, f.size);
            new_index.entries.push_back(std::move(e));
        }
        auto jobs = solid::write_generation(out, new_index, source, gen_pack, progress, stop);
        if (!jobs) {
            return std::unexpected(jobs.error());
        }
        return {};
    };

    const auto decode_opts = solid::decode_options(decode_threads, gen_pack.memory_budget);
    if (encrypted) {
        auto scratch = out.scratch();
        if (!scratch) {
            return std::unexpected(scratch.error());
        }
        const std::vector<char> all(temp.index.entries.size(), 1);
        auto sealed_files =
            solid::SealedFiles::copy(temp, all, std::move(*scratch), decode_opts, nullptr, stop);
        if (!sealed_files) {
            return std::unexpected(sealed_files.error());
        }
        return pack_gen(sealed_files->files(), *sealed_files);
    }

    auto staging_dir = extraction::staging_for(target);
    if (!staging_dir) {
        return std::unexpected(staging_dir.error());
    }
    extraction::Staging staging{std::move(*staging_dir), stop, /*nested=*/true};
    solid::Pick gen_pick;
    gen_pick.files.assign(temp.index.entries.size(), 1);
    gen_pick.directories.clear();
    gen_pick.frames.assign(temp.index.frames.size(), 0);
    for (const auto &e : temp.index.entries) {
        std::fill_n(gen_pick.frames.begin() + e.frame, e.frames, char{1});
    }
    auto run = [&]() -> std::expected<void, Error> {
        ExtractOptions ext_opts;
        ext_opts.decode_jobs = decode_threads;
        ext_opts.write_jobs = decode_threads;
        ext_opts.memory_budget = gen_pack.memory_budget;
        ExtractSummary extracted;
        solid::ProgressReporter silent{ProgressCallback{}};
        if (auto r = extraction::stage(staging, temp, gen_pick, ext_opts, extracted, silent,
                                       total_bytes, stop);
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
        auto listing =
            solid::list_input(std::span{&tree, 1}, &out.identity(), max_archive_files, stop);
        if (!listing) {
            return std::unexpected(listing.error());
        }
        solid::TreeFiles source{listing->trees, listing->files, listing->owner};
        return pack_gen(listing->files, source);
    };
    auto ok = run();
    const auto gen_leftover = staging.rollback();
    if (!ok) {
        auto err = ok.error();
        if (!gen_leftover.empty()) {
            err.message += "; " + gen_leftover;
        }
        return std::unexpected(std::move(err));
    }
    add_leftover(gen_leftover);
    return {};
}
} // namespace

ErasePlan check_erase(const std::filesystem::path &archive, std::span<const std::string> paths,
                      const std::filesystem::path &output, std::stop_token stop,
                      const std::optional<std::string> &password) {
    try {
        std::vector<PlanIssue> issues;
        if (stop.stop_requested()) {
            add_issue(issues, ErrorCode::cancelled, "erase cancelled");
            ErasePlan p;
            p.issues = std::move(issues);
            return p;
        }
        check_output_path(issues, output);
        auto opened = solid::open_with_password(archive, password);
        if (!opened) {
            add_issue(issues, opened.error().code, opened.error().message);
            ErasePlan p;
            p.issues = std::move(issues);
            return p;
        }
        if (auto ok = solid::check_encryption_options(opened->locked != nullptr, password, {});
            !ok) {
            add_issue(issues, ok.error().code, ok.error().message);
        }
        auto ip = build_erase_plan(opened->file, paths, opened->file_bytes, stop);
        for (const auto &i : ip.issues) {
            issues.push_back(i);
        }
        ip.issues = std::move(issues);
        return to_public_plan(&opened->file.index, ip);
    } catch (const std::bad_alloc &) {
        ErasePlan p;
        add_issue(p.issues, ErrorCode::resource_limit, "out of memory planning erase");
        return p;
    }
}

std::expected<EraseSummary, Error> erase_from_archive(const std::filesystem::path &archive,
                                                      std::span<const std::string> paths,
                                                      const std::filesystem::path &output,
                                                      const EraseOptions &options,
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
        if (options.change_log) {
            return std::unexpected(Error{ErrorCode::unsupported_feature,
                                         "history archives do not support change logs"});
        }
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "erase cancelled"});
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
        if (auto ok = solid::check_encryption_options(encrypted, options.password, options.padding);
            !ok) {
            return std::unexpected(ok.error());
        }

        auto *opened = &source_archive->file;
        const auto &before = opened->index;
        auto ip = build_erase_plan(*opened, paths, source_archive->file_bytes, stop);
        for (const auto &i : ip.issues) {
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

        const auto G = before.generations.size();
        std::vector<solid::RecoverySetting> recovery(G);
        std::optional<std::size_t> first_kept, last_kept;
        for (std::size_t g = 0; g < G; ++g) {
            if (ip.gen_plans[g].action == RemoveAction::drop) {
                continue;
            }
            if (!first_kept) {
                first_kept = g;
            }
            last_kept = g;
            const auto chosen = solid::choose_recovery(
                options.recovery, before.additions[g].recovery, options.volume_size);
            if (!chosen) {
                return std::unexpected(chosen.error());
            }
            recovery[g] = *chosen;
        }
        if (!first_kept || !last_kept) {
            return std::unexpected(
                Error{ErrorCode::integrity_error, "erase left no surviving generation"});
        }

        const auto padded = [&](std::size_t g) {
            return options.padding.value_or(source_archive->padded(g));
        };

        auto out =
            solid::ArchiveOutput::begin(output, options.volume_size, solid::format_version_2);
        if (!out) {
            return std::unexpected(out.error());
        }
        if (encrypted) {
            if (auto r = out->encrypt(*options.password, padded(*first_kept), recovery[*first_kept],
                                      {source_archive->locked->archive.cost()});
                !r) {
                return std::unexpected(r.error());
            }
        }
        if (auto r = out->append(solid::header_v2()); !r) {
            return std::unexpected(r.error());
        }

        Index new_index;
        new_index.format = solid::format_version_2;
        new_index.history = true;
        new_index.trailer_level = solid::trailer_level(before.generations[*last_kept].recipe);
        solid::AdditionWriter writer{solid::sink_of(*out), new_index};

        const auto decode_threads =
            std::clamp<std::size_t>(options.jobs.value_or(std::min<unsigned>(
                                        std::max(1U, std::thread::hardware_concurrency()), 8U)),
                                    1, solid::max_encode_jobs);
        const auto copy_decode_opts = solid::decode_options(decode_threads, options.memory_budget);
        solid::ProgressReporter progress{options.on_progress};
        const solid::VisitFile silent_visit = [](const Entry &, std::span<const std::byte>,
                                                 solid::Piece) -> std::expected<void, Error> {
            return {};
        };

        std::map<PhysKey, NewLoc> phys_to_new;
        std::string leftover;
        std::vector<std::uint32_t> kept_old_gens;

        for (std::size_t g = 0; g < G; ++g) {
            if (stop.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "erase cancelled"});
            }
            auto &gp = ip.gen_plans[g];
            if (gp.action == RemoveAction::drop) {
                continue;
            }
            kept_old_gens.push_back(static_cast<std::uint32_t>(g));
            const std::uint32_t new_g = *gp.new_g;
            const auto &old_gen = before.generations[g];
            const auto &old_add = before.additions[g];

            // Resolve pending H3 refs against `phys_to_new` (earliest new_g, smallest entry_idx).
            std::vector<CrossRef> resolved_refs;
            resolved_refs.reserve(gp.pending_refs.size());
            for (const auto &pr : gp.pending_refs) {
                const auto pit = phys_to_new.find(pr.src_phys);
                if (pit == phys_to_new.end()) {
                    return std::unexpected(Error{ErrorCode::integrity_error,
                                                 "erase: unresolved cross-generation reference"});
                }
                CrossRef nr;
                nr.path = pr.path;
                nr.modified = pr.modified;
                nr.target_gen = pit->second.gen;
                nr.target_entry = pit->second.entry_idx;
                nr.size = pr.size;
                nr.crc = pr.crc;
                resolved_refs.push_back(std::move(nr));
            }
            std::ranges::sort(resolved_refs, {}, &CrossRef::path);

            if (gp.action == RemoveAction::copy) {
                const auto old_nfiles = old_gen.end_file - old_gen.first_file;
                for (std::uint32_t i = 0; i < old_nfiles; ++i) {
                    const auto ge = old_gen.first_file + i;
                    const auto &oe = before.entries[ge];
                    const PhysKey pk{static_cast<std::uint32_t>(g), oe.frame, oe.frame_offset,
                                     oe.size};
                    phys_to_new.try_emplace(pk, NewLoc{new_g, i, oe.size, oe.crc});
                }
                solid::AdditionCopy part;
                part.generation = static_cast<std::uint32_t>(g);
                part.directories = gp.directories;
                part.content_only = false;
                part.recovery = recovery[g];
                part.padded = padded(g);
                part.override_history = true;
                part.deleted_files = gp.deleted_files;
                part.deleted_dirs = gp.deleted_dirs;
                part.refs = std::move(resolved_refs);
                std::vector<solid::AdditionCopy> one;
                one.push_back(std::move(part));
                if (auto r =
                        writer.copy(*opened, std::move(one), silent_visit, stop, copy_decode_opts);
                    !r) {
                    return std::unexpected(r.error());
                }
            } else {
                if (auto r = writer.next(stop); !r) {
                    return std::unexpected(r.error());
                }
                if (new_g > 0) {
                    out->next_addition(padded(g), recovery[g]);
                }
                solid::Addition add;
                add.directories = gp.directories;
                add.deleted_files = gp.deleted_files;
                add.deleted_dirs = gp.deleted_dirs;
                add.refs = std::move(resolved_refs);
                add.added_time = old_add.added_time;
                add.note = old_add.note;
                add.recovery = recovery[g];
                new_index.additions.push_back(std::move(add));

                PackOptions gk_pack;
                gk_pack.format = solid::format_version_2;
                gk_pack.recipe = solid::recipe_text(old_gen.recipe);
                gk_pack.jobs = options.jobs;
                gk_pack.memory_budget = options.memory_budget;
                gk_pack.memory_budget_percent = options.memory_budget_percent;
                gk_pack.time_resolution_ns = exact_time_resolution_ns;
                gk_pack.front_tables = !old_add.table_bytes.empty();
                gk_pack.added_time = old_add.added_time;
                gk_pack.note = old_add.note;
                gk_pack.allow_empty = true;

                if (auto r = pack_erase_rebuilt_gen(*opened, encrypted, target, *out, new_index,
                                                    old_gen.recipe, gp.stored_items, gk_pack,
                                                    decode_threads, progress, leftover, stop);
                    !r) {
                    return std::unexpected(r.error());
                }
                const auto new_first = new_index.generations.back().first_file;
                for (std::uint32_t i = 0; i < gp.stored_items.size(); ++i) {
                    const auto &ne = new_index.entries[new_first + i];
                    phys_to_new.try_emplace(gp.stored_items[i].src_phys,
                                            NewLoc{new_g, i, ne.size, ne.crc});
                }
            }
        }

        if (auto ok = solid::check_history_index(new_index); !ok) {
            return std::unexpected(ok.error());
        }

        // Verify every surviving snapshot incrementally (generation by generation, O(N_live)
        // memory) against the exact expected S_new(kept_old_gens[k]) before publication!
        const auto before_commit = [&](const Index &reread) -> std::expected<void, Error> {
            if (!reread.history || reread.generations.size() != kept_old_gens.size()) {
                return std::unexpected(
                    Error{ErrorCode::integrity_error, "erase: rebuilt archive shape mismatch"});
            }
            struct CheckFile {
                std::uint64_t size = 0;
                std::int64_t modified = 0;
                std::uint32_t crc = 0;
            };
            PathMatcher ro_matcher{paths};
            IncrementalEraseState want_state;
            std::map<std::string_view, CheckFile> reread_files;
            std::set<std::string_view> reread_dirs;
            std::uint32_t old_g = 0;

            for (std::uint32_t k = 0; k < kept_old_gens.size(); ++k) {
                while (old_g <= kept_old_gens[k]) {
                    (void)want_state.advance(before, old_g++, ro_matcher, /*mark_hits=*/false,
                                             nullptr, nullptr, nullptr);
                }

                std::set<std::string_view> touched_files;
                std::set<std::string_view> touched_dirs;
                const auto clear_reread_anc = [&](std::string_view p) {
                    for (std::size_t slash = p.rfind('/'); slash != std::string_view::npos;
                         slash = slash == 0 ? std::string_view::npos : p.rfind('/', slash - 1)) {
                        const auto anc = p.substr(0, slash);
                        if (reread_dirs.erase(anc) > 0) {
                            touched_dirs.insert(anc);
                            return;
                        }
                    }
                };

                const auto &rgen = reread.generations[k];
                const auto &radd = reread.additions[k];
                for (const auto &p : radd.deleted_files) {
                    reread_files.erase(p);
                    touched_files.insert(p);
                }
                for (const auto &d : radd.deleted_dirs) {
                    reread_dirs.erase(d);
                    touched_dirs.insert(d);
                }
                for (auto i = rgen.first_file; i < rgen.end_file; ++i) {
                    const auto &e = reread.entries[i];
                    clear_reread_anc(e.path);
                    reread_files.insert_or_assign(e.path, CheckFile{e.size, e.modified, e.crc});
                    touched_files.insert(e.path);
                }
                for (const auto &r : radd.refs) {
                    clear_reread_anc(r.path);
                    reread_files.insert_or_assign(r.path, CheckFile{r.size, r.modified, r.crc});
                    touched_files.insert(r.path);
                }
                for (const auto &d : radd.directories) {
                    clear_reread_anc(d);
                    reread_dirs.insert(d);
                    touched_dirs.insert(d);
                }

                if (reread_files.size() != want_state.new_files.size() ||
                    reread_dirs.size() != want_state.live_new_dirs.size()) {
                    return std::unexpected(
                        Error{ErrorCode::integrity_error,
                              "erase: snapshot mismatch at generation " + std::to_string(k)});
                }

                const auto check_one_file = [&](std::string_view p) -> std::expected<void, Error> {
                    const auto wit = want_state.new_files.find(p);
                    const auto git = reread_files.find(p);
                    const bool w_has = wit != want_state.new_files.end();
                    const bool g_has = git != reread_files.end();
                    if (w_has != g_has) {
                        return std::unexpected(
                            Error{ErrorCode::integrity_error,
                                  "erase: file presence mismatch at generation " +
                                      std::to_string(k) + ": " + std::string{p}});
                    }
                    if (w_has && (git->second.size != wit->second.size ||
                                  git->second.crc != wit->second.crc ||
                                  git->second.modified != wit->second.modified)) {
                        return std::unexpected(Error{ErrorCode::integrity_error,
                                                     "erase: file mismatch at generation " +
                                                         std::to_string(k) + ": " +
                                                         std::string{p}});
                    }
                    return {};
                };

                if (k == 0) {
                    for (const auto &[p, _] : want_state.new_files) {
                        if (auto ok = check_one_file(p); !ok) {
                            return ok;
                        }
                    }
                    for (const auto &d : want_state.live_new_dirs) {
                        if (!reread_dirs.contains(d)) {
                            return std::unexpected(
                                Error{ErrorCode::integrity_error,
                                      "erase: directory mismatch at generation 0: " + d});
                        }
                    }
                } else {
                    for (const auto &[p, _] : want_state.file_before) {
                        if (auto ok = check_one_file(p); !ok) {
                            return ok;
                        }
                    }
                    for (const auto p : touched_files) {
                        if (auto ok = check_one_file(p); !ok) {
                            return ok;
                        }
                    }
                    for (const auto &[d, _] : want_state.dir_before) {
                        if (want_state.live_new_dirs.contains(d) != reread_dirs.contains(d)) {
                            return std::unexpected(
                                Error{ErrorCode::integrity_error,
                                      "erase: directory mismatch at generation " +
                                          std::to_string(k) + ": " + d});
                        }
                    }
                    for (const auto d : touched_dirs) {
                        if (want_state.live_new_dirs.contains(d) != reread_dirs.contains(d)) {
                            return std::unexpected(
                                Error{ErrorCode::integrity_error,
                                      "erase: directory mismatch at generation " +
                                          std::to_string(k) + ": " + std::string{d}});
                        }
                    }
                }
                want_state.clear_checkpoint();
            }
            return {};
        };

        const auto archive_bytes =
            solid::finish_archive(*out, new_index, before_commit, progress, stop);
        if (!archive_bytes) {
            return std::unexpected(archive_bytes.error());
        }

        const auto latest_snap = solid::resolve_snapshot(
            new_index, static_cast<std::uint32_t>(kept_old_gens.size() - 1));
        const auto public_plan = to_public_plan(&before, ip);

        EraseSummary s;
        s.generations = public_plan.generations;
        s.erased_stored_files = ip.erased_stored_files;
        s.erased_refs = ip.erased_refs;
        s.same_content_survivors = std::move(ip.same_content_survivors);
        s.retained_note_generations = std::move(ip.retained_note_generations);
        s.files = latest_snap ? latest_snap->files.size() : 0;
        s.empty_directories = latest_snap ? latest_snap->empty_directories.size() : 0;
        s.stored_files = new_index.entries.size();
        s.frames = new_index.frames.size();
        s.archive_bytes = *archive_bytes;
        s.input_archive_bytes = source_archive->file_bytes;
        s.volumes = out->volumes();
        s.leftover = std::move(leftover);
        return s;
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory erasing from history archive"});
    }
}
} // namespace seedarc::experimental
