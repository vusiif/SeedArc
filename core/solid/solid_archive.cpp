// SPDX-License-Identifier: GPL-3.0-or-later
// pack_tree, describe_archive and verify_archive (port plan P2): the research tool's streamed
// recipe-pack (research/tools/stream_pack.hpp) on core's input enumeration and safe output.
#include "seedarc/solid_archive.hpp"

#include "filesystem/input_tree.hpp"
#include "seedarc/archive_path.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/kind_probe.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/encode.hpp"
#include "solid/history.hpp"
#include "solid/input_source.hpp"
#include "solid/inspect.hpp"
#include "solid/layout.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/recovery.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace seedarc::experimental {
namespace {
using internal::InputEntry;
using internal::InputTree;
using solid::list_input;
using solid::Listing;
using solid::TreeFiles;

} // namespace

// In byte order the paths continuing "d/" follow "d/" directly, after any sibling that only
// extends the name.
std::vector<std::string> solid::empty_directories(std::vector<std::string> candidates,
                                                  const std::vector<std::string_view> &files) {
    std::ranges::sort(candidates);
    candidates.erase(std::ranges::unique(candidates).begin(), candidates.end());
    std::set<std::string_view> all{files.begin(), files.end()};
    all.insert(candidates.begin(), candidates.end());
    std::vector<std::string> empty;
    for (const auto &d : candidates) {
        const auto below = d + "/";
        const auto it = all.lower_bound(below);
        if (it == all.end() || !it->starts_with(below)) {
            empty.push_back(d);
        }
    }
    return empty;
}

namespace {
std::expected<void, Error> check_max_files(std::uint64_t max_files) {
    if (max_files == 0 || max_files > max_archive_files) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument,
                  "max_files must be between 1 and " + std::to_string(max_archive_files)});
    }
    return {};
}

std::expected<void, Error> check_time_resolution(std::uint32_t ns) {
    if (ns != default_time_resolution_ns && ns != exact_time_resolution_ns) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "time_resolution_ns must be 100 (the default) or 1"});
    }
    return {};
}

// The options that belong to one format version, for an archive of version `format`.
std::expected<void, Error> check_format_options(const PackOptions &options, std::uint32_t format) {
    const auto refuse = [](std::string what) {
        return std::unexpected(Error{ErrorCode::invalid_argument, std::move(what)});
    };
    if (format != solid::format_version && format != solid::format_version_2) {
        return refuse("the format version must be 1 or 2");
    }
    if (format == solid::format_version &&
        (options.front_tables || options.added_time || !options.note.empty() ||
         options.allow_empty || options.recovery)) {
        return refuse("front tables, an added time, a note, recovery data and empty archives need "
                      "format version 2");
    }
    if (!solid::valid_note(options.note)) {
        return refuse("the note must be UTF-8 of at most " + std::to_string(solid::max_note_bytes) +
                      " bytes");
    }
    if (options.padding && !options.password) {
        return refuse("padding belongs to encryption: it needs a password");
    }
    if (options.password) {
        if (format != solid::format_version_2) {
            return refuse("encryption needs format version 2");
        }
        if (auto r = solid::check_password_length(*options.password); !r) {
            return r;
        }
    }
    return {};
}

// `t` rounded down (towards the past, also before 1970) to a multiple of `step`. The few values
// within `step` of the int64 minimum, which have no multiple below them, round up instead.
std::int64_t round_time(std::int64_t t, std::uint32_t step) {
    const std::int64_t s = step;
    const auto below = ((t % s) + s) % s; // 0 .. s-1 whatever the sign of t
    if (t < std::numeric_limits<std::int64_t>::min() + below) {
        return t + (s - below);
    }
    return t - below;
}

} // namespace

std::expected<solid::Recipe, Error>
solid::with_small_blocks(Recipe recipe, const PackOptions &options, std::uint32_t format) {
    if (options.small_blocks) {
        recipe.fields.block = static_cast<std::uint8_t>(*options.small_blocks);
        if (!valid_recipe(recipe)) {
            return std::unexpected(Error{ErrorCode::invalid_argument, "not a small-block setting"});
        }
    }
    if (recipe.fields.block != block_none && format == format_version) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "small blocks need format version 2 (seed mapping revision "
                                     "7); version 1 archives hold revisions 4 to 6"});
    }
    if (recipe.fields.jpeg && format == format_version) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "photo recompression (/jpeg) needs format version 2 (seed "
                                     "mapping revision 9)"});
    }
    return recipe;
}

std::expected<SafeOutputFile, Error> solid::begin_output(const std::filesystem::path &output) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(output, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
    }
    auto directory = SafeOutputDirectory::open_existing(target.parent_path());
    if (!directory) {
        return std::unexpected(directory.error());
    }
    return directory->begin_file(solid::utf8(target.filename()));
}

// One generation at the end of `out`: its GEN record, then its frames. On entry the last
// generation of `index` has its recipe, grouping and file range, and index.entries from its first
// file on hold path, size, time and group; `source` reads those files in that order. Fills the
// generation's record offset, body and frame range, its frames, and its entries' frames and
// CRC32C values.
std::expected<JobsReport, Error>
solid::write_generation(const solid::ArchiveSink &out, solid::Index &index,
                        const solid::FileSource &source, const PackOptions &options,
                        solid::ProgressReporter &progress, std::stop_token stop,
                        const solid::PackHooks *research) {
    // Review 2026-12-14 R18: 0 would leave no budget at all, above 100 more than the memory there
    // is; refused before any file is read.
    if (!options.memory_budget &&
        (options.memory_budget_percent == 0 || options.memory_budget_percent > 100)) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "memory_budget_percent must be between 1 and 100"});
    }
    auto &gen = index.generations.back();
    const auto g = static_cast<std::uint32_t>(index.generations.size() - 1);
    const bool v2 = index.format == solid::format_version_2;
    gen.record_offset = out.bytes_written();
    if (!v2) {
        gen.body = solid::gen_body(gen.recipe, gen.grouping, gen.record_offset, g, gen.first_file);
    }
    // The layout and the encoder work on the generation's own entries in place (frame numbers
    // from 0 until the end below; REV-002 4.1 item 4: no second copy of them during encoding).
    const auto entries = std::span{index.entries}.subspan(gen.first_file);
    // The reads before layout (CRC32C and dedup comparisons) use --jobs threads, or one per core
    // (at most 16, each holding one or two 1 MiB buffers); their number never changes the bytes.
    const auto read_threads = std::clamp<std::size_t>(
        options.jobs.value_or(std::max(1U, std::thread::hardware_concurrency())), 1,
        solid::max_encode_jobs);
    auto plan = solid::plan_frames(entries, source, gen.grouping.groups(), gen.recipe.fields,
                                   read_threads, stop);
    if (!plan) {
        return std::unexpected(plan.error());
    }
    progress.end(); // preparing
    std::uint64_t raw_total = 0;
    for (const auto &f : *plan) {
        raw_total += f.raw; // checked: the frames hold the files once each
    }
    progress.begin(ProgressPhase::encoding, raw_total, entries.size());
    std::uint64_t stored = 0; // the rest repeat one of these (deduplication)
    for (const auto &f : *plan) {
        stored += f.segment ? (f.source_offset == 0 ? 1U : 0U) : f.members.size();
    }
    progress.add(0, entries.size() - stored);
    const auto base = index.frames.size();
    if (plan->size() > std::numeric_limits<std::uint32_t>::max() - base) {
        return std::unexpected(Error{ErrorCode::resource_limit, "too many frames for one archive"});
    }
    if (!v2) {
        if (auto r = out.append(solid::gen_record(gen.body)); !r) {
            return std::unexpected(r.error());
        }
    }
    gen.first_frame = static_cast<std::uint32_t>(base);
    index.frames.resize(base + plan->size());
    // Version 2: a hash per frame, and before each frame its front table when wanted.
    std::vector<std::uint32_t> piece_crc, jpeg_blocks;
    std::optional<solid::FrameFiles> frame_files;
    if (v2) {
        index.facts.resize(index.frames.size());
        auto &addition = index.additions.back();
        addition.added_time = options.added_time;
        addition.note = options.note;
        std::uint64_t bytes = 0; // add_entries checked the sum
        for (const auto &e : entries) {
            bytes += e.size;
        }
        if (auto ok = solid::check_content_size(index, plan->size()); !ok) {
            return std::unexpected(ok.error());
        }
        const bool large = bytes / solid::front_table_average >= entries.size();
        if (!entries.empty() && options.front_tables.value_or(large || options.volume_size)) {
            addition.table_bytes.resize(plan->size());
            frame_files.emplace(entries, 0, plan->size());
        }
    }
    std::uint64_t at = out.bytes_written();
    const solid::DeliverFrame deliver =
        [&](std::size_t f, std::span<const std::byte> encoded) -> std::expected<void, Error> {
        solid::Frame frame{at, encoded.size(), std::max<std::uint64_t>((*plan)[f].raw, 1),
                           (*plan)[f].group, g};
        if (v2) {
            auto facts =
                solid::frame_facts(gen.recipe.fields, frame.group, frame.raw, jpeg_blocks[f]);
            facts.sha256 = codec::sha256({encoded});
            if (frame_files) {
                // Every file of the frame has its CRC32C by now: the encoder set the members',
                // the layout the aliases'.
                const auto table =
                    solid::front_table_record(at, g, gen.recipe, 0, static_cast<std::uint32_t>(f),
                                              frame, facts, frame_files->of(f), piece_crc[f]);
                if (!table) {
                    return std::unexpected(table.error());
                }
                if (auto r = out.append(*table); !r) {
                    return r;
                }
                index.additions.back().table_bytes[f] = static_cast<std::uint32_t>(table->size());
                at += table->size();
                frame.offset = at;
            }
            index.facts[base + f] = facts;
        }
        index.frames[base + f] = frame;
        at += encoded.size();
        return out.append(encoded);
    };
    solid::EncodeOptions encode{options.jobs, options.memory_budget, options.memory_budget_percent};
    if (v2) {
        encode.recorded_dictionary = true;
        encode.piece_crc = &piece_crc;
        encode.jpeg_blocks = &jpeg_blocks;
    }
    encode.progress = &progress; // counts the frames
    if (research) {
        encode.lzma2_block_bytes = research->lzma2_block_bytes;
        encode.lzma2_block_threads = research->lzma2_block_threads;
    }
    auto jobs =
        solid::encode_frames(gen.recipe.fields, *plan, entries, source, encode, deliver, stop);
    if (!jobs) {
        return std::unexpected(jobs.error());
    }
    progress.end();
    gen.end_frame = static_cast<std::uint32_t>(index.frames.size());
    for (auto &e : entries) {
        e.frame += static_cast<std::uint32_t>(base);
    }
    return std::move(*jobs);
}

std::expected<JobsReport, Error>
solid::write_generation(ArchiveOutput &out, solid::Index &index, const solid::FileSource &source,
                        const PackOptions &options, solid::ProgressReporter &progress,
                        std::stop_token stop, const solid::PackHooks *research) {
    return write_generation(sink_of(out), index, source, options, progress, std::move(stop),
                            research);
}

solid::ArchiveSink solid::sink_of(ArchiveOutput &out) {
    return {[&out] { return out.bytes_written(); },
            [&out](std::span<const std::byte> bytes) { return out.append(bytes); },
            [&out](std::uint64_t offset, std::uint64_t size) { return out.read(offset, size); },
            [&out] { return out.scratch(); },
            [&out](const std::stop_token &stop) { return out.end_addition(stop); },
            [&out](bool padded, const RecoverySetting &recovery) {
                out.next_addition(padded, recovery);
            },
            out.encrypted()};
}

bool solid::same_contents(const Index &a, const Index &b) {
    return a.format == b.format && a.history == b.history && a.entries == b.entries &&
           a.frames == b.frames && a.directories == b.directories && a.facts == b.facts &&
           a.generations == b.generations && a.additions == b.additions;
}

namespace {
// The commit re-reads the whole file; only its start and end are reported.
std::expected<std::uint64_t, Error> publish(solid::ArchiveOutput &out, const solid::Index &index,
                                            const solid::ReadAt &read,
                                            solid::ProgressReporter &progress,
                                            std::stop_token stop) {
    const auto archive_bytes = out.file_bytes();
    progress.begin(ProgressPhase::checking, archive_bytes);
    if (auto r = out.commit(index, read, std::move(stop)); !r) {
        return std::unexpected(r.error());
    }
    progress.end();
    return archive_bytes;
}

// finish_archive for format version 2 (ADR-0030).
std::expected<std::uint64_t, Error> finish_version_2(
    solid::ArchiveOutput &out, solid::Index &index,
    const std::function<std::expected<void, Error>(const solid::Index &)> &before_commit,
    solid::ProgressReporter &progress, std::stop_token stop, const solid::ReadAt &old) {
    try {
        if (auto r = solid::write_addition_end(solid::sink_of(out), index, stop); !r) {
            return std::unexpected(r.error());
        }
        std::optional<solid::OpenedArchive> sealed;
        if (out.encrypted()) {
            auto opened = out.reopen(old);
            if (!opened) {
                return std::unexpected(opened.error());
            }
            sealed.emplace(std::move(*opened));
        }
        const solid::ReadAt read =
            sealed ? solid::reader_of(sealed->file)
                   : [&](std::uint64_t offset, std::uint64_t size) {
                         return offset < out.start() ? old(offset, size) : out.read(offset, size);
                     };
        const auto reread = sealed ? std::expected<solid::Index, Error>{sealed->file.index}
                                   : solid::read_index_v2(read, out.bytes_written());
        if (!reread) {
            return std::unexpected(reread.error());
        }
        if (!solid::same_contents(*reread, index)) {
            return std::unexpected(Error{ErrorCode::integrity_error, "written index differs"});
        }
        if (before_commit) {
            if (auto r = before_commit(*reread); !r) {
                return std::unexpected(r.error());
            }
        }
        return publish(out, index, read, progress, std::move(stop));
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory checking the written index"});
    }
}
} // namespace

// Trailer and footer after the last frame; the reader's own checks over what was written (the
// frames were checked as they were encoded or copied): footer, trailer, GEN records and the whole
// index, which must describe exactly the generations, files and frames above; the hook; then
// publication, the file re-read against the checksum of every byte appended. Returns the size.
std::expected<std::uint64_t, Error> solid::finish_archive(
    ArchiveOutput &out, solid::Index &index,
    const std::function<std::expected<void, Error>(const solid::Index &)> &before_commit,
    solid::ProgressReporter &progress, std::stop_token stop, const solid::ReadAt &old) {
    if (index.format == solid::format_version_2) {
        return finish_version_2(out, index, before_commit, progress, stop, old);
    }
    index.trailer_offset = out.bytes_written();
    auto tail = solid::tail(index);
    if (!tail) {
        return std::unexpected(tail.error());
    }
    if (auto r = out.append(*tail); !r) {
        return std::unexpected(r.error());
    }
    const auto archive_bytes = out.bytes_written();
    const auto written_footer = std::span<const std::byte>{*tail}.last(solid::footer_bytes);
    const auto footer = solid::parse_footer(written_footer, archive_bytes);
    if (!footer) {
        return std::unexpected(footer.error());
    }
    const auto stored =
        std::span<const std::byte>{*tail}.first(static_cast<std::size_t>(footer->trailer_size));
    if (footer->trailer_offset != index.trailer_offset || crc32c(stored) != footer->trailer_crc) {
        return std::unexpected(Error{ErrorCode::integrity_error, "written trailer does not check"});
    }
    // Reading the index back holds a second copy of it: out of memory is a refusal (REV-002 3.1
    // item 3), and nothing is published.
    try {
        auto raw = solid::decode_trailer(stored);
        if (!raw) {
            return std::unexpected(raw.error());
        }
        std::vector<std::vector<std::byte>> records;
        records.reserve(index.generations.size());
        for (const auto &g : index.generations) {
            records.push_back(solid::gen_record(g.body));
        }
        auto reread =
            solid::parse_index(solid::header(index.trailer_level), records, *raw, *footer);
        if (!reread) {
            return std::unexpected(reread.error());
        }
        if (reread->entries != index.entries || reread->frames != index.frames ||
            reread->directories != index.directories ||
            reread->trailer_level != index.trailer_level ||
            reread->generations != index.generations) {
            return std::unexpected(Error{ErrorCode::integrity_error, "written index differs"});
        }
        if (before_commit) {
            if (auto r = before_commit(*reread); !r) {
                return std::unexpected(r.error());
            }
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory checking the written index"});
    }
    return publish(out, index, {}, progress, stop);
}

namespace {
// The summary of generation `gen` of a written archive.
PackSummary summarize(const solid::Index &index, const solid::Generation &gen,
                      std::string_view given, std::uint64_t input_bytes,
                      std::uint64_t archive_bytes, JobsReport jobs) {
    PackSummary s;
    if (!index.additions.empty()) {
        s.recovery_bytes = index.additions.back().recovery_bytes;
    }
    s.recipe = solid::recipe_text(gen.recipe);
    s.recipe_seed = solid::encode_seed(gen.recipe);
    s.given_seed = solid::parse_seed_text(given);
    s.files = gen.end_file - gen.first_file;
    s.empty_directories = index.directories.size();
    for (auto i = gen.first_file; i < gen.end_file; ++i) {
        s.split_files += index.entries[i].frames > 1 ? 1 : 0;
    }
    s.input_bytes = input_bytes;
    s.archive_bytes = archive_bytes;
    s.frames = gen.end_frame - gen.first_frame;
    for (auto f = gen.first_frame; f < gen.end_frame; ++f) {
        s.max_frame_raw_bytes = std::max(s.max_frame_raw_bytes, index.frames[f].raw);
    }
    if (!index.additions.empty()) { // `gen` is the last one
        for (const auto bytes : index.additions.back().table_bytes) {
            s.front_table_bytes += bytes;
        }
    }
    s.jobs = std::move(jobs);
    return s;
}

// Entries for `files` from index.entries.size() on, grouped by `gen`, their times rounded to
// `time_step` nanoseconds; returns their total size.
std::expected<std::uint64_t, Error> add_entries(solid::Index &index, const solid::Generation &gen,
                                                const std::vector<InputEntry> &files,
                                                std::uint32_t time_step) {
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto &f = files[i];
        if (f.size > std::numeric_limits<std::uint64_t>::max() - total) {
            return std::unexpected(Error{ErrorCode::resource_limit, "input too large"});
        }
        total += f.size;
        solid::Entry e;
        e.path = f.path;
        e.size = f.size;
        e.modified = round_time(internal::unix_nanoseconds(f), time_step);
        e.group = gen.grouping.of(gen.recipe.plan.rule, f.path, f.size);
        index.entries.push_back(std::move(e));
    }
    return total;
}

std::vector<std::string_view> paths_of(const std::vector<InputEntry> &files) {
    std::vector<std::string_view> out;
    out.reserve(files.size());
    for (const auto &f : files) {
        out.emplace_back(f.path);
    }
    return out;
}

std::expected<void, Error> check_into(const std::string &into) {
    if (into.empty()) {
        return {};
    }
    if (auto ok = validate_archive_path(into); !ok) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a folder path for an archive: " + ok.error().message});
    }
    return {};
}

// The paths of `listing` moved below `into`: its directories in place, its files as a copy, since
// the originals are what the input trees open them by. One prefix for all keeps their order.
std::vector<InputEntry> move_below(const std::string &into, Listing &listing) {
    const auto prefix = into + "/";
    auto files = listing.files;
    for (auto &f : files) {
        f.path.insert(0, prefix);
    }
    for (auto &d : listing.directories) {
        d.insert(0, prefix);
    }
    return files;
}
} // namespace

solid::Grouping solid::grouping_of(const solid::Recipe &recipe,
                                   const std::vector<internal::InputEntry> &files,
                                   std::span<const std::uint8_t> routed) {
    std::map<std::string, std::uint64_t> key_bytes; // sizes summed; add_entries checks overflow
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (!routed.empty() && routed[i] != 0) {
            continue; // ADR-0022: stored files, and photos, do not compete for compressed group
                      // slots
        }
        const auto &f = files[i];
        auto &sum = key_bytes[solid::group_key(recipe.plan.rule, f.path, f.size)];
        sum = f.size > std::numeric_limits<std::uint64_t>::max() - sum
                  ? std::numeric_limits<std::uint64_t>::max()
                  : sum + f.size;
    }
    return solid::grouping_by_bytes(recipe.plan, key_bytes);
}

std::expected<std::vector<std::uint8_t>, Error> solid::probe_if_needed(PackSource &source,
                                                                       const solid::Recipe &recipe,
                                                                       const PackOptions &options,
                                                                       std::stop_token stop) {
    if (recipe.fields.store == solid::store_none && !recipe.fields.jpeg) {
        return std::vector<std::uint8_t>{};
    }
    if (!options.memory_budget &&
        (options.memory_budget_percent == 0 || options.memory_budget_percent > 100)) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "memory_budget_percent must be between 1 and 100"});
    }
    if (options.jobs && (*options.jobs < 1 || *options.jobs > solid::max_encode_jobs)) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "jobs must be between 1 and 16"});
    }
    const auto &rules = kind::builtin_ruleset();
    if (!rules) {
        return std::unexpected(rules.error());
    }
    const auto probe_threads = static_cast<unsigned>(std::clamp<std::size_t>(
        options.jobs.value_or(std::max(1U, std::thread::hardware_concurrency())), 1,
        solid::max_encode_jobs));
    std::uint64_t cache_budget = std::uint64_t{16} << 20;
    if (options.memory_budget) {
        cache_budget = *options.memory_budget / 8;
    } else if (const auto limit = solid::memory_limit_bytes()) {
        cache_budget = (*limit / 100 * options.memory_budget_percent) / 8;
    }
    auto found = source.probe_store(*rules, probe_threads, cache_budget, stop);
    if (!found) {
        return found;
    }
    const auto largest = solid::frame_limit(recipe.fields);
    if (options.on_probed) {
        std::uint64_t photos = 0, all = 0; // add_entries checked the sum
        for (std::size_t i = 0; i < found->size(); ++i) {
            const auto size = source.size(i);
            all += size;
            photos += (*found)[i] == solid::probed_jpeg && size <= largest ? size : 0;
        }
        options.on_probed(photos, all);
    }
    for (std::size_t i = 0; i < found->size(); ++i) {
        auto &f = (*found)[i];
        f = f == solid::probed_jpeg && recipe.fields.jpeg && source.size(i) <= largest
                ? solid::jpeg_group
            : f != solid::probed_other && recipe.fields.store != solid::store_none
                ? solid::store_group
                : std::uint8_t{0};
    }
    return found;
}

std::uint8_t solid::group_for(const solid::Generation &gen, std::span<const std::uint8_t> routed,
                              std::size_t i, std::string_view path, std::uint64_t size) {
    return !routed.empty() && routed[i] != 0 ? routed[i]
                                             : gen.grouping.of(gen.recipe.plan.rule, path, size);
}

namespace solid {
std::expected<PackSummary, Error> pack_tree_with(std::span<const std::filesystem::path> inputs,
                                                 const std::filesystem::path &output,
                                                 const PackOptions &options, const PackHooks &hooks,
                                                 std::stop_token stop) {
    const auto parsed = parse_recipe(options.recipe, options.format);
    if (!parsed) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a solid recipe (canonical text or 0x Seed value)"});
    }
    const auto recipe = with_small_blocks(*parsed, options, options.format);
    if (!recipe) {
        return std::unexpected(recipe.error());
    }
    if (options.next_name && options.volume_size) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "an archive in volumes cannot take another name"});
    }
    ProgressReporter progress{options.on_progress};
    progress.begin(ProgressPhase::preparing, 0);
    // The output first, which the enumeration below leaves out by identity when it lies inside
    // the input.
    auto out = ArchiveOutput::begin(output, options.volume_size, options.format);
    if (!out) {
        return std::unexpected(out.error());
    }
    if (options.next_name) {
        out->set_next_name(options.next_name);
    }
    if (auto ok = check_max_files(options.max_files); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_time_resolution(options.time_resolution_ns); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_into(options.into); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_format_options(options, options.format); !ok) {
        return std::unexpected(ok.error());
    }
    const auto recovery = choose_recovery(options.recovery, hooks.recovery, options.volume_size);
    if (!recovery) {
        return std::unexpected(recovery.error());
    }
    auto listing = hooks.files != nullptr
                       ? std::expected<Listing, Error>{std::in_place}
                       : list_input(inputs, &out->identity(), options.max_files, stop);
    if (!listing) {
        return std::unexpected(listing.error());
    }
    if (hooks.files != nullptr) {
        listing->files = hooks.files->files();
        listing->directories = hooks.directories;
    }
    std::vector<InputEntry> moved;
    if (!options.into.empty()) {
        moved = move_below(options.into, *listing);
    }
    const auto &files = options.into.empty() ? listing->files : moved; // as stored
    auto directories = solid::empty_directories(std::move(listing->directories), paths_of(files));
    if (files.empty() && directories.empty() && !options.allow_empty) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "the input is empty"});
    }
    if (files.size() + directories.size() > options.max_files) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "input has more than " + std::to_string(options.max_files) +
                                         " files and empty directories"});
    }
    Index index;
    index.format = options.format;
    index.history = hooks.history;
    index.trailer_level = trailer_level(*recipe); // part of the recipe (strict Seed)
    Generation gen;
    gen.recipe = *recipe;
    gen.end_file = static_cast<std::uint32_t>(files.size());
    index.generations.push_back(gen);
    const auto input_bytes =
        add_entries(index, index.generations.back(), files, options.time_resolution_ns);
    if (!input_bytes) {
        return std::unexpected(input_bytes.error());
    }
    index.directories = std::move(directories);
    if (index.format == format_version_2) {
        auto &addition = index.additions.emplace_back();
        addition.directories = index.directories;
        addition.recovery = *recovery;
    }
    if (listing->named || !options.into.empty()) {
        if (auto ok = check_paths(index); !ok) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "the inputs' paths clash: " + ok.error().message});
        }
    }
    TreeFiles listed{listing->trees, listing->files, listing->owner};
    PackSource &source = hooks.files != nullptr ? static_cast<PackSource &>(*hooks.files) : listed;
    auto store_flags = probe_if_needed(source, *recipe, options, stop);
    if (!store_flags) {
        return std::unexpected(store_flags.error());
    }
    auto &active_gen = index.generations.back();
    active_gen.grouping = grouping_of(*recipe, files, *store_flags);
    for (std::size_t i = 0; i < files.size(); ++i) {
        index.entries[i].group =
            group_for(active_gen, *store_flags, i, files[i].path, files[i].size);
    }
    if (hooks.adjust) {
        if (auto r = hooks.adjust(index); !r) {
            return std::unexpected(r.error());
        }
    }
    if (options.password) {
        if (auto r = out->encrypt(*options.password, options.padding.value_or(false), *recovery,
                                  hooks.encrypt);
            !r) {
            return std::unexpected(r.error());
        }
    }
    // header | GEN record | frames as they are encoded | trailer | footer (version 2: no GEN
    // record, and the addition's own records at the end)
    if (auto r = out->append(index.format == format_version_2 ? header_v2()
                                                              : header(index.trailer_level));
        !r) {
        return std::unexpected(r.error());
    }
    auto jobs = write_generation(*out, index, source, options, progress, stop, &hooks);
    if (!jobs) {
        return std::unexpected(jobs.error());
    }
    const auto archive_bytes =
        solid::finish_archive(*out, index, hooks.before_commit, progress, stop);
    if (!archive_bytes) {
        return std::unexpected(archive_bytes.error());
    }
    auto summary = summarize(index, index.generations.back(), options.recipe, *input_bytes,
                             *archive_bytes, std::move(*jobs));
    if (out->encrypted()) {
        summary.recovery_bytes = out->recovery_bytes();
    }
    summary.volumes = out->volumes();
    summary.max_frame_volumes = out->most_volumes(index);
    return summary;
}
} // namespace solid

std::expected<PackSummary, Error> pack_tree(std::span<const std::filesystem::path> inputs,
                                            const std::filesystem::path &output,
                                            const PackOptions &options, std::stop_token stop) {
    return solid::pack_tree_with(inputs, output, options, {}, stop);
}

std::expected<PackSummary, Error> pack_tree(const std::filesystem::path &input,
                                            const std::filesystem::path &output,
                                            const PackOptions &options, std::stop_token stop) {
    return pack_tree(std::span{&input, 1}, output, options, stop);
}

namespace {
// append_tree's writing: the old archive's bytes, then the new generation and the end. Encrypted,
// every addition gets a segment of its own again.
std::expected<solid::Appended, Error>
copy_and_append(solid::OpenedArchive &opened, solid::ArchiveOutput &out, solid::Index &index,
                const solid::FileSource &source, const PackOptions &options,
                solid::ProgressReporter &progress, std::stop_token stop) {
    auto &old = opened.file;
    const auto &before = old.index;
    const bool v2 = before.format == solid::format_version_2;
    // header | the old GEN records and frames, copied once each frame decodes and its files check
    // | the new GEN record | its frames | trailer | footer
    // Version 2 keeps every old byte: the records between the frames are copied from the file.
    const auto read_old = solid::reader_of(old);
    if (!v2) {
        if (auto r = out.append(solid::header(index.trailer_level)); !r) {
            return std::unexpected(r.error());
        }
    }
    std::size_t addition = 0; // of version 2, being copied
    const auto copy_up_to = [&](std::uint64_t end) -> std::expected<void, Error> {
        while (out.bytes_written() < end) {
            const auto at = out.bytes_written();
            const auto addition_ends = solid::addition_end(before.additions[addition]);
            const auto bytes =
                read_old(at, std::min({end - at, addition_ends - at, std::uint64_t{1} << 20}));
            if (!bytes) {
                return std::unexpected(bytes.error());
            }
            if (auto r = out.append(*bytes); !r) {
                return r;
            }
            if (out.bytes_written() == addition_ends) { // never within or behind a frame
                if (auto r = out.end_addition(stop); !r) {
                    return r;
                }
                ++addition;
                out.next_addition(addition < before.additions.size()
                                      ? opened.padded(addition)
                                      : options.padding.value_or(opened.padded(addition - 1)),
                                  index.additions[addition].recovery);
            }
        }
        return {};
    };
    std::size_t next_record = 0;
    const auto records_up_to = [&](std::size_t frame) -> std::expected<void, Error> {
        while (next_record < before.generations.size() &&
               before.generations[next_record].first_frame <= frame) {
            const auto &g = before.generations[next_record];
            if (out.bytes_written() != g.record_offset) {
                return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
            }
            if (auto r = out.append(solid::gen_record(g.body)); !r) {
                return r;
            }
            ++next_record;
        }
        return {};
    };
    const solid::VisitStored copy =
        [&](std::size_t f, std::span<const std::byte> stored) -> std::expected<void, Error> {
        if (auto r = v2 ? copy_up_to(before.frames[f].offset) : records_up_to(f); !r) {
            return r;
        }
        if (out.bytes_written() != before.frames[f].offset) {
            return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
        }
        return out.append(stored);
    };
    const solid::VisitFile nothing = [](const solid::Entry &, std::span<const std::byte>,
                                        solid::Piece) -> std::expected<void, Error> { return {}; };
    // One decoding thread (the default), so `copy` may read the archive too.
    if (auto r = solid::visit_archive(old, nothing, stop, copy); !r) {
        return std::unexpected(r.error());
    }
    const auto old_end = v2 ? old.size : before.trailer_offset;
    if (auto r = v2 ? copy_up_to(old_end) : records_up_to(std::numeric_limits<std::size_t>::max());
        !r) {
        return std::unexpected(r.error());
    }
    if (out.bytes_written() != old_end) {
        return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
    }
    auto jobs = solid::write_generation(out, index, source, options, progress, stop);
    if (!jobs) {
        return std::unexpected(jobs.error());
    }
    const auto archive_bytes = solid::finish_archive(out, index, {}, progress, stop, read_old);
    if (!archive_bytes) {
        return std::unexpected(archive_bytes.error());
    }
    return solid::Appended{std::move(*jobs), *archive_bytes,
                           out.encrypted() ? std::optional{out.recovery_bytes()} : std::nullopt};
}
} // namespace

std::expected<AppendSummary, Error> append_tree(const std::filesystem::path &archive,
                                                const std::filesystem::path &input,
                                                const std::filesystem::path &output,
                                                const PackOptions &options, std::stop_token stop) {
    return append_tree(archive, std::span{&input, 1}, output, options, stop);
}

std::expected<AppendSummary, Error> append_tree(const std::filesystem::path &archive,
                                                std::span<const std::filesystem::path> inputs,
                                                const std::filesystem::path &output,
                                                const PackOptions &options, std::stop_token stop) {
    solid::ProgressReporter progress{options.on_progress};
    progress.begin(ProgressPhase::preparing, 0); // the old frames' copy included
    auto old = solid::open_with_password(archive, options.password); // every index check
    if (!old) {
        return std::unexpected(old.error());
    }
    const auto &before = old->file.index;
    const auto recipe = solid::check_append(before, options, old->locked != nullptr);
    if (!recipe) {
        return std::unexpected(recipe.error());
    }
    auto out = solid::ArchiveOutput::begin(output, options.volume_size, before.format);
    if (!out) {
        return std::unexpected(out.error());
    }
    std::uint32_t spanned = 0;
    auto summary = solid::append_with(
        before, old->file_bytes, *recipe, inputs, options, std::span{&out->identity(), 1}, stop,
        [&](solid::Index &index,
            const solid::FileSource &source) -> std::expected<solid::Appended, Error> {
            if (old->locked) {
                if (auto r = out->encrypt(*options.password, old->padded(0),
                                          before.additions.front().recovery,
                                          {old->locked->archive.cost()});
                    !r) {
                    return std::unexpected(r.error());
                }
            }
            auto r = copy_and_append(*old, *out, index, source, options, progress, stop);
            spanned = out->most_volumes(index);
            return r;
        });
    if (summary) {
        summary->added.volumes = out->volumes();
        summary->added.max_frame_volumes = spanned;
    }
    return summary;
}

std::expected<solid::Recipe, Error>
solid::check_append(const Index &before, const PackOptions &options, bool encrypted) {
    if (before.history) {
        return std::unexpected(refuse_history_append());
    }
    if (before.generations.size() >= solid::max_generations) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "the archive already has " +
                                         std::to_string(solid::max_generations) + " generations"});
    }
    const auto chosen = options.recipe.empty() ? std::optional{before.generations.back().recipe}
                                               : solid::parse_recipe(options.recipe, before.format);
    if (!chosen) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a solid recipe (canonical text or 0x Seed value)"});
    }
    if (auto ok = check_max_files(options.max_files); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_time_resolution(options.time_resolution_ns); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_into(options.into); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_encryption_options(encrypted, options.password, options.padding); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_format_options(options, before.format); !ok) {
        return std::unexpected(ok.error());
    }
    return solid::with_small_blocks(*chosen, options, before.format);
}

std::expected<AppendSummary, Error>
solid::append_with(const Index &before, std::uint64_t old_bytes, const Recipe &recipe,
                   std::span<const std::filesystem::path> inputs, const PackOptions &options,
                   std::span<const ObjectId> skip, std::stop_token stop,
                   const WriteAppended &write) {
    const bool from_last = options.recipe.empty();
    const bool v2 = before.format == solid::format_version_2;
    auto listing = list_input(inputs, &skip.front(), options.max_files, stop);
    if (!listing) {
        return std::unexpected(listing.error());
    }
    if (skip.size() > 1) {
        std::size_t kept = 0;
        for (std::size_t i = 0; i < listing->files.size(); ++i) {
            if (!std::ranges::contains(skip, listing->files[i].id)) {
                if (kept != i) {
                    listing->files[kept] = std::move(listing->files[i]);
                    listing->owner[kept] = listing->owner[i];
                }
                ++kept;
            }
        }
        listing->files.resize(kept);
        listing->owner.resize(kept);
    }
    std::vector<InputEntry> moved;
    if (!options.into.empty()) {
        moved = move_below(options.into, *listing);
    }
    const auto &files = options.into.empty() ? listing->files : moved; // as stored
    if (files.empty() && !v2) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "nothing to append: the input holds no files"});
    }
    {
        std::set<std::string_view> held;
        for (const auto &e : before.entries) {
            held.insert(e.path);
        }
        for (const auto &f : files) {
            if (held.contains(f.path)) {
                return std::unexpected(
                    Error{ErrorCode::output_conflict, "already in the archive: " + f.path});
            }
        }
    }
    solid::Index index = before; // generations, entries and frames stay as they are
    {
        auto paths = paths_of(files);
        for (const auto &e : before.entries) {
            paths.emplace_back(e.path);
        }
        auto candidates = before.directories;
        candidates.insert(candidates.end(), listing->directories.begin(),
                          listing->directories.end());
        index.directories = solid::empty_directories(std::move(candidates), paths);
    }
    if (v2) { // the addition lists the empty directories it brings
        const auto recovery = choose_recovery(options.recovery, before.additions.back().recovery,
                                              options.volume_size);
        if (!recovery) {
            return std::unexpected(recovery.error());
        }
        solid::Addition addition;
        addition.recovery = *recovery;
        std::ranges::set_difference(index.directories, before.directories,
                                    std::back_inserter(addition.directories));
        if (files.empty() && addition.directories.empty()) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "nothing to append: the input holds nothing new"});
        }
        index.additions.push_back(std::move(addition));
    }
    const auto total = before.entries.size() + files.size();
    if (total + index.directories.size() > options.max_files) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "the archive would have more than " +
                                                 std::to_string(options.max_files) +
                                                 " files and empty directories"});
    }
    solid::Generation gen;
    gen.recipe = recipe;
    gen.first_file = static_cast<std::uint32_t>(before.entries.size());
    gen.end_file = static_cast<std::uint32_t>(total);
    index.generations.push_back(gen);
    index.trailer_level = solid::trailer_level(recipe); // the last generation's
    const auto input_bytes =
        add_entries(index, index.generations.back(), files, options.time_resolution_ns);
    if (!input_bytes) {
        return std::unexpected(input_bytes.error());
    }
    // The old and new files together (review 2026-12-14 R12): their sizes within 2^64, and the
    // index so far within the trailer limit; the new frames are counted when the trailer is
    // written.
    if (auto ok = solid::check_index_limits(index); !ok) {
        return std::unexpected(ok.error());
    }
    // Clashes the exact-path test above cannot see (case, a file where the archive has a
    // directory), before anything is written.
    if (auto ok = solid::check_paths(index); !ok) {
        return std::unexpected(
            Error{ErrorCode::output_conflict,
                  "the new files clash with the archive's paths: " + ok.error().message});
    }
    TreeFiles source{listing->trees, listing->files, listing->owner};
    auto store_flags = solid::probe_if_needed(source, recipe, options, stop);
    if (!store_flags) {
        return std::unexpected(store_flags.error());
    }
    auto &active_gen = index.generations.back();
    // Version 2: an addition without files has no grouping worth keeping.
    const auto &last_gen = before.generations.back();
    const bool keep_grouping = from_last && !(v2 && last_gen.first_file == last_gen.end_file);
    active_gen.grouping =
        keep_grouping ? last_gen.grouping : solid::grouping_of(recipe, files, *store_flags);
    for (std::size_t i = 0; i < files.size(); ++i) {
        index.entries[active_gen.first_file + i].group =
            solid::group_for(active_gen, *store_flags, i, files[i].path, files[i].size);
    }

    auto written = write(index, source);
    if (!written) {
        return std::unexpected(written.error());
    }
    AppendSummary s;
    s.generation = static_cast<std::uint32_t>(index.generations.size() - 1);
    s.recipe_from_last = from_last && recipe == last_gen.recipe;
    s.added = summarize(index, index.generations.back(), options.recipe, *input_bytes,
                        written->archive_bytes, std::move(written->jobs));
    s.added.recovery_bytes = written->recovery_bytes.value_or(s.added.recovery_bytes);
    s.old_archive_bytes = old_bytes;
    return s;
}

} // namespace seedarc::experimental
