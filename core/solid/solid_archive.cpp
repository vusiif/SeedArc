// SPDX-License-Identifier: GPL-3.0-or-later
// pack_tree, describe_archive and verify_archive (port plan P2): the research tool's streamed
// recipe-pack (research/tools/stream_pack.hpp) on core's input enumeration and safe output.
#include "seedarc/solid_archive.hpp"

#include "filesystem/input_tree.hpp"
#include "seedarc/archive_path.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/container.hpp"
#include "solid/decode.hpp"
#include "solid/encode.hpp"
#include "solid/inspect.hpp"
#include "solid/layout.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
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

constexpr std::size_t read_chunk = std::size_t{1} << 20;

Error input_changed(const std::string &path) {
    return {ErrorCode::io_error, "input changed while packing: " + path};
}

// The listed files, each read through the input tree it was listed from (each open re-checks the
// enumerated identity, size and last-write time; each complete read confirms the file did not
// change). Every read borrows a directory cache of that tree (P5), so the threads reading
// consecutive files of one directory do not reopen its path; there are never more caches than
// concurrent reads (two for a comparison).
class TreeFiles final : public solid::FileSource {
  public:
    // Throws std::bad_alloc only for the per-tree cache lists (one entry per input).
    TreeFiles(std::span<const InputTree> trees, const std::vector<InputEntry> &files,
              const std::vector<std::uint32_t> &owner)
        : trees_(trees), files_(files), owner_(owner), idle_(trees.size()) {}

    std::uint64_t size(std::size_t i) const override { return files_[i].size; }

    std::expected<std::uint32_t, Error> crc(std::size_t i) const override {
        Crc32c c;
        Lease cache{*this, owner_[i]};
        auto r = chunks(i, cache.get(), [&](std::span<const std::byte> piece) { c.update(piece); });
        if (!r) {
            return std::unexpected(r.error());
        }
        return c.value();
    }

    std::expected<bool, Error> same(std::size_t i, std::size_t j) const override {
        if (files_[i].size != files_[j].size) {
            return false;
        }
        Lease cache{*this, owner_[i]};
        Lease other_cache{*this, owner_[j]};
        auto other = tree_of(j).open_file(files_[j], other_cache.get());
        if (!other) {
            return std::unexpected(other.error());
        }
        std::vector<std::byte> theirs;
        try {
            theirs.resize(read_chunk);
        } catch (const std::bad_alloc &) {
            return std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
        }
        bool equal = true;
        std::optional<Error> failure;
        auto r = chunks(i, cache.get(), [&](std::span<const std::byte> mine) {
            if (!equal || failure) {
                return;
            }
            const auto got = other->read(std::span{theirs}.first(mine.size()));
            if (!got || *got != mine.size()) {
                failure = got ? input_changed(files_[j].path) : got.error();
                return;
            }
            equal = std::ranges::equal(mine, std::span<const std::byte>{theirs}.first(mine.size()));
        });
        if (!r) {
            return std::unexpected(r.error());
        }
        if (failure) {
            return std::unexpected(*failure);
        }
        if (equal) {
            if (auto unchanged = other->confirm_unchanged(); !unchanged) {
                return std::unexpected(unchanged.error());
            }
        }
        return equal;
    }

    std::expected<std::uint32_t, Error> append(std::size_t i, std::uint64_t offset,
                                               std::uint64_t length,
                                               std::optional<std::uint32_t> expected,
                                               std::vector<std::byte> &joined) const override {
        const auto &f = files_[i];
        if (offset > f.size || length > f.size - offset) {
            return std::unexpected(Error{ErrorCode::invalid_argument, "read outside the file"});
        }
        auto file = [&] {
            Lease cache{*this, owner_[i]};
            return tree_of(i).open_file(f, cache.get());
        }();
        if (!file) {
            return std::unexpected(file.error());
        }
        if (offset != 0) {
            if (auto moved = file->seek(offset); !moved) {
                return std::unexpected(moved.error());
            }
        }
        const auto at = joined.size();
        joined.resize(at + static_cast<std::size_t>(length));
        const auto target = std::span{joined}.subspan(at);
        const auto got = file->read(target);
        if (!got) {
            return std::unexpected(got.error());
        }
        if (*got != target.size()) {
            return std::unexpected(input_changed(f.path));
        }
        // A piece that ends before the end of the file checks the file's size and time; the
        // last piece (or the whole file) also checks that nothing follows.
        auto unchanged = offset + length == f.size ? file->confirm_unchanged()
                                                   : file->confirm_same_metadata();
        if (!unchanged) {
            return std::unexpected(unchanged.error());
        }
        const auto crc = crc32c(target);
        if (expected && crc != *expected) {
            return std::unexpected(input_changed(f.path));
        }
        return crc;
    }

  private:
    const InputTree &tree_of(std::size_t i) const { return trees_[owner_[i]]; }

    // A cache of one tree taken from its idle ones (or a new one) and given back when the read is
    // done (a cache holds the directories of one tree only).
    class Lease {
      public:
        Lease(const TreeFiles &owner, std::uint32_t tree)
            : owner_(owner), tree_(tree), cache_(owner.take(tree)) {}
        Lease(const Lease &) = delete;
        Lease &operator=(const Lease &) = delete;
        ~Lease() { owner_.give(tree_, std::move(cache_)); }
        // Null only when no memory was left for a new cache: the open then works uncached.
        [[nodiscard]] internal::DirectoryCache *get() const noexcept { return cache_.get(); }

      private:
        const TreeFiles &owner_;
        std::uint32_t tree_;
        std::unique_ptr<internal::DirectoryCache> cache_;
    };

    std::unique_ptr<internal::DirectoryCache> take(std::uint32_t tree) const noexcept {
        try {
            std::lock_guard lock(mutex_);
            auto &idle = idle_[tree];
            if (!idle.empty()) {
                auto cache = std::move(idle.back());
                idle.pop_back();
                return cache;
            }
            return std::make_unique<internal::DirectoryCache>();
        } catch (...) {
            return nullptr;
        }
    }

    void give(std::uint32_t tree, std::unique_ptr<internal::DirectoryCache> cache) const noexcept {
        if (!cache) {
            return;
        }
        try {
            std::lock_guard lock(mutex_);
            idle_[tree].push_back(std::move(cache));
        } catch (...) {
            // dropped: its handles close here
        }
    }

    template <class Each>
    std::expected<void, Error> chunks(std::size_t i, internal::DirectoryCache *cache,
                                      Each &&each) const {
        const auto &f = files_[i];
        auto file = tree_of(i).open_file(f, cache);
        if (!file) {
            return std::unexpected(file.error());
        }
        std::vector<std::byte> buffer;
        try {
            buffer.resize(static_cast<std::size_t>(
                std::min<std::uint64_t>(read_chunk, std::max<std::uint64_t>(f.size, 1))));
        } catch (const std::bad_alloc &) {
            return std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
        }
        for (std::uint64_t left = f.size; left > 0;) {
            const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(left, buffer.size()));
            const auto got = file->read(std::span{buffer}.first(n));
            if (!got) {
                return std::unexpected(got.error());
            }
            if (*got != n) {
                return std::unexpected(input_changed(f.path));
            }
            each(std::span<const std::byte>{buffer}.first(n));
            left -= n;
        }
        return file->confirm_unchanged();
    }

    std::span<const InputTree> trees_;
    const std::vector<InputEntry> &files_;
    const std::vector<std::uint32_t> &owner_; // owner_[i]: the tree files_[i] was listed from
    mutable std::mutex mutex_;
    mutable std::vector<std::vector<std::unique_ptr<internal::DirectoryCache>>> idle_; // per tree
};

std::string utf8(const std::filesystem::path &p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char *>(u.data()), u.size()};
}

// The opened inputs and the regular files and directories they hold: files in plain UTF-8 byte
// order of their archive paths (the recipe's order, not archive_path_less), directories in byte
// order. One directory alone is stored as its contents, the paths below it (as before multiple
// inputs). A single file, or each of several inputs, is stored under its own name: a file as that
// name, a directory's contents below "name/" with the directory itself listed (kept when empty).
// `named` says which; with names, solid::check_paths must still check the merged paths (two
// inputs of one name, names differing in case only).
struct Listing {
    std::vector<InputTree> trees;
    std::vector<InputEntry> files;
    std::vector<std::uint32_t> owner;     // owner[i]: the tree files[i] is read from
    std::vector<std::string> directories; // every directory, the roots of named inputs included
    bool named = false;
};

std::expected<Listing, Error> list_input(std::span<const std::filesystem::path> inputs,
                                         const ObjectId *skip, std::uint64_t max_files,
                                         std::stop_token stop) {
    if (inputs.empty()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "no input given"});
    }
    // Directories included; files are checked by the callers. The bound is shared by all inputs.
    const std::uint64_t max_entries = 2 * max_files;
    if (inputs.size() > max_entries) {
        return std::unexpected(Error{ErrorCode::resource_limit, "too many inputs"});
    }
    Listing out;
    std::vector<std::pair<InputEntry, std::uint32_t>> files;
    try {
        out.trees.reserve(inputs.size());
        for (const auto &input : inputs) {
            auto tree = InputTree::open(input);
            if (!tree) {
                return std::unexpected(tree.error());
            }
            out.trees.push_back(std::move(*tree));
        }
        out.named = out.trees.size() > 1 || !out.trees.front().is_directory();
        // Every input's name before any walk: a nameless one (a drive root) is refused at once,
        // and so are two inputs of the same name or names differing only in case (review
        // 2026-12-14 R16: two directories "dir" were merged when their files did not collide).
        std::vector<std::string> prefixes(out.trees.size());
        std::vector<PathEntry> names;
        for (std::size_t t = 0; out.named && t < out.trees.size(); ++t) {
            auto name = out.trees[t].root_name();
            if (!name) {
                return std::unexpected(name.error());
            }
            names.push_back({*name, out.trees[t].is_directory()});
            if (out.trees[t].is_directory()) {
                out.directories.push_back(*name);
                prefixes[t] = std::move(*name) + "/";
            }
        }
        if (names.size() > 1) {
            PathLimits limits;
            limits.max_entries = names.size();
            limits.max_metadata_bytes = std::numeric_limits<std::size_t>::max();
            if (auto ok = validate_manifest_paths(names, limits); !ok) {
                return std::unexpected(Error{ErrorCode::invalid_argument,
                                             "the inputs' paths clash: " + ok.error().message});
            }
        }
        std::uint64_t listed_entries = 0;
        for (std::uint32_t t = 0; t < out.trees.size(); ++t) {
            const auto &tree = out.trees[t];
            const auto &prefix = prefixes[t];
            internal::InputLimits limits;
            limits.max_index_bytes = std::numeric_limits<std::uint64_t>::max(); // trailer bounds it
            limits.max_entries = max_entries - listed_entries;
            limits.max_total_output = std::numeric_limits<std::uint64_t>::max(); // sums are checked
            auto listed = tree.enumerate(limits, skip, stop);
            if (!listed) {
                return std::unexpected(listed.error());
            }
            listed_entries += listed->size();
            for (auto &entry : *listed) {
                if (entry.components.empty()) {
                    if (entry.directory) {
                        continue; // a directory root itself
                    }
                    // A file root: its path is its own name already.
                } else {
                    entry.path.insert(0, prefix);
                }
                if (entry.directory) {
                    out.directories.push_back(std::move(entry.path));
                    continue;
                }
                files.emplace_back(std::move(entry), t);
            }
        }
        std::ranges::sort(files, {}, [](const auto &f) -> const std::string & { return f.first.path; });
        out.files.reserve(files.size());
        out.owner.reserve(files.size());
        for (auto &[entry, t] : files) {
            out.files.push_back(std::move(entry));
            out.owner.push_back(t);
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory listing the input"});
    }
    std::ranges::sort(out.directories);
    return out;
}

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
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "max_files must be between 1 and " +
                                         std::to_string(max_archive_files)});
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
    return directory->begin_file(utf8(target.filename()));
}

namespace {

// One generation at the end of `out`: its GEN record, then its frames. On entry the last
// generation of `index` has its recipe, grouping and file range, and index.entries from its first
// file on hold path, size, time and group; `source` reads those files in that order. Fills the
// generation's record offset, body and frame range, its frames, and its entries' frames and
// CRC32C values.
std::expected<JobsReport, Error> write_generation(SafeOutputFile &out, solid::Index &index,
                                                  const solid::FileSource &source,
                                                  const PackOptions &options,
                                                  solid::ProgressReporter &progress,
                                                  std::stop_token stop,
                                                  const solid::PackHooks *research = nullptr) {
    // Review 2026-12-14 R18: 0 would leave no budget at all, above 100 more than the memory there
    // is; refused before any file is read.
    if (!options.memory_budget &&
        (options.memory_budget_percent == 0 || options.memory_budget_percent > 100)) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "memory_budget_percent must be between 1 and 100"});
    }
    auto &gen = index.generations.back();
    const auto g = static_cast<std::uint32_t>(index.generations.size() - 1);
    gen.record_offset = out.bytes_written();
    gen.body = solid::gen_body(gen.recipe, gen.grouping, gen.record_offset, g, gen.first_file);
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
    progress.begin(ProgressPhase::encoding, raw_total);
    const auto base = index.frames.size();
    if (plan->size() > std::numeric_limits<std::uint32_t>::max() - base) {
        return std::unexpected(Error{ErrorCode::resource_limit, "too many frames for one archive"});
    }
    if (auto r = out.append(solid::gen_record(gen.body)); !r) {
        return std::unexpected(r.error());
    }
    gen.first_frame = static_cast<std::uint32_t>(base);
    index.frames.resize(base + plan->size());
    std::uint64_t at = out.bytes_written();
    const solid::DeliverFrame deliver = [&](std::size_t f, std::span<const std::byte> encoded)
        -> std::expected<void, Error> {
        index.frames[base + f] = {at, encoded.size(), std::max<std::uint64_t>((*plan)[f].raw, 1),
                                  (*plan)[f].group, g};
        at += encoded.size();
        auto r = out.append(encoded);
        if (r) {
            progress.add((*plan)[f].raw);
        }
        return r;
    };
    solid::EncodeOptions encode{options.jobs, options.memory_budget,
                                options.memory_budget_percent};
    if (research) {
        encode.lzma2_block_bytes = research->lzma2_block_bytes;
        encode.lzma2_block_threads = research->lzma2_block_threads;
    }
    auto jobs = solid::encode_frames(gen.recipe.fields, *plan, entries, source, encode, deliver, stop);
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

} // namespace

// Trailer and footer after the last frame; the reader's own checks over what was written (the
// frames were checked as they were encoded or copied): footer, trailer, GEN records and the whole
// index, which must describe exactly the generations, files and frames above; the hook; then
// publication, the file re-read against the checksum of every byte appended. Returns the size.
std::expected<std::uint64_t, Error>
solid::finish_archive(SafeOutputFile &out, solid::Index &index,
                      const std::function<std::expected<void, Error>(const solid::Index &)> &before_commit,
                      solid::ProgressReporter &progress, std::stop_token stop) {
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
    const auto stored = std::span<const std::byte>{*tail}.first(static_cast<std::size_t>(footer->trailer_size));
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
        auto reread = solid::parse_index(solid::header(index.trailer_level), records, *raw, *footer);
        if (!reread) {
            return std::unexpected(reread.error());
        }
        if (reread->entries != index.entries || reread->frames != index.frames ||
            reread->directories != index.directories || reread->trailer_level != index.trailer_level ||
            reread->generations != index.generations) {
            return std::unexpected(Error{ErrorCode::integrity_error, "written index differs"});
        }
        if (before_commit) {
            if (auto r = before_commit(*reread); !r) {
                return std::unexpected(r.error());
            }
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory checking the written index"});
    }
    // The commit re-reads the whole file; only its start and end are reported.
    progress.begin(ProgressPhase::checking, archive_bytes);
    if (auto r = out.commit(archive_bytes, stop); !r) {
        return std::unexpected(r.error());
    }
    progress.end();
    return archive_bytes;
}

namespace {
// The summary of generation `gen` of a written archive.
PackSummary summarize(const solid::Index &index, const solid::Generation &gen,
                      std::string_view given, std::uint64_t input_bytes,
                      std::uint64_t archive_bytes, JobsReport jobs) {
    PackSummary s;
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
    s.jobs = std::move(jobs);
    return s;
}

// Entries for `files` from index.entries.size() on, grouped by `gen`, their times rounded to
// `time_step` nanoseconds; returns their total size.
std::expected<std::uint64_t, Error> add_entries(solid::Index &index, const solid::Generation &gen,
                                                const std::vector<InputEntry> &files,
                                                std::uint32_t time_step) {
    std::uint64_t total = 0;
    for (const auto &f : files) {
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

solid::Grouping grouping_of(const solid::Recipe &recipe, const std::vector<InputEntry> &files) {
    std::map<std::string, std::uint64_t> key_bytes; // sizes summed; add_entries checks overflow
    for (const auto &f : files) {
        auto &sum = key_bytes[solid::group_key(recipe.plan.rule, f.path, f.size)];
        sum = f.size > std::numeric_limits<std::uint64_t>::max() - sum
                  ? std::numeric_limits<std::uint64_t>::max()
                  : sum + f.size;
    }
    return solid::grouping_by_bytes(recipe.plan, key_bytes);
}

std::vector<std::string_view> paths_of(const std::vector<InputEntry> &files) {
    std::vector<std::string_view> out;
    out.reserve(files.size());
    for (const auto &f : files) {
        out.emplace_back(f.path);
    }
    return out;
}
} // namespace

namespace solid {
std::expected<PackSummary, Error> pack_tree_with(std::span<const std::filesystem::path> inputs,
                                                 const std::filesystem::path &output,
                                                 const PackOptions &options,
                                                 const PackHooks &hooks, std::stop_token stop) {
    const auto recipe = parse_recipe(options.recipe);
    if (!recipe) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a solid recipe (canonical text or 0x Seed value)"});
    }
    ProgressReporter progress{options.on_progress};
    progress.begin(ProgressPhase::preparing, 0);
    // The output first, which the enumeration below leaves out by identity when it lies inside
    // the input.
    auto out = solid::begin_output(output);
    if (!out) {
        return std::unexpected(out.error());
    }
    if (auto ok = check_max_files(options.max_files); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_time_resolution(options.time_resolution_ns); !ok) {
        return std::unexpected(ok.error());
    }
    auto listing = list_input(inputs, &out->identity(), options.max_files, stop);
    if (!listing) {
        return std::unexpected(listing.error());
    }
    auto &files = listing->files;
    auto directories = solid::empty_directories(std::move(listing->directories), paths_of(files));
    if (files.empty() && directories.empty()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "the input is empty"});
    }
    if (files.size() + directories.size() > options.max_files) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "input has more than " + std::to_string(options.max_files) +
                                         " files and empty directories"});
    }
    // Grouping from paths and sizes alone.
    Index index;
    index.trailer_level = trailer_level(*recipe); // part of the recipe (strict Seed)
    Generation gen;
    gen.recipe = *recipe;
    gen.grouping = grouping_of(*recipe, files);
    gen.end_file = static_cast<std::uint32_t>(files.size());
    index.generations.push_back(gen);
    const auto input_bytes = add_entries(index, gen, files, options.time_resolution_ns);
    if (!input_bytes) {
        return std::unexpected(input_bytes.error());
    }
    index.directories = std::move(directories);
    if (listing->named) {
        if (auto ok = check_paths(index); !ok) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "the inputs' paths clash: " + ok.error().message});
        }
    }
    if (hooks.adjust) {
        if (auto r = hooks.adjust(index); !r) {
            return std::unexpected(r.error());
        }
    }
    const TreeFiles source{listing->trees, files, listing->owner};
    // header | GEN record | frames as they are encoded | trailer | footer
    if (auto r = out->append(header(index.trailer_level)); !r) {
        return std::unexpected(r.error());
    }
    auto jobs = write_generation(*out, index, source, options, progress, stop, &hooks);
    if (!jobs) {
        return std::unexpected(jobs.error());
    }
    const auto archive_bytes = solid::finish_archive(*out, index, hooks.before_commit, progress, stop);
    if (!archive_bytes) {
        return std::unexpected(archive_bytes.error());
    }
    return summarize(index, index.generations.back(), options.recipe, *input_bytes, *archive_bytes,
                     std::move(*jobs));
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
    auto old = solid::open_archive(archive); // every index check
    if (!old) {
        return std::unexpected(old.error());
    }
    const auto &before = old->index;
    if (before.generations.size() >= solid::max_generations) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "the archive already has " +
                                         std::to_string(solid::max_generations) + " generations"});
    }
    const bool from_last = options.recipe.empty();
    const auto chosen = from_last ? std::optional{before.generations.back().recipe}
                                  : solid::parse_recipe(options.recipe);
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
    auto out = solid::begin_output(output);
    if (!out) {
        return std::unexpected(out.error());
    }
    auto listing = list_input(inputs, &out->identity(), options.max_files, stop);
    if (!listing) {
        return std::unexpected(listing.error());
    }
    const auto &files = listing->files;
    if (files.empty()) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "nothing to append: the input holds no files"});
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
        candidates.insert(candidates.end(), listing->directories.begin(), listing->directories.end());
        index.directories = solid::empty_directories(std::move(candidates), paths);
    }
    const auto total = before.entries.size() + files.size();
    if (total + index.directories.size() > options.max_files) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "the archive would have more than " +
                                         std::to_string(options.max_files) +
                                         " files and empty directories"});
    }
    solid::Generation gen;
    gen.recipe = *chosen;
    gen.grouping = from_last ? before.generations.back().grouping : grouping_of(*chosen, files);
    gen.first_file = static_cast<std::uint32_t>(before.entries.size());
    gen.end_file = static_cast<std::uint32_t>(total);
    index.generations.push_back(gen);
    index.trailer_level = solid::trailer_level(*chosen); // the last generation's
    const auto input_bytes = add_entries(index, gen, files, options.time_resolution_ns);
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
        return std::unexpected(Error{ErrorCode::output_conflict,
                                     "the new files clash with the archive's paths: " + ok.error().message});
    }

    // header | the old GEN records and frames, copied once each frame decodes and its files check
    // | the new GEN record | its frames | trailer | footer
    if (auto r = out->append(solid::header(index.trailer_level)); !r) {
        return std::unexpected(r.error());
    }
    std::size_t next_record = 0;
    const auto records_up_to = [&](std::size_t frame) -> std::expected<void, Error> {
        while (next_record < before.generations.size() &&
               before.generations[next_record].first_frame <= frame) {
            const auto &g = before.generations[next_record];
            if (out->bytes_written() != g.record_offset) {
                return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
            }
            if (auto r = out->append(solid::gen_record(g.body)); !r) {
                return r;
            }
            ++next_record;
        }
        return {};
    };
    const solid::VisitStored copy = [&](std::size_t f, std::span<const std::byte> stored)
        -> std::expected<void, Error> {
        if (auto r = records_up_to(f); !r) {
            return r;
        }
        if (out->bytes_written() != before.frames[f].offset) {
            return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
        }
        return out->append(stored);
    };
    const solid::VisitFile nothing = [](const solid::Entry &, std::span<const std::byte>,
                                        solid::Piece) -> std::expected<void, Error> { return {}; };
    if (auto r = solid::visit_files(*old, nothing, stop, copy); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = records_up_to(std::numeric_limits<std::size_t>::max()); !r) {
        return std::unexpected(r.error());
    }
    if (out->bytes_written() != before.trailer_offset) {
        return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
    }
    const TreeFiles source{listing->trees, files, listing->owner};
    auto jobs = write_generation(*out, index, source, options, progress, stop);
    if (!jobs) {
        return std::unexpected(jobs.error());
    }
    const auto archive_bytes = solid::finish_archive(*out, index, {}, progress, stop);
    if (!archive_bytes) {
        return std::unexpected(archive_bytes.error());
    }
    AppendSummary s;
    s.generation = static_cast<std::uint32_t>(index.generations.size() - 1);
    s.recipe_from_last = from_last;
    s.added = summarize(index, index.generations.back(), options.recipe, *input_bytes,
                        *archive_bytes, std::move(*jobs));
    s.old_archive_bytes = old->size;
    return s;
}

std::expected<ArchiveDescription, Error> describe_archive(const std::filesystem::path &archive) {
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    const auto &m = a->index;
    ArchiveDescription d;
    d.archive_bytes = a->size;
    d.files = m.entries.size();
    d.empty_directories = m.directories.size();
    d.split_files = static_cast<std::uint64_t>(
        std::ranges::count_if(m.entries, [](const solid::Entry &e) { return e.frames > 1; }));
    d.format_version = solid::format_version;
    d.experimental = false; // frozen version 1 (ADR-0017): the reader refuses the experimental flag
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
        add(d.expanded_bytes, e.size);
        if (e.size > 0 && !seen.emplace(e.frame, e.frame_offset).second) {
            ++d.alias_files;
            add(d.alias_bytes, e.size);
        }
    }
    d.trailer_stored_bytes = m.trailer_stored_bytes;
    d.trailer_raw_bytes = m.trailer_raw_bytes;
    return d;
}

std::expected<ArchiveListing, Error> list_archive(const std::filesystem::path &archive) {
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    return solid::listing_of(a->index);
}

std::expected<ArchiveListing, Error> solid::listing_of(const Index &m) {
    ArchiveListing out;
    try {
        out.files.reserve(m.entries.size());
        std::set<std::pair<std::uint32_t, std::uint64_t>> seen; // as describe_archive counts aliases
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
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory listing the archive"});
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
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    VerifySummary s;
    s.frames = a->index.frames.size();
    solid::ProgressReporter progress{options.on_progress};
    std::uint64_t total = 0; // every file's size, aliases included (saturating, as describe)
    for (const auto &e : a->index.entries) {
        total = e.size > std::numeric_limits<std::uint64_t>::max() - total
                    ? std::numeric_limits<std::uint64_t>::max()
                    : total + e.size;
    }
    progress.begin(ProgressPhase::decoding, total);
    auto r = solid::visit_files(
        *a,
        [&](const solid::Entry &, std::span<const std::byte> bytes,
            const solid::Piece &piece) -> std::expected<void, Error> {
            s.bytes += bytes.size();
            s.files += piece.last ? 1 : 0;
            progress.add(bytes.size());
            return {};
        },
        stop, {}, {}, solid::decode_options(options.jobs, options.memory_budget));
    if (!r) {
        return std::unexpected(r.error());
    }
    progress.end();
    return s;
}
} // namespace seedarc::experimental
