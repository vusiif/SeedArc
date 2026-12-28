// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The input side of pack_tree and append_tree (moved out of solid_archive.cpp unchanged, review
// 2026-12-14 batch 4): list_input opens and walks the inputs; TreeFiles reads the listed files
// for the layout and the encoder. Internal to libseedarc.
#include "filesystem/input_tree.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/error.hpp"
#include "seedarc/kind_probe.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/encode.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace seedarc::experimental::solid {
using internal::InputEntry;
using internal::InputTree;
constexpr std::size_t read_chunk = std::size_t{1} << 20;

inline Error input_changed(const std::string &path) {
    return {ErrorCode::io_error, "input changed while packing: " + path};
}

// What probe_store says of a file: nothing special, already compressed, or such a JPEG.
inline constexpr std::uint8_t probed_other = 0;
inline constexpr std::uint8_t probed_compressed = 1;
inline constexpr std::uint8_t probed_jpeg = 2;
[[nodiscard]] inline std::uint8_t probed_as(const kind::Result &r) {
    return r.payload != kind::Payload::compressed || r.limited ? probed_other
           : r.format == "jpeg"                                ? probed_jpeg
                                                               : probed_compressed;
}

// What a generation is packed from, and which of its files are stored as they are.
class PackSource : public solid::FileSource {
  public:
    // ADR-0022 (revision 6): probes every non-empty file once with `rules`; a probed_* value each.
    [[nodiscard]] virtual std::expected<std::vector<std::uint8_t>, Error>
    probe_store(const kind::Ruleset &rules, unsigned threads, std::uint64_t cache_budget_bytes,
                std::stop_token stop) = 0;
};

// The listed files, each read through the input tree it was listed from (each open re-checks the
// enumerated identity, size and last-write time; each complete read confirms the file did not
// change). Every read borrows a directory cache of that tree (P5), so the threads reading
// consecutive files of one directory do not reopen its path; there are never more caches than
// concurrent reads (two for a comparison).
class TreeFiles final : public PackSource {
  public:
    // Throws std::bad_alloc only for the per-tree cache lists (one entry per input).
    TreeFiles(std::span<const InputTree> trees, const std::vector<InputEntry> &files,
              const std::vector<std::uint32_t> &owner)
        : trees_(trees), files_(files), owner_(owner), idle_(trees.size()) {}

    std::uint64_t size(std::size_t i) const override { return files_[i].size; }

    // Uses the same DirectoryCache and identity checks. Small files (<= head + tail, 128 KiB)
    // are read in full once so their CRC32C and bounded byte cache avoid reopening them during
    // layout and encoding.
    [[nodiscard]] std::expected<std::vector<std::uint8_t>, Error>
    probe_store(const kind::Ruleset &rules, unsigned threads, std::uint64_t cache_budget_bytes,
                std::stop_token stop) override;

    std::expected<std::uint32_t, Error> crc(std::size_t i) const override {
        if (!cached_crc_.empty() && cached_crc_[i]) {
            return *cached_crc_[i];
        }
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
        if (!cached_data_.empty()) {
            std::lock_guard lock(cache_mutex_);
            if (cached_data_[i] && cached_data_[j]) {
                return std::ranges::equal(*cached_data_[i], *cached_data_[j]);
            }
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
        if (!cached_data_.empty() && offset == 0 && length == f.size) {
            std::optional<std::vector<std::byte>> hit;
            {
                std::lock_guard lock(cache_mutex_);
                if (cached_data_[i]) {
                    hit = std::move(cached_data_[i]);
                    cached_data_[i].reset();
                }
            }
            if (hit) {
                const auto crc = *cached_crc_[i];
                if (expected && crc != *expected) {
                    return std::unexpected(input_changed(f.path));
                }
                joined.insert(joined.end(), hit->begin(), hit->end());
                return crc;
            }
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
        auto unchanged =
            offset + length == f.size ? file->confirm_unchanged() : file->confirm_same_metadata();
        if (!unchanged) {
            return std::unexpected(unchanged.error());
        }
        // The head checked against the probe's CRC is hashed once: the same running CRC goes on
        // over the rest of the piece.
        Crc32c running;
        if (!cached_head_crc_.empty() && offset == 0 && cached_head_crc_[i] &&
            target.size() >= cached_head_len_) {
            running.update(target.first(cached_head_len_));
            if (running.value() != *cached_head_crc_[i]) {
                return std::unexpected(input_changed(f.path));
            }
            running.update(target.subspan(cached_head_len_));
        } else {
            running.update(target);
        }
        const auto crc = running.value();
        if (!cached_crc_.empty() && offset == 0 && length == f.size && cached_crc_[i] &&
            crc != *cached_crc_[i]) {
            return std::unexpected(input_changed(f.path));
        }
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
    std::vector<std::optional<std::uint32_t>> cached_crc_;
    std::vector<std::optional<std::uint32_t>> cached_head_crc_;
    std::size_t cached_head_len_ = 0;
    mutable std::mutex cache_mutex_;
    mutable std::vector<std::optional<std::vector<std::byte>>> cached_data_;
};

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
    // directory_times[i]: directories[i]'s last-write time, nanoseconds since 1970-01-01 UTC (the
    // foreign-archive writer records it; SeedArc archives do not).
    std::vector<std::int64_t> directory_times;
    bool named = false;
};

[[nodiscard]] std::expected<Listing, Error>
list_input(std::span<const std::filesystem::path> inputs, const ObjectId *skip,
           std::uint64_t max_files, std::stop_token stop);
} // namespace seedarc::experimental::solid
