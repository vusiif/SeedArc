// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/history_consolidate.hpp"

#include "codec/crypto.hpp"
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
#include "solid/sealed_files.hpp"
#include "solid/staging.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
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
#include <utility>
#include <vector>

namespace seedarc::experimental::solid {
namespace {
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
    std::uint32_t entry_idx = 0; // 0-based within `gen`
    std::uint64_t size = 0;
    std::uint32_t crc = 0;
};

struct RebuildItem {
    std::string path;
    std::int64_t modified = 0;
    std::uint32_t src_global_entry = 0; // index into before.entries
    PhysKey src_phys;
    std::optional<std::uint32_t> old_entry_idx; // if originally stored in this same gen
};

std::int64_t system_now_ns() noexcept {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
}

std::uint64_t saturating_add(std::uint64_t a, std::uint64_t b) noexcept {
    return b > std::numeric_limits<std::uint64_t>::max() - a
               ? std::numeric_limits<std::uint64_t>::max()
               : a + b;
}

// Validates and computes new generation 0's added_time per ADR-0035 §6.3:
// - default: inherit `orig_time` verbatim (never fill `now`);
// - explicit `--added-time`: must be <= `orig_time` if present, else <= system_now_ns().
std::expected<std::optional<std::int64_t>, Error>
resolve_gen0_added_time(std::optional<std::int64_t> requested,
                        std::optional<std::int64_t> orig_time) {
    if (!requested) {
        return orig_time;
    }
    if (orig_time) {
        if (*requested > *orig_time) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument,
                      "--added-time on consolidate cannot be later than the kept snapshot's "
                      "original added_time"});
        }
        return *requested;
    }
    if (*requested > system_now_ns()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument,
                  "--added-time on consolidate cannot be later than the current system time"});
    }
    return *requested;
}

// Builds a projected ArchiveFile containing `items` pointing to their real frames in `src`, then
// either stages them (plain) or copies them into a SealedScratch (encrypted) and packs them as
// the next generation of `new_index`.
std::expected<JobsReport, Error>
pack_rebuilt_generation(ArchiveFile &src, bool encrypted, const std::filesystem::path &target,
                        ArchiveOutput &out, Index &new_index, const Recipe &recipe,
                        const std::vector<RebuildItem> &items, const PackOptions &gen_pack,
                        std::size_t decode_threads, ProgressReporter &progress,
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
        Generation gen;
        gen.recipe = recipe;
        gen.grouping = grouping_by_bytes(gen.recipe.plan, {});
        gen.record_offset = out.bytes_written();
        gen.first_file = static_cast<std::uint32_t>(new_index.entries.size());
        gen.end_file = gen.first_file;
        gen.first_frame = static_cast<std::uint32_t>(new_index.frames.size());
        gen.end_frame = gen.first_frame;
        new_index.generations.push_back(std::move(gen));
        return JobsReport{};
    }

    // Build a projected ArchiveFile over `src` holding only `items` (sorted by path).
    ArchiveFile temp;
    temp.other = reader_of(src);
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

    const auto finish_pack = [&](const std::vector<internal::InputEntry> &files,
                                 PackSource &source) -> std::expected<JobsReport, Error> {
        if (files.size() != items.size()) {
            return std::unexpected(
                Error{ErrorCode::integrity_error,
                      "consolidate: staged file count differs from snapshot plan"});
        }
        auto store_flags = probe_if_needed(source, recipe, gen_pack, stop);
        if (!store_flags) {
            return std::unexpected(store_flags.error());
        }
        Generation gen;
        gen.recipe = recipe;
        gen.grouping = grouping_of(gen.recipe, files, *store_flags);
        gen.first_file = static_cast<std::uint32_t>(new_index.entries.size());
        gen.end_file = gen.first_file + static_cast<std::uint32_t>(files.size());
        new_index.generations.push_back(std::move(gen));
        const auto &active = new_index.generations.back();

        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto &f = files[i];
            const auto it = item_by_path.find(f.path);
            if (it == item_by_path.end() ||
                src.index.entries[it->second->src_global_entry].size != f.size) {
                return std::unexpected(Error{ErrorCode::integrity_error,
                                             "consolidate: staged file differs: " + f.path});
            }
            Entry e;
            e.path = f.path;
            e.size = f.size;
            e.modified = it->second->modified;
            e.group = (!store_flags->empty() && (*store_flags)[i] != 0)
                          ? store_group
                          : active.grouping.of(active.recipe.plan.rule, f.path, f.size);
            new_index.entries.push_back(std::move(e));
        }
        return write_generation(out, new_index, source, gen_pack, progress, stop);
    };

    const auto decode_opts = decode_options(decode_threads, gen_pack.memory_budget);
    if (encrypted) {
        auto scratch = out.scratch();
        if (!scratch) {
            return std::unexpected(scratch.error());
        }
        const std::vector<char> all(temp.index.entries.size(), 1);
        auto sealed_files =
            SealedFiles::copy(temp, all, std::move(*scratch), decode_opts, nullptr, stop);
        if (!sealed_files) {
            return std::unexpected(sealed_files.error());
        }
        return finish_pack(sealed_files->files(), *sealed_files);
    }

    auto staging_dir = extraction::staging_for(target);
    if (!staging_dir) {
        return std::unexpected(staging_dir.error());
    }
    extraction::Staging staging{std::move(*staging_dir), stop, /*nested=*/true};
    Pick gen_pick;
    gen_pick.files.assign(temp.index.entries.size(), 1);
    gen_pick.directories.clear();
    gen_pick.frames.assign(temp.index.frames.size(), 0);
    for (const auto &e : temp.index.entries) {
        std::fill_n(gen_pick.frames.begin() + e.frame, e.frames, char{1});
    }

    std::expected<JobsReport, Error> result =
        std::unexpected(Error{ErrorCode::integrity_error, "not packed"});
    auto run_stage = [&]() -> std::expected<void, Error> {
        ExtractOptions ext_opts;
        ext_opts.decode_jobs = decode_threads;
        ext_opts.write_jobs = decode_threads;
        ext_opts.memory_budget = gen_pack.memory_budget;
        ExtractSummary extracted;
        ProgressReporter silent{ProgressCallback{}};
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
        auto listing = list_input(std::span{&tree, 1}, &out.identity(), max_archive_files, stop);
        if (!listing) {
            return std::unexpected(listing.error());
        }
        TreeFiles source{listing->trees, listing->files, listing->owner};
        result = finish_pack(listing->files, source);
        if (!result) {
            return std::unexpected(result.error());
        }
        return {};
    };
    auto ok = run_stage();
    const auto gen_leftover = staging.rollback();
    if (!ok) {
        auto err = ok.error();
        if (!gen_leftover.empty()) {
            err.message += "; " + gen_leftover;
        }
        return std::unexpected(std::move(err));
    }
    add_leftover(gen_leftover);
    return result;
}
} // namespace

std::expected<ConsolidateSummary, Error>
consolidate_history_archive(OpenedArchive &opened, const std::filesystem::path &output,
                            const PackOptions &options, std::stop_token stop) {
    try {
        std::error_code ec;
        const auto target =
            std::filesystem::absolute(options.volume_size ? volume_path(output, 1) : output, ec);
        if (ec || !target.has_filename() || !target.has_parent_path()) {
            return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
        }
        auto *a = &opened.file;
        const auto &before = a->index;
        const auto G = static_cast<std::uint32_t>(before.generations.size());
        if (options.history_keep == HistoryKeep::none) {
            return std::unexpected(refuse_history_consolidate());
        }
        const std::uint32_t keep_n =
            options.history_keep == HistoryKeep::latest ? 1U : options.history_keep_last;
        if (keep_n == 0 || keep_n > G) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument,
                      "--keep-last N must be between 1 and " + std::to_string(G)});
        }
        if (options.drop_history && keep_n > 1) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument,
                      "--drop-history can only be used with --keep-latest (or --keep-last 1)"});
        }
        if (auto ok = check_encryption_options(opened.locked != nullptr, options.password,
                                               options.padding);
            !ok) {
            return std::unexpected(ok.error());
        }
        if (options.jobs && (*options.jobs < 1 || *options.jobs > max_encode_jobs)) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "jobs must be between 1 and 16"});
        }

        const std::uint32_t base_old = G - keep_n;
        const auto gen0_added_time =
            resolve_gen0_added_time(options.added_time, before.additions[base_old].added_time);
        if (!gen0_added_time) {
            return std::unexpected(gen0_added_time.error());
        }

        // Parse & validate gen 0 recipe (default: last generation's recipe).
        const bool recipe_from_last_opt = options.recipe.empty();
        const std::string recipe_str =
            recipe_from_last_opt ? recipe_text(before.generations.back().recipe) : options.recipe;
        const auto parsed = parse_recipe(recipe_str, format_version_2);
        if (!parsed) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "not a solid recipe (canonical text or 0x Seed value)"});
        }
        const auto gen0_recipe = with_small_blocks(*parsed, options, format_version_2);
        if (!gen0_recipe) {
            return std::unexpected(gen0_recipe.error());
        }

        // Resolve recovery settings for each output generation (0 .. keep_n - 1).
        std::vector<RecoverySetting> out_recovery;
        out_recovery.reserve(keep_n);
        for (std::uint32_t k = 0; k < keep_n; ++k) {
            const auto old_g = base_old + k;
            const auto rec = choose_recovery(options.recovery, before.additions[old_g].recovery,
                                             options.volume_size);
            if (!rec) {
                return std::unexpected(rec.error());
            }
            out_recovery.push_back(*rec);
        }

        const bool encrypted = opened.locked != nullptr;
        const auto out_padded = [&](std::uint32_t k) {
            return options.padding.value_or(opened.padded(base_old + k));
        };
        const bool keep_history = !options.drop_history;

        auto out = ArchiveOutput::begin(output, options.volume_size, format_version_2);
        if (!out) {
            return std::unexpected(out.error());
        }
        if (encrypted) {
            if (auto r = out->encrypt(*options.password, out_padded(0), out_recovery[0],
                                      {opened.locked->archive.cost()});
                !r) {
                return std::unexpected(r.error());
            }
        }
        if (auto r = out->append(header_v2()); !r) {
            return std::unexpected(r.error());
        }

        const auto decode_threads =
            std::clamp<std::size_t>(options.jobs.value_or(std::min<unsigned>(
                                        std::max(1U, std::thread::hardware_concurrency()), 8U)),
                                    1, max_encode_jobs);

        Index new_index;
        new_index.format = format_version_2;
        new_index.history = keep_history;
        new_index.trailer_level =
            trailer_level(keep_n == 1 ? *gen0_recipe : before.generations.back().recipe);

        AdditionWriter writer{sink_of(*out), new_index};
        ProgressReporter progress{options.on_progress};
        std::string leftover;

        // Track where each original PhysKey lives in the new archive (earliest new_g, smallest
        // entry_idx) so H3 refs in generations base_old + 1 .. G - 1 can be re-homed cleanly.
        std::map<PhysKey, NewLoc> phys_to_new;
        // Also track by (size, crc) -> list of (old_global_entry, NewLoc) in new gen 0 for
        // cross-phys identical content matches if needed.
        std::map<std::pair<std::uint64_t, std::uint32_t>,
                 std::vector<std::pair<std::uint32_t, NewLoc>>>
            gen0_by_size_crc;
        // For each kept generation old_g > base_old, map old 0-based entry_idx -> new 0-based
        // entry_idx.
        std::vector<std::vector<std::uint32_t>> old_entry_to_new(G);

        // ---- Step 1: Build new generation 0 from snapshot `base_old` -------------------------
        auto snap0 = resolve_snapshot(before, base_old);
        if (!snap0) {
            return std::unexpected(snap0.error());
        }
        std::vector<RebuildItem> gen0_items;
        gen0_items.reserve(snap0->files.size());
        std::uint64_t gen0_input_bytes = 0;
        for (const auto &lf : snap0->files) {
            const auto &se = before.entries[lf.global_entry];
            gen0_items.push_back(RebuildItem{
                std::string{lf.path}, lf.modified, lf.global_entry,
                PhysKey{lf.source_gen, se.frame, se.frame_offset, se.size}, std::nullopt});
            gen0_input_bytes = saturating_add(gen0_input_bytes, lf.size);
        }
        std::ranges::sort(gen0_items, {}, &RebuildItem::path);

        Addition add0;
        add0.directories = snap0->empty_directories;
        add0.added_time = *gen0_added_time;
        add0.note = options.note.empty() ? before.additions[base_old].note : options.note;
        add0.recovery = out_recovery[0];
        new_index.additions.push_back(std::move(add0));

        PackOptions gen0_pack = options;
        const codec::WipeAtEnd wipe0{gen0_pack.password};
        gen0_pack.format = format_version_2;
        gen0_pack.recipe = recipe_text(*gen0_recipe);
        gen0_pack.time_resolution_ns = exact_time_resolution_ns;
        gen0_pack.added_time = *gen0_added_time;
        gen0_pack.note = new_index.additions[0].note;
        gen0_pack.allow_empty = true;
        gen0_pack.password.reset(); // outer ArchiveOutput handles encryption

        auto gen0_jobs = pack_rebuilt_generation(*a, encrypted, target, *out, new_index,
                                                 *gen0_recipe, gen0_items, gen0_pack,
                                                 decode_threads, progress, leftover, stop);
        if (!gen0_jobs) {
            return std::unexpected(gen0_jobs.error());
        }

        // Populate phys_to_new from new generation 0's stored entries.
        for (std::uint32_t i = 0; i < gen0_items.size(); ++i) {
            const auto &item = gen0_items[i];
            const auto &ne = new_index.entries[i];
            const NewLoc loc{0, i, ne.size, ne.crc};
            phys_to_new.try_emplace(item.src_phys, loc);
            gen0_by_size_crc[{ne.size, ne.crc}].emplace_back(item.src_global_entry, loc);
        }

        // Helper: check if a deleted-before-base_old entry matches byte-for-byte any file in gen 0
        // (via (size, crc) filter + frame decode on hit).
        const auto find_gen0_byte_match =
            [&](std::uint32_t old_global_entry) -> std::expected<std::optional<NewLoc>, Error> {
            const auto &oe = before.entries[old_global_entry];
            if (oe.size == 0) {
                const auto it = gen0_by_size_crc.find({0, 0});
                if (it != gen0_by_size_crc.end() && !it->second.empty()) {
                    return it->second.front().second;
                }
                return std::nullopt;
            }
            const auto it = gen0_by_size_crc.find({oe.size, oe.crc});
            if (it == gen0_by_size_crc.end() || it->second.empty()) {
                return std::nullopt;
            }
            // Compare oe against candidate gen0 entries by decoding needed frames once.
            std::vector<char> wanted(before.frames.size(), 0);
            std::fill_n(wanted.begin() + oe.frame, oe.frames, char{1});
            std::set<std::uint32_t> cand_globals;
            for (const auto &[cg, _] : it->second) {
                cand_globals.insert(cg);
                const auto &ce = before.entries[cg];
                std::fill_n(wanted.begin() + ce.frame, ce.frames, char{1});
            }
            std::map<std::uint32_t, std::vector<std::byte>> decoded_map;
            const auto *first_e = before.entries.data();
            auto vr = visit_files(
                *a,
                [&](const Entry &e, std::span<const std::byte> bytes,
                    Piece) -> std::expected<void, Error> {
                    const auto ge = static_cast<std::uint32_t>(&e - first_e);
                    if (ge == old_global_entry || cand_globals.contains(ge)) {
                        auto &buf = decoded_map[ge];
                        buf.insert(buf.end(), bytes.begin(), bytes.end());
                    }
                    return {};
                },
                stop, {}, wanted, decode_options(1, options.memory_budget));
            if (!vr) {
                return std::unexpected(vr.error());
            }
            const auto &target_bytes = decoded_map[old_global_entry];
            for (const auto &[cg, loc] : it->second) {
                if (decoded_map[cg] == target_bytes) {
                    return loc;
                }
            }
            return std::nullopt;
        };

        // ---- Step 2: Process kept generations base_old + 1 .. G - 1 -------------------------
        const auto copy_decode_opts = decode_options(decode_threads, options.memory_budget);
        const VisitFile silent_visit = [](const Entry &, std::span<const std::byte>,
                                          Piece) -> std::expected<void, Error> { return {}; };

        for (std::uint32_t k = 1; k < keep_n; ++k) {
            if (stop.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "consolidate cancelled"});
            }
            const std::uint32_t old_g = base_old + k;
            const auto &old_gen = before.generations[old_g];
            const auto &old_add = before.additions[old_g];

            std::vector<CrossRef> remapped_refs;
            std::vector<RebuildItem> materialized;

            for (const auto &r : old_add.refs) {
                const auto &tgen = before.generations[r.target_gen];
                const auto t_global = tgen.first_file + r.target_entry;
                const auto &te = before.entries[t_global];
                const PhysKey pk{r.target_gen, te.frame, te.frame_offset, te.size};

                if (r.target_gen > base_old) {
                    // Points to another kept generation: remap target_gen & target_entry.
                    CrossRef nr = r;
                    nr.target_gen = r.target_gen - base_old;
                    nr.target_entry = old_entry_to_new[r.target_gen][r.target_entry];
                    remapped_refs.push_back(std::move(nr));
                } else if (const auto pit = phys_to_new.find(pk); pit != phys_to_new.end()) {
                    // Content already stored in new gen 0 (or materialized in an earlier kept gen).
                    CrossRef nr = r;
                    nr.target_gen = pit->second.gen;
                    nr.target_entry = pit->second.entry_idx;
                    remapped_refs.push_back(std::move(nr));
                } else {
                    // Try byte-for-byte match against new gen 0 (independent copy with same bytes).
                    auto matched = find_gen0_byte_match(t_global);
                    if (!matched) {
                        return std::unexpected(matched.error());
                    }
                    if (*matched) {
                        phys_to_new.try_emplace(pk, **matched);
                        CrossRef nr = r;
                        nr.target_gen = (*matched)->gen;
                        nr.target_entry = (*matched)->entry_idx;
                        remapped_refs.push_back(std::move(nr));
                    } else {
                        // Resurrected file whose content was dropped before base_old: materialize!
                        materialized.push_back(
                            RebuildItem{r.path, r.modified, t_global, pk, std::nullopt});
                    }
                }
            }

            if (materialized.empty()) {
                // Untouched frames! Copy verbatim without recompressing via AdditionWriter::copy.
                const auto old_nfiles = old_gen.end_file - old_gen.first_file;
                old_entry_to_new[old_g].resize(old_nfiles);
                for (std::uint32_t i = 0; i < old_nfiles; ++i) {
                    old_entry_to_new[old_g][i] = i;
                    const auto ge = old_gen.first_file + i;
                    const auto &oe = before.entries[ge];
                    const PhysKey pk{old_g, oe.frame, oe.frame_offset, oe.size};
                    phys_to_new.try_emplace(pk, NewLoc{k, i, oe.size, oe.crc});
                }
                AdditionCopy part;
                part.generation = old_g;
                part.directories = old_add.directories;
                part.content_only = false;
                part.recovery = out_recovery[k];
                part.padded = out_padded(k);
                part.override_history = true;
                part.deleted_files = old_add.deleted_files;
                part.deleted_dirs = old_add.deleted_dirs;
                part.refs = std::move(remapped_refs);
                std::vector<AdditionCopy> one;
                one.push_back(std::move(part));
                if (auto r = writer.copy(*a, std::move(one), silent_visit, stop, copy_decode_opts);
                    !r) {
                    return std::unexpected(r.error());
                }
            } else {
                // Flush previous addition end and rebuild this generation with its own stored
                // files + materialized refs in strict byte order.
                if (auto r = writer.next(stop); !r) {
                    return std::unexpected(r.error());
                }
                out->next_addition(out_padded(k), out_recovery[k]);

                std::vector<RebuildItem> items = std::move(materialized);
                const auto old_nfiles = old_gen.end_file - old_gen.first_file;
                for (std::uint32_t i = 0; i < old_nfiles; ++i) {
                    const auto ge = old_gen.first_file + i;
                    const auto &oe = before.entries[ge];
                    items.push_back(RebuildItem{oe.path, oe.modified, ge,
                                                PhysKey{old_g, oe.frame, oe.frame_offset, oe.size},
                                                i});
                }
                std::ranges::sort(items, {}, &RebuildItem::path);
                std::ranges::sort(remapped_refs, {}, &CrossRef::path);

                Addition add_k;
                add_k.directories = old_add.directories;
                add_k.deleted_files = old_add.deleted_files;
                add_k.deleted_dirs = old_add.deleted_dirs;
                add_k.refs = std::move(remapped_refs);
                add_k.added_time = old_add.added_time;
                add_k.note = old_add.note;
                add_k.recovery = out_recovery[k];
                new_index.additions.push_back(std::move(add_k));

                PackOptions gk_pack;
                gk_pack.format = format_version_2;
                gk_pack.recipe = recipe_text(old_gen.recipe);
                gk_pack.jobs = options.jobs;
                gk_pack.memory_budget = options.memory_budget;
                gk_pack.memory_budget_percent = options.memory_budget_percent;
                gk_pack.time_resolution_ns = exact_time_resolution_ns;
                gk_pack.front_tables = !old_add.table_bytes.empty();
                gk_pack.added_time = old_add.added_time;
                gk_pack.note = old_add.note;
                gk_pack.allow_empty = true;

                auto gk_jobs = pack_rebuilt_generation(*a, encrypted, target, *out, new_index,
                                                       old_gen.recipe, items, gk_pack,
                                                       decode_threads, progress, leftover, stop);
                if (!gk_jobs) {
                    return std::unexpected(gk_jobs.error());
                }

                old_entry_to_new[old_g].resize(old_nfiles, 0);
                const auto new_first = new_index.generations.back().first_file;
                for (std::uint32_t i = 0; i < items.size(); ++i) {
                    const auto &ne = new_index.entries[new_first + i];
                    const NewLoc loc{k, i, ne.size, ne.crc};
                    if (items[i].old_entry_idx) {
                        old_entry_to_new[old_g][*items[i].old_entry_idx] = i;
                    }
                    phys_to_new.try_emplace(items[i].src_phys, loc);
                }
            }
        }

        // Set final `new_index.directories` to LiveEmptyDirs(last).
        if (keep_history) {
            if (auto ok = check_history_index(new_index); !ok) {
                return std::unexpected(ok.error());
            }
        } else {
            new_index.directories = snap0->empty_directories;
        }

        // Verify every kept snapshot matches the original snapshot before publication!
        const auto before_commit = [&](const Index &reread) -> std::expected<void, Error> {
            if (reread.history != keep_history || reread.generations.size() != keep_n) {
                return std::unexpected(Error{ErrorCode::integrity_error,
                                             "consolidate: rebuilt archive shape mismatch"});
            }
            if (!keep_history) {
                if (reread.entries.size() != snap0->files.size() ||
                    reread.directories != snap0->empty_directories) {
                    return std::unexpected(
                        Error{ErrorCode::integrity_error,
                              "consolidate: rebuilt archive differs from latest snapshot"});
                }
                for (std::size_t i = 0; i < snap0->files.size(); ++i) {
                    const auto &got = reread.entries[i];
                    const auto &want = snap0->files[i];
                    if (got.path != want.path || got.size != want.size || got.crc != want.crc ||
                        got.modified != want.modified) {
                        return std::unexpected(Error{ErrorCode::integrity_error,
                                                     "consolidate: file mismatch: " + got.path});
                    }
                }
                return {};
            }
            for (std::uint32_t k = 0; k < keep_n; ++k) {
                const auto old_snap = resolve_snapshot(before, base_old + k);
                const auto new_snap = resolve_snapshot(reread, k);
                if (!old_snap || !new_snap || old_snap->files.size() != new_snap->files.size() ||
                    old_snap->empty_directories != new_snap->empty_directories) {
                    return std::unexpected(
                        Error{ErrorCode::integrity_error,
                              "consolidate: snapshot mismatch at generation " + std::to_string(k)});
                }
                for (std::size_t i = 0; i < old_snap->files.size(); ++i) {
                    const auto &o = old_snap->files[i];
                    const auto &n = new_snap->files[i];
                    if (o.path != n.path || o.size != n.size || o.crc != n.crc ||
                        o.modified != n.modified) {
                        return std::unexpected(Error{ErrorCode::integrity_error,
                                                     "consolidate: file mismatch at generation " +
                                                         std::to_string(k) + ": " +
                                                         std::string{o.path}});
                    }
                }
            }
            return {};
        };

        const auto archive_bytes = finish_archive(*out, new_index, before_commit, progress, stop);
        if (!archive_bytes) {
            return std::unexpected(archive_bytes.error());
        }

        ConsolidateSummary s;
        s.generations_before = G;
        s.generations_after = keep_n;
        s.archive_bytes_before = opened.file_bytes;
        s.recipe_from_last =
            recipe_from_last_opt && *gen0_recipe == before.generations.back().recipe;
        s.packed.recipe = recipe_text(*gen0_recipe);
        s.packed.recipe_seed = encode_seed(*gen0_recipe);
        s.packed.given_seed = parse_seed_text(options.recipe);
        s.packed.files = new_index.entries.size();
        s.packed.empty_directories = new_index.directories.size();
        for (const auto &e : new_index.entries) {
            s.packed.split_files += e.frames > 1 ? 1 : 0;
        }
        s.packed.input_bytes = gen0_input_bytes;
        s.packed.archive_bytes = *archive_bytes;
        s.packed.frames = new_index.frames.size();
        for (const auto &f : new_index.frames) {
            s.packed.max_frame_raw_bytes = std::max(s.packed.max_frame_raw_bytes, f.raw);
        }
        for (const auto &ad : new_index.additions) {
            for (const auto tb : ad.table_bytes) {
                s.packed.front_table_bytes += tb;
            }
            s.packed.recovery_bytes += ad.recovery_bytes;
        }
        if (out->encrypted()) {
            s.packed.recovery_bytes = out->recovery_bytes();
        }
        s.packed.volumes = out->volumes();
        s.packed.max_frame_volumes = out->most_volumes(new_index);
        s.packed.jobs = std::move(*gen0_jobs);
        s.leftover = std::move(leftover);
        return s;
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory consolidating history archive"});
    }
}
} // namespace seedarc::experimental::solid
