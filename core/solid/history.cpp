// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/history.hpp"

#include "filesystem/archive_path_internal.hpp"
#include "seedarc/archive_path.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <new>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
struct PathNode {
    std::string key;
    std::string_view path;
    bool directory = false;
    std::uint32_t added_gen = 0;
};

struct PathNodeLess {
    using is_transparent = void;
    bool operator()(const PathNode &a, const PathNode &b) const noexcept {
        return archive_path_less(a.key, b.key);
    }
    bool operator()(const PathNode &a, std::string_view key) const noexcept {
        return archive_path_less(a.key, key);
    }
    bool operator()(std::string_view key, const PathNode &b) const noexcept {
        return archive_path_less(key, b.key);
    }
};

using OrderedSet = std::set<PathNode, PathNodeLess>;

internal::OrderedPath as_ordered(const PathNode &n) noexcept {
    return {n.key, n.path, n.directory};
}

bool strictly_sorted_entries(std::span<const Entry> entries) noexcept {
    for (std::size_t i = 1; i < entries.size(); ++i) {
        if (entries[i - 1].path >= entries[i].path) {
            return false;
        }
    }
    return true;
}

bool strictly_sorted_refs(std::span<const CrossRef> refs) noexcept {
    for (std::size_t i = 1; i < refs.size(); ++i) {
        if (refs[i - 1].path >= refs[i].path) {
            return false;
        }
    }
    return true;
}

bool strictly_sorted_strings(std::span<const std::string> list) noexcept {
    for (std::size_t i = 1; i < list.size(); ++i) {
        if (list[i - 1] >= list[i]) {
            return false;
        }
    }
    return true;
}

bool entries_and_refs_disjoint(std::span<const Entry> entries,
                               std::span<const CrossRef> refs) noexcept {
    std::size_t i = 0, j = 0;
    while (i < entries.size() && j < refs.size()) {
        if (entries[i].path == refs[j].path) {
            return false;
        }
        if (entries[i].path < refs[j].path) {
            ++i;
        } else {
            ++j;
        }
    }
    return true;
}

bool sorted_contains(std::span<const Entry> entries, std::string_view path) noexcept {
    const auto it = std::ranges::lower_bound(entries, path, {}, &Entry::path);
    return it != entries.end() && it->path == path;
}

bool sorted_contains(std::span<const CrossRef> refs, std::string_view path) noexcept {
    const auto it = std::ranges::lower_bound(refs, path, {}, &CrossRef::path);
    return it != refs.end() && it->path == path;
}

bool sorted_contains(std::span<const std::string> list, std::string_view path) noexcept {
    const auto it = std::ranges::lower_bound(list, path);
    return it != list.end() && *it == path;
}

bool has_entry_below(std::span<const Entry> entries, std::string_view dir_slash) noexcept {
    const auto it = std::ranges::lower_bound(entries, dir_slash, {}, &Entry::path);
    return it != entries.end() && it->path.starts_with(dir_slash);
}

bool has_ref_below(std::span<const CrossRef> refs, std::string_view dir_slash) noexcept {
    const auto it = std::ranges::lower_bound(refs, dir_slash, {}, &CrossRef::path);
    return it != refs.end() && it->path.starts_with(dir_slash);
}

bool has_dir_below(std::span<const std::string> dirs, std::string_view dir_slash) noexcept {
    const auto it = std::ranges::lower_bound(dirs, dir_slash);
    return it != dirs.end() && it->starts_with(dir_slash);
}

// Inserts a newly live file or explicit empty directory into `ordered` (O(log N)), checking only
// its immediate predecessor and successor in archive order. Never materializes implicit ancestor
// directories. If the immediate predecessor is an older explicit empty directory that is a strict
// ancestor of `path`, implicitly removes that empty directory (matching ADR-0035 §4.1 #6 & #7 for
// both Put_g and D_g).
std::expected<void, Error> insert_ordered(OrderedSet &ordered,
                                          std::unordered_set<std::string_view> &live_dirs,
                                          std::string_view path, bool is_dir, std::uint32_t gen) {
    auto key = internal::folded_archive_path_key(path);
    if (!key) {
        return std::unexpected(key.error());
    }
    const internal::OrderedPath cand{*key, path, is_dir};
    auto pos = ordered.lower_bound(std::string_view{*key});
    if (pos != ordered.end() && pos->key == *key) {
        return internal::check_adjacent_paths(as_ordered(*pos), cand);
    }
    if (pos != ordered.begin()) {
        auto prev = std::prev(pos);
        if (auto ok = internal::check_adjacent_paths(as_ordered(*prev), cand); !ok) {
            return ok;
        }
        if (prev->directory && internal::is_strict_ancestor_key(prev->key, *key)) {
            // An explicit empty directory added in THIS same generation cannot have a child in
            // this generation; one from an earlier generation is implicitly emptied.
            if (prev->added_gen == gen) {
                return std::unexpected(malformed("a listed empty directory has entries below it"));
            }
            live_dirs.erase(prev->path);
            ordered.erase(prev);
            if (pos != ordered.begin()) {
                if (auto ok = internal::check_adjacent_paths(as_ordered(*std::prev(pos)), cand);
                    !ok) {
                    return ok;
                }
            }
        }
    }
    if (pos != ordered.end()) {
        if (auto ok = internal::check_adjacent_paths(cand, as_ordered(*pos)); !ok) {
            return ok;
        }
        if (is_dir && internal::is_strict_ancestor_key(*key, pos->key)) {
            return std::unexpected(malformed("a listed empty directory has entries below it"));
        }
    }
    ordered.emplace_hint(pos, PathNode{std::move(*key), path, is_dir, gen});
    return {};
}

// Removes an ancestor explicit empty directory if `live_dirs` contains one above `path` (used by
// resolve_snapshot, which operates on an already-validated Index).
void clear_ancestor_empty_dirs(std::unordered_set<std::string_view> &live_dirs,
                               std::string_view path) {
    for (std::size_t slash = path.rfind('/'); slash != std::string_view::npos;
         slash = slash == 0 ? std::string_view::npos : path.rfind('/', slash - 1)) {
        if (live_dirs.erase(path.substr(0, slash)) > 0) {
            return; // at most one explicit empty directory can exist on any ancestor chain
        }
    }
}
} // namespace

std::expected<void, Error> check_history_index(Index &m) {
    if (!m.history || m.format != format_version_2 || m.generations.empty() ||
        m.additions.size() != m.generations.size()) {
        return std::unexpected(malformed("invalid history archive index"));
    }
    try {
        std::uint64_t total_file_records = 0;
        std::uint64_t total_dir_del_records = 0;
        for (std::size_t g = 0; g < m.generations.size(); ++g) {
            const auto &gen = m.generations[g];
            const auto &add = m.additions[g];
            const std::uint64_t nf = gen.end_file - gen.first_file;
            const std::uint64_t nr = add.refs.size();
            const std::uint64_t nd = add.directories.size();
            const std::uint64_t ndf = add.deleted_files.size();
            const std::uint64_t ndd = add.deleted_dirs.size();
            if (nf > max_archive_files - total_file_records ||
                nr > max_archive_files - total_file_records - nf) {
                return std::unexpected(
                    Error{ErrorCode::resource_limit, "solid archive: too many file records"});
            }
            total_file_records += nf + nr;
            if (nd > max_archive_files - total_dir_del_records ||
                ndf > max_archive_files - total_dir_del_records - nd ||
                ndd > max_archive_files - total_dir_del_records - nd - ndf) {
                return std::unexpected(Error{ErrorCode::resource_limit,
                                             "solid archive: too many directory/deletion records"});
            }
            total_dir_del_records += nd + ndf + ndd;
        }

        std::unordered_map<std::string_view, LiveFile> live_files;
        std::unordered_set<std::string_view> live_dirs;
        OrderedSet ordered;

        for (std::uint32_t g = 0; g < m.generations.size(); ++g) {
            const auto &gen = m.generations[g];
            const auto &add = m.additions[g];
            const auto f_span =
                std::span{m.entries}.subspan(gen.first_file, gen.end_file - gen.first_file);
            const auto r_span = std::span{add.refs};
            const auto d_span = std::span{add.directories};
            const auto df_span = std::span{add.deleted_files};
            const auto dd_span = std::span{add.deleted_dirs};

            // Rule 1 & 2: gen 0 has no deletions/refs; gen > 0 must have at least one change.
            if (g == 0) {
                if (!df_span.empty() || !dd_span.empty() || !r_span.empty()) {
                    return std::unexpected(
                        malformed("generation 0 of a history archive cannot have deletions or "
                                  "references"));
                }
            } else if (f_span.empty() && r_span.empty() && d_span.empty() && df_span.empty() &&
                       dd_span.empty()) {
                return std::unexpected(malformed("an empty history snapshot after generation 0"));
            }

            // Rule 3: each list strictly byte-sorted; F_g ∩ R_g = ∅.
            if (!strictly_sorted_entries(f_span) || !strictly_sorted_refs(r_span) ||
                !strictly_sorted_strings(d_span) || !strictly_sorted_strings(df_span) ||
                !strictly_sorted_strings(dd_span)) {
                return std::unexpected(malformed("history snapshot lists are not strictly sorted"));
            }
            if (!entries_and_refs_disjoint(f_span, r_span)) {
                return std::unexpected(
                    malformed("a path appears as both stored file and reference in one snapshot"));
            }

            // Rule 4: validate every H3 cross-generation reference against earlier stored entries
            // and reject no-op references.
            for (const auto &r : r_span) {
                if (r.target_gen >= g) {
                    return std::unexpected(malformed(
                        "cross-generation reference does not target an earlier snapshot"));
                }
                const auto &tgen = m.generations[r.target_gen];
                const auto tnfiles = tgen.end_file - tgen.first_file;
                if (r.target_entry >= tnfiles) {
                    return std::unexpected(
                        malformed("cross-generation reference target entry is out of range"));
                }
                const auto &target = m.entries[tgen.first_file + r.target_entry];
                if (r.size != target.size || r.crc != target.crc) {
                    return std::unexpected(
                        malformed("cross-generation reference size or CRC disagrees with target"));
                }
                if (const auto prev = live_files.find(r.path); prev != live_files.end()) {
                    if (r.target_gen == prev->second.source_gen &&
                        r.target_entry == prev->second.source_entry &&
                        r.modified == prev->second.modified) {
                        return std::unexpected(
                            malformed("no-op cross-generation reference (unchanged path, target "
                                      "and modification time)"));
                    }
                }
            }

            // Rule 5: validate deletions before mutating state.
            for (const auto &p : df_span) {
                if (!live_files.contains(p)) {
                    return std::unexpected(
                        malformed("deleted file is not live in the previous snapshot"));
                }
                if (sorted_contains(f_span, p) || sorted_contains(r_span, p)) {
                    return std::unexpected(
                        malformed("a file cannot be both deleted and written in one snapshot"));
                }
            }
            for (const auto &d : dd_span) {
                if (!live_dirs.contains(d)) {
                    return std::unexpected(
                        malformed("deleted empty directory is not live in the previous snapshot"));
                }
                if (sorted_contains(d_span, d)) {
                    return std::unexpected(malformed(
                        "an empty directory cannot be both deleted and added in one snapshot"));
                }
                const std::string below = d + "/";
                if (has_entry_below(f_span, below) || has_ref_below(r_span, below) ||
                    has_dir_below(d_span, below)) {
                    return std::unexpected(
                        malformed("an empty directory receiving children must not be listed in "
                                  "deleted_dirs"));
                }
            }

            // Rule 7 (delete phase): remove deleted files and empty dirs from state & ordered set.
            for (const auto &p : df_span) {
                live_files.erase(p);
                auto key = internal::folded_archive_path_key(p);
                if (!key) {
                    return std::unexpected(key.error());
                }
                const auto it = ordered.find(std::string_view{*key});
                if (it != ordered.end()) {
                    ordered.erase(it);
                }
            }
            for (const auto &d : dd_span) {
                live_dirs.erase(d);
                auto key = internal::folded_archive_path_key(d);
                if (!key) {
                    return std::unexpected(key.error());
                }
                const auto it = ordered.find(std::string_view{*key});
                if (it != ordered.end()) {
                    ordered.erase(it);
                }
            }

            // Rule 6 & 7 (insert phase — Put_g first: F_g then R_g).
            for (std::uint32_t i = 0; i < f_span.size(); ++i) {
                const auto &e = f_span[i];
                const LiveFile lf{e.path, e.size, e.modified, g, g, i, gen.first_file + i,
                                  e.crc,  false};
                if (const auto it = live_files.find(e.path); it != live_files.end()) {
                    it->second = lf; // exact same live path overwritten; already in `ordered`
                } else {
                    if (auto ok = insert_ordered(ordered, live_dirs, e.path, false, g); !ok) {
                        return ok;
                    }
                    live_files.emplace(e.path, lf);
                }
            }
            for (const auto &r : r_span) {
                const auto global = m.generations[r.target_gen].first_file + r.target_entry;
                const LiveFile lf{r.path,         r.size, r.modified, g,   r.target_gen,
                                  r.target_entry, global, r.crc,      true};
                if (const auto it = live_files.find(r.path); it != live_files.end()) {
                    it->second = lf;
                } else {
                    if (auto ok = insert_ordered(ordered, live_dirs, r.path, false, g); !ok) {
                        return ok;
                    }
                    live_files.emplace(r.path, lf);
                }
            }

            // Rule 6 & 7 (insert phase — D_g): explicit new empty directories.
            for (const auto &d : d_span) {
                if (live_dirs.contains(d)) {
                    return std::unexpected(malformed("a listed empty directory is already live"));
                }
                if (auto ok = insert_ordered(ordered, live_dirs, d, true, g); !ok) {
                    return ok;
                }
                live_dirs.insert(d);
            }
        }

        m.directories.clear();
        m.directories.reserve(live_dirs.size());
        for (const auto d : live_dirs) {
            m.directories.emplace_back(d);
        }
        std::ranges::sort(m.directories);
        return {};
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory validating history archive"});
    }
}

std::expected<SnapshotView, Error> resolve_snapshot(const Index &m, std::uint32_t at_gen) {
    if (!m.history || m.generations.empty() || at_gen >= m.generations.size()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument,
                  "snapshot generation " + std::to_string(at_gen) + " is out of range (0.." +
                      std::to_string(m.generations.empty() ? 0 : m.generations.size() - 1) + ")"});
    }
    try {
        std::unordered_map<std::string_view, LiveFile> live_files;
        std::unordered_set<std::string_view> live_dirs;

        for (std::uint32_t g = 0; g <= at_gen; ++g) {
            const auto &gen = m.generations[g];
            const auto &add = m.additions[g];
            for (const auto &p : add.deleted_files) {
                live_files.erase(p);
            }
            for (const auto &d : add.deleted_dirs) {
                live_dirs.erase(d);
            }
            const auto count = gen.end_file - gen.first_file;
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto global = gen.first_file + i;
                const auto &e = m.entries[global];
                clear_ancestor_empty_dirs(live_dirs, e.path);
                live_files.insert_or_assign(
                    e.path, LiveFile{e.path, e.size, e.modified, g, g, i, global, e.crc, false});
            }
            for (const auto &r : add.refs) {
                const auto global = m.generations[r.target_gen].first_file + r.target_entry;
                clear_ancestor_empty_dirs(live_dirs, r.path);
                live_files.insert_or_assign(r.path,
                                            LiveFile{r.path, r.size, r.modified, g, r.target_gen,
                                                     r.target_entry, global, r.crc, true});
            }
            for (const auto &d : add.directories) {
                clear_ancestor_empty_dirs(live_dirs, d);
                live_dirs.insert(d);
            }
        }

        SnapshotView view;
        view.generation = at_gen;
        view.files.reserve(live_files.size());
        for (const auto &[_, lf] : live_files) {
            view.files.push_back(lf);
        }
        std::ranges::sort(view.files, {}, &LiveFile::path);
        view.empty_directories.reserve(live_dirs.size());
        for (const auto d : live_dirs) {
            view.empty_directories.emplace_back(d);
        }
        std::ranges::sort(view.empty_directories);
        return view;
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory resolving history snapshot"});
    }
}

std::expected<Index, Error> project_snapshot_index(const Index &m, std::uint32_t at_gen) {
    auto snap = resolve_snapshot(m, at_gen);
    if (!snap) {
        return std::unexpected(snap.error());
    }
    try {
        Index out;
        out.format = m.format;
        out.history = false; // projected view represents a single flat snapshot for extraction
        out.generations = m.generations;
        out.frames = m.frames;
        out.facts = m.facts;
        out.additions = m.additions;
        out.trailer_level = m.trailer_level;
        out.trailer_offset = m.trailer_offset;
        out.trailer_stored_bytes = m.trailer_stored_bytes;
        out.trailer_raw_bytes = m.trailer_raw_bytes;
        out.salvaged = m.salvaged;
        out.entries.reserve(snap->files.size());
        for (const auto &lf : snap->files) {
            Entry e = m.entries[lf.global_entry];
            e.path = std::string{lf.path};
            e.modified = lf.modified;
            out.entries.push_back(std::move(e));
        }
        out.directories = std::move(snap->empty_directories);
        return out;
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory projecting history snapshot"});
    }
}

Error refuse_history_append() {
    return {ErrorCode::unsupported_feature,
            "cannot append to a history archive; use seedarc snapshot instead"};
}

Error refuse_history_remove() {
    return {ErrorCode::unsupported_feature,
            "cannot use remove on a history archive; delete files in the folder and run seedarc "
            "snapshot to remove from the latest snapshot, or use seedarc erase to permanently "
            "remove from all history"};
}

Error refuse_history_splice() {
    return {ErrorCode::unsupported_feature, "history archives cannot be spliced"};
}

Error refuse_history_split_non_prefix() {
    return {ErrorCode::unsupported_feature,
            "split of a history archive only supports a strict prefix starting at generation 0 "
            "(0,1,...,N-1)"};
}

Error refuse_history_consolidate() {
    return {ErrorCode::invalid_argument,
            "consolidating a history archive requires --keep-latest or --keep-last N"};
}

std::expected<std::vector<std::optional<std::uint32_t>>, Error>
match_archive_entries_batch(ArchiveFile &archive, std::span<const ByteMatchQuery> queries,
                            const std::stop_token &stop) {
    try {
        std::vector<std::optional<std::uint32_t>> results(queries.size(), std::nullopt);
        if (queries.empty()) {
            return results;
        }
        const auto &m = archive.index;
        std::vector<std::size_t> best_pos(queries.size(), std::numeric_limits<std::size_t>::max());

        struct PairRef {
            std::size_t q_idx = 0;
            std::size_t cand_pos = 0;
            std::uint32_t target = 0;
            std::uint32_t cand = 0;
            std::uint32_t fa = 0;
            std::uint32_t fb = 0;
        };
        std::vector<PairRef> single_pairs;
        std::vector<PairRef> split_pairs;

        for (std::size_t qi = 0; qi < queries.size(); ++qi) {
            const auto t = queries[qi].target;
            const auto &et = m.entries[t];
            for (std::size_t cp = 0; cp < queries[qi].candidates.size(); ++cp) {
                const auto c = queries[qi].candidates[cp];
                const auto &ec = m.entries[c];
                if (et.size != ec.size || et.crc != ec.crc) {
                    continue;
                }
                if (et.size == 0) {
                    if (cp < best_pos[qi]) {
                        best_pos[qi] = cp;
                        results[qi] = c;
                    }
                    break;
                }
                if (et.frame == ec.frame && et.frame_offset == ec.frame_offset &&
                    et.frames == ec.frames) {
                    if (cp < best_pos[qi]) {
                        best_pos[qi] = cp;
                        results[qi] = c;
                    }
                    break;
                }
                if (et.frames == 1 && ec.frames == 1) {
                    const auto fa = std::min(et.frame, ec.frame);
                    const auto fb = std::max(et.frame, ec.frame);
                    single_pairs.push_back(PairRef{qi, cp, t, c, fa, fb});
                } else {
                    split_pairs.push_back(PairRef{qi, cp, t, c, 0, 0});
                }
            }
        }

        if (single_pairs.empty() && split_pairs.empty()) {
            return results;
        }

        FrameDecoder decoder{archive};

        // ---- Phase 1: Single-frame entry pairs (batched by (fa, fb) + bounded LRU cache) ----
        if (!single_pairs.empty()) {
            std::ranges::sort(single_pairs, [](const PairRef &a, const PairRef &b) {
                return std::tie(a.fa, a.fb, a.q_idx, a.cand_pos) <
                       std::tie(b.fa, b.fb, b.q_idx, b.cand_pos);
            });
            constexpr std::uint64_t cache_cap = std::uint64_t{32} << 20;
            constexpr std::uint64_t cache_max_frame = std::uint64_t{16} << 20;
            using FramePtr = std::shared_ptr<const std::vector<std::byte>>;
            std::list<std::pair<std::uint32_t, FramePtr>> lru;
            std::unordered_map<std::uint32_t, decltype(lru.begin())> lru_map;
            std::uint64_t cached_bytes = 0;

            const auto get_frame =
                [&](std::uint32_t f,
                    std::optional<std::uint32_t> pin) -> std::expected<FramePtr, Error> {
                if (const auto it = lru_map.find(f); it != lru_map.end()) {
                    lru.splice(lru.begin(), lru, it->second);
                    return it->second->second;
                }
                auto decoded = decoder.decode(f, stop);
                if (!decoded) {
                    return std::unexpected(decoded.error());
                }
                if ((*decoded)->size() <= cache_max_frame) {
                    const std::uint64_t sz = (*decoded)->size();
                    while (cached_bytes + sz > cache_cap && !lru.empty()) {
                        auto victim = std::prev(lru.end());
                        if (pin && victim->first == *pin) {
                            if (victim == lru.begin()) {
                                break;
                            }
                            --victim;
                        }
                        cached_bytes -= victim->second->size();
                        lru_map.erase(victim->first);
                        lru.erase(victim);
                    }
                    if (cached_bytes + sz <= cache_cap) {
                        lru.emplace_front(f, *decoded);
                        lru_map.emplace(f, lru.begin());
                        cached_bytes += sz;
                    }
                }
                return decoded;
            };

            std::optional<std::uint32_t> held_fa;
            FramePtr raw_fa;
            FramePtr raw_fb;
            std::uint32_t held_fb = 0; // the frame in raw_fb, when there is one

            for (const auto &pr : single_pairs) {
                if (pr.cand_pos >= best_pos[pr.q_idx]) {
                    continue;
                }
                if (!held_fa || *held_fa != pr.fa) {
                    raw_fb.reset();
                    raw_fa.reset();
                    held_fa.reset();
                    auto rf = get_frame(pr.fa, std::nullopt);
                    if (!rf) {
                        return std::unexpected(rf.error());
                    }
                    raw_fa = std::move(*rf);
                    held_fa = pr.fa;
                }
                FramePtr raw_other;
                if (pr.fb == pr.fa) {
                    raw_other = raw_fa;
                } else {
                    if (!raw_fb || held_fb != pr.fb) {
                        raw_fb.reset();
                        auto rf = get_frame(pr.fb, held_fa);
                        if (!rf) {
                            return std::unexpected(rf.error());
                        }
                        raw_fb = std::move(*rf);
                        held_fb = pr.fb;
                    }
                    raw_other = raw_fb;
                }
                const auto &et = m.entries[pr.target];
                const auto &ec = m.entries[pr.cand];
                const auto &bt = et.frame == pr.fa ? *raw_fa : *raw_other;
                const auto &bc = ec.frame == pr.fa ? *raw_fa : *raw_other;
                if (std::memcmp(bt.data() + et.frame_offset, bc.data() + ec.frame_offset,
                                static_cast<std::size_t>(et.size)) == 0) {
                    best_pos[pr.q_idx] = pr.cand_pos;
                    results[pr.q_idx] = pr.cand;
                }
            }
        }

        // ---- Phase 2: Split-file pairs (bounded to at most 2 decoded frames at once) ----
        if (!split_pairs.empty()) {
            // Group by (size, crc) so we choose the smaller side as outer and compare all
            // active partners chunk-by-chunk against each decoded outer frame.
            std::map<std::pair<std::uint64_t, std::uint32_t>, std::vector<PairRef>> buckets;
            for (const auto &pr : split_pairs) {
                const auto &et = m.entries[pr.target];
                buckets[{et.size, et.crc}].push_back(pr);
            }
            for (const auto &[key, b_pairs] : buckets) {
                std::set<std::uint32_t> uniq_t, uniq_c;
                for (const auto &pr : b_pairs) {
                    if (pr.cand_pos < best_pos[pr.q_idx]) {
                        uniq_t.insert(pr.target);
                        uniq_c.insert(pr.cand);
                    }
                }
                if (uniq_t.empty() || uniq_c.empty()) {
                    continue;
                }
                const bool outer_is_target = uniq_t.size() <= uniq_c.size();
                // Map outer_entry -> partner_entry -> list of (q_idx, cand_pos, cand).
                std::map<std::uint32_t, std::map<std::uint32_t, std::vector<PairRef>>> groups;
                for (const auto &pr : b_pairs) {
                    if (pr.cand_pos >= best_pos[pr.q_idx]) {
                        continue;
                    }
                    const auto outer_e = outer_is_target ? pr.target : pr.cand;
                    const auto inner_e = outer_is_target ? pr.cand : pr.target;
                    groups[outer_e][inner_e].push_back(pr);
                }
                for (const auto &[outer_e, inner_map] : groups) {
                    struct Partner {
                        std::uint32_t entry = 0;
                        const std::vector<PairRef> *refs = nullptr;
                        bool alive = true;
                    };
                    std::vector<Partner> partners;
                    partners.reserve(inner_map.size());
                    for (const auto &[inner_e, refs] : inner_map) {
                        bool any_needed = false;
                        for (const auto &pr : refs) {
                            if (pr.cand_pos < best_pos[pr.q_idx]) {
                                any_needed = true;
                                break;
                            }
                        }
                        if (any_needed) {
                            partners.push_back(Partner{inner_e, &refs, true});
                        }
                    }
                    if (partners.empty()) {
                        continue;
                    }
                    std::size_t alive_count = partners.size();
                    const auto &ea = m.entries[outer_e];
                    Crc32c a_crc;
                    std::uint64_t a_off = 0;

                    for (std::uint32_t ka = 0; ka < ea.frames && alive_count > 0; ++ka) {
                        auto raw_a = decoder.decode(ea.frame + ka, stop);
                        if (!raw_a) {
                            return std::unexpected(raw_a.error());
                        }
                        const std::span<const std::byte> a_slice =
                            ea.frames == 1 ? std::span<const std::byte>{**raw_a}.subspan(
                                                 static_cast<std::size_t>(ea.frame_offset),
                                                 static_cast<std::size_t>(ea.size))
                                           : std::span<const std::byte>{**raw_a};
                        if (ea.frames > 1) {
                            a_crc.update(a_slice);
                        }
                        for (auto &partner : partners) {
                            if (!partner.alive) {
                                continue;
                            }
                            const auto &eb = m.entries[partner.entry];
                            if (eb.frames == 1) {
                                auto raw_b = decoder.decode(eb.frame, stop);
                                if (!raw_b) {
                                    return std::unexpected(raw_b.error());
                                }
                                if (std::memcmp(a_slice.data(),
                                                (*raw_b)->data() + eb.frame_offset + a_off,
                                                a_slice.size()) != 0) {
                                    partner.alive = false;
                                    --alive_count;
                                }
                            } else {
                                const auto fl_b =
                                    frame_limit(m.generation_of(m.frames[eb.frame]).recipe.fields);
                                std::size_t pos = 0;
                                while (pos < a_slice.size()) {
                                    const auto file_pos = a_off + pos;
                                    const auto kb = static_cast<std::uint32_t>(file_pos / fl_b);
                                    const auto in_kb = static_cast<std::size_t>(file_pos % fl_b);
                                    auto raw_b = decoder.decode(eb.frame + kb, stop);
                                    if (!raw_b) {
                                        return std::unexpected(raw_b.error());
                                    }
                                    const auto take =
                                        std::min(a_slice.size() - pos, (*raw_b)->size() - in_kb);
                                    if (std::memcmp(a_slice.data() + pos, (*raw_b)->data() + in_kb,
                                                    take) != 0) {
                                        partner.alive = false;
                                        --alive_count;
                                        break;
                                    }
                                    pos += take;
                                }
                            }
                        }
                        a_off += a_slice.size();
                    }

                    if (ea.frames > 1 && alive_count > 0 && a_crc.value() != ea.crc) {
                        return std::unexpected(
                            Error{ErrorCode::integrity_error,
                                  "solid archive: file checksum mismatch: " + ea.path});
                    }
                    for (const auto &partner : partners) {
                        if (!partner.alive) {
                            continue;
                        }
                        for (const auto &pr : *partner.refs) {
                            if (pr.cand_pos < best_pos[pr.q_idx]) {
                                best_pos[pr.q_idx] = pr.cand_pos;
                                results[pr.q_idx] = pr.cand;
                            }
                        }
                    }
                }
            }
        }

        return results;
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory comparing archive entries"});
    }
}
} // namespace seedarc::experimental::solid
