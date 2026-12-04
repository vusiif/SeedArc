// SPDX-License-Identifier: GPL-3.0-or-later
// pack_tree, describe_archive and verify_archive (port plan P2): the research tool's streamed
// recipe-pack (research/tools/stream_pack.hpp) on core's input enumeration and safe output.
#include "seedarc/solid_archive.hpp"

#include "filesystem/input_tree.hpp"
#include "seedarc/archive.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/container.hpp"
#include "solid/decode.hpp"
#include "solid/encode.hpp"
#include "solid/layout.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <thread>
#include <utility>

namespace seedarc::experimental {
namespace {
using internal::InputEntry;
using internal::InputTree;

constexpr std::size_t read_chunk = std::size_t{1} << 20;

Error input_changed(const std::string &path) {
    return {ErrorCode::io_error, "input changed while packing: " + path};
}

// The files below the input root, read through InputTree (each open re-checks the enumerated
// identity, size and last-write time; each complete read confirms the file did not change).
// Every read borrows a directory cache (P5), so the threads reading consecutive files of one
// directory do not reopen its path; there are never more caches than concurrent readers.
class TreeFiles final : public solid::FileSource {
  public:
    TreeFiles(const InputTree &tree, const std::vector<InputEntry> &files)
        : tree_(tree), files_(files) {}

    std::uint64_t size(std::size_t i) const override { return files_[i].size; }

    std::expected<std::uint32_t, Error> crc(std::size_t i) const override {
        Crc32c c;
        Lease cache{*this};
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
        Lease cache{*this};
        auto other = tree_.open_file(files_[j], cache.get());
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

    std::expected<std::uint32_t, Error> append(std::size_t i, std::optional<std::uint32_t> expected,
                                               std::vector<std::byte> &joined) const override {
        const auto &f = files_[i];
        auto file = [&] {
            Lease cache{*this};
            return tree_.open_file(f, cache.get());
        }();
        if (!file) {
            return std::unexpected(file.error());
        }
        const auto at = joined.size();
        joined.resize(at + static_cast<std::size_t>(f.size));
        const auto target = std::span{joined}.subspan(at);
        const auto got = file->read(target);
        if (!got) {
            return std::unexpected(got.error());
        }
        if (*got != target.size()) {
            return std::unexpected(input_changed(f.path));
        }
        if (auto unchanged = file->confirm_unchanged(); !unchanged) {
            return std::unexpected(unchanged.error());
        }
        const auto crc = crc32c(target);
        if (expected && crc != *expected) {
            return std::unexpected(input_changed(f.path));
        }
        return crc;
    }

  private:
    // A cache taken from the idle ones (or a new one) and given back when the read is done.
    class Lease {
      public:
        explicit Lease(const TreeFiles &owner) : owner_(owner), cache_(owner.take()) {}
        Lease(const Lease &) = delete;
        Lease &operator=(const Lease &) = delete;
        ~Lease() { owner_.give(std::move(cache_)); }
        // Null only when no memory was left for a new cache: the open then works uncached.
        [[nodiscard]] internal::DirectoryCache *get() const noexcept { return cache_.get(); }

      private:
        const TreeFiles &owner_;
        std::unique_ptr<internal::DirectoryCache> cache_;
    };

    std::unique_ptr<internal::DirectoryCache> take() const noexcept {
        try {
            std::lock_guard lock(mutex_);
            if (!idle_.empty()) {
                auto cache = std::move(idle_.back());
                idle_.pop_back();
                return cache;
            }
            return std::make_unique<internal::DirectoryCache>();
        } catch (...) {
            return nullptr;
        }
    }

    void give(std::unique_ptr<internal::DirectoryCache> cache) const noexcept {
        if (!cache) {
            return;
        }
        try {
            std::lock_guard lock(mutex_);
            idle_.push_back(std::move(cache));
        } catch (...) {
            // dropped: its handles close here
        }
    }

    template <class Each>
    std::expected<void, Error> chunks(std::size_t i, internal::DirectoryCache *cache,
                                      Each &&each) const {
        const auto &f = files_[i];
        auto file = tree_.open_file(f, cache);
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

    const InputTree &tree_;
    const std::vector<InputEntry> &files_;
    mutable std::mutex mutex_;
    mutable std::vector<std::unique_ptr<internal::DirectoryCache>> idle_;
};

std::string utf8(const std::filesystem::path &p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char *>(u.data()), u.size()};
}
} // namespace

std::expected<PackSummary, Error> pack_tree(const std::filesystem::path &input,
                                            const std::filesystem::path &output,
                                            const PackOptions &options, std::stop_token stop) {
    const auto recipe = solid::parse_recipe(options.recipe);
    if (!recipe) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a solid recipe (canonical text or 0x Seed value)"});
    }
    // The output first: an exclusive temporary next to the final name, which the enumeration
    // below leaves out by identity when the output lies inside the input.
    std::error_code ec;
    const auto target = std::filesystem::absolute(output, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
    }
    auto directory = SafeOutputDirectory::open_existing(target.parent_path());
    if (!directory) {
        return std::unexpected(directory.error());
    }
    auto out = directory->begin_file(utf8(target.filename()));
    if (!out) {
        return std::unexpected(out.error());
    }
    auto tree = InputTree::open(input);
    if (!tree) {
        return std::unexpected(tree.error());
    }
    ArchiveLimits limits;
    limits.max_index_bytes = solid::max_trailer_raw;
    limits.max_entries = 4 * max_solid_files; // directories included; files are checked below
    limits.max_total_output = max_solid_input_bytes;
    auto listed = tree->enumerate(limits, &out->identity(), stop);
    if (!listed) {
        return std::unexpected(listed.error());
    }
    std::vector<InputEntry> files;
    for (auto &entry : *listed) {
        if (entry.directory) {
            continue;
        }
        if (entry.components.empty()) {
            return std::unexpected(Error{ErrorCode::invalid_argument, "the input must be a directory"});
        }
        files.push_back(std::move(entry));
    }
    listed->clear();
    if (files.empty()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "the input has no files"});
    }
    if (files.size() > max_solid_files) {
        return std::unexpected(Error{ErrorCode::resource_limit, "input has too many files"});
    }
    // The recipe's file order is plain UTF-8 byte order of the paths (not archive_path_less).
    std::ranges::sort(files, {}, &InputEntry::path);

    // Grouping from paths and sizes alone.
    std::map<std::string, std::uint64_t> key_bytes;
    std::uint64_t input_bytes = 0;
    for (const auto &f : files) {
        key_bytes[solid::group_key(recipe->plan.rule, f.path, f.size)] += f.size;
        input_bytes += f.size;
    }
    solid::Index index;
    index.recipe = *recipe;
    index.grouping = solid::grouping_by_bytes(recipe->plan, key_bytes);
    index.entries.resize(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        index.entries[i].path = files[i].path;
        index.entries[i].size = files[i].size;
        index.entries[i].group = index.grouping.of(recipe->plan.rule, files[i].path, files[i].size);
    }
    const TreeFiles source{*tree, files};
    // The reads before layout (CRC32C and dedup comparisons) use --jobs threads, or one per core
    // (at most 16, each holding one or two 1 MiB buffers); their number never changes the bytes.
    const auto read_threads = std::clamp<std::size_t>(
        options.jobs.value_or(std::max(1U, std::thread::hardware_concurrency())), 1,
        solid::max_encode_jobs);
    auto plan = solid::plan_frames(index.entries, source, index.grouping.groups(), recipe->fields,
                                   read_threads, stop);
    if (!plan) {
        return std::unexpected(plan.error());
    }

    // header | GEN record | frames as they are encoded | trailer | footer
    const auto head = solid::header();
    const auto body = solid::gen_body(*recipe, index.grouping);
    const auto record = solid::gen_record(body);
    if (auto r = out->append(head); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = out->append(record); !r) {
        return std::unexpected(r.error());
    }
    index.data_start = out->bytes_written();
    index.frames.resize(plan->size());
    std::uint64_t at = index.data_start;
    const solid::DeliverFrame deliver = [&](std::size_t f, std::span<const std::byte> encoded)
        -> std::expected<void, Error> {
        index.frames[f] = {at, encoded.size(), std::max<std::uint64_t>((*plan)[f].raw, 1),
                           (*plan)[f].group};
        at += encoded.size();
        return out->append(encoded);
    };
    const solid::EncodeOptions encode{options.jobs, options.memory_budget,
                                      options.memory_budget_percent};
    auto jobs = solid::encode_frames(recipe->fields, *plan, index.entries, source, encode, deliver, stop);
    if (!jobs) {
        return std::unexpected(jobs.error());
    }
    index.trailer_offset = at;
    auto tail = solid::tail(index, body);
    if (!tail) {
        return std::unexpected(tail.error());
    }
    if (auto r = out->append(*tail); !r) {
        return std::unexpected(r.error());
    }
    const auto archive_bytes = out->bytes_written();

    // The reader's own checks over what was written (the frames were checked as they were
    // encoded): footer, trailer, GEN record and the whole index, which must describe exactly the
    // files and frames above.
    const auto footer_bytes = std::span<const std::byte>{*tail}.last(solid::footer_bytes);
    const auto footer = solid::parse_footer(footer_bytes, archive_bytes);
    if (!footer) {
        return std::unexpected(footer.error());
    }
    const auto stored = std::span<const std::byte>{*tail}.first(static_cast<std::size_t>(footer->trailer_size));
    if (footer->trailer_offset != index.trailer_offset || crc32c(stored) != footer->trailer_crc) {
        return std::unexpected(Error{ErrorCode::integrity_error, "written trailer does not check"});
    }
    auto raw = solid::decode_trailer(stored);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    auto reread = solid::parse_index(head, record, *raw, *footer);
    if (!reread) {
        return std::unexpected(reread.error());
    }
    if (reread->entries != index.entries || reread->frames != index.frames ||
        reread->recipe != index.recipe || reread->grouping != index.grouping) {
        return std::unexpected(Error{ErrorCode::integrity_error, "written index differs"});
    }
    // Publication: the file is re-read against the checksum of every byte appended.
    if (auto r = out->commit(archive_bytes, stop); !r) {
        return std::unexpected(r.error());
    }
    PackSummary summary;
    summary.recipe = solid::recipe_text(*recipe);
    summary.recipe_seed = solid::encode_seed(*recipe);
    summary.files = index.entries.size();
    summary.input_bytes = input_bytes;
    summary.archive_bytes = archive_bytes;
    summary.frames = index.frames.size();
    for (const auto &f : index.frames) {
        summary.max_frame_raw_bytes = std::max(summary.max_frame_raw_bytes, f.raw);
    }
    summary.jobs = std::move(*jobs);
    return summary;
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
    d.recipe = solid::recipe_text(m.recipe);
    d.recipe_seed = solid::encode_seed(m.recipe);
    d.frames = m.frames.size();
    for (const auto &f : m.frames) {
        d.max_frame_raw_bytes = std::max(d.max_frame_raw_bytes, f.raw);
        d.raw_bytes += f.raw;
    }
    // ADR-0008 aliases: entries that repeat an earlier entry's frame and offset (size > 0).
    std::set<std::pair<std::uint32_t, std::uint64_t>> seen;
    for (const auto &e : m.entries) {
        if (e.size > 0 && !seen.emplace(e.frame, e.frame_offset).second) {
            ++d.alias_files;
            d.alias_bytes += e.size;
        }
    }
    d.trailer_stored_bytes = m.trailer_stored_bytes;
    d.trailer_raw_bytes = m.trailer_raw_bytes;
    return d;
}

std::expected<VerifySummary, Error> verify_archive(const std::filesystem::path &archive,
                                                   std::stop_token stop) {
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    VerifySummary s;
    s.frames = a->index.frames.size();
    auto r = solid::visit_files(
        *a,
        [&](const solid::Entry &e, std::span<const std::byte>) -> std::expected<void, Error> {
            ++s.files;
            s.bytes += e.size;
            return {};
        },
        stop);
    if (!r) {
        return std::unexpected(r.error());
    }
    return s;
}
} // namespace seedarc::experimental
