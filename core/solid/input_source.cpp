// SPDX-License-Identifier: GPL-3.0-or-later
// list_input (moved out of solid_archive.cpp unchanged, review 2026-12-14 batch 4).
#include "solid/input_source.hpp"

#include "seedarc/archive_path.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace seedarc::experimental::solid {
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
    std::vector<std::pair<std::string, std::int64_t>> directories; // path, last-write time
    std::vector<std::size_t> root_slot(inputs.size(), directories.max_size());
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
                root_slot[t] = directories.size();
                directories.emplace_back(*name, 0); // its time comes with its root entry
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
                        if (root_slot[t] < directories.size()) {
                            directories[root_slot[t]].second = internal::unix_nanoseconds(entry);
                        }
                        continue; // a directory root itself
                    }
                    // A file root: its path is its own name already.
                } else {
                    entry.path.insert(0, prefix);
                }
                if (entry.directory) {
                    const auto modified = internal::unix_nanoseconds(entry);
                    directories.emplace_back(std::move(entry.path), modified);
                    continue;
                }
                files.emplace_back(std::move(entry), t);
            }
        }
        std::ranges::sort(files, {},
                          [](const auto &f) -> const std::string & { return f.first.path; });
        out.files.reserve(files.size());
        out.owner.reserve(files.size());
        for (auto &[entry, t] : files) {
            out.files.push_back(std::move(entry));
            out.owner.push_back(t);
        }
        std::ranges::sort(directories, {},
                          [](const auto &d) -> const std::string & { return d.first; });
        out.directories.reserve(directories.size());
        out.directory_times.reserve(directories.size());
        for (auto &[path, modified] : directories) {
            out.directories.push_back(std::move(path));
            out.directory_times.push_back(modified);
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory listing the input"});
    }
    return out;
}

std::expected<std::vector<std::uint8_t>, Error>
TreeFiles::probe_store(const kind::Ruleset &rules, unsigned threads,
                       std::uint64_t cache_budget_bytes, std::stop_token stop) {
    const std::size_t n = files_.size();
    std::vector<std::uint8_t> flags;
    try {
        flags.assign(n, 0);
        cached_crc_.assign(n, std::nullopt);
        cached_head_crc_.assign(n, std::nullopt);
        cached_data_.assign(n, std::nullopt);
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory probing inputs"});
    }
    if (n == 0) {
        return flags;
    }

    const auto &budget = rules.budget();
    const std::uint64_t whole_limit = budget.head + budget.tail;
    cached_head_len_ = static_cast<std::size_t>(budget.head);
    constexpr std::uint64_t max_small_cache = std::uint64_t{64} << 20;
    std::atomic<std::uint64_t> cache_left{std::min(max_small_cache, cache_budget_bytes)};

    std::atomic<std::size_t> next{0};
    std::atomic<bool> failed{false};
    std::mutex err_mutex;
    std::optional<Error> first_err;
    std::size_t first_err_idx = std::numeric_limits<std::size_t>::max();

    const auto record_error = [&](std::size_t idx, Error err) {
        failed.store(true, std::memory_order_release);
        std::lock_guard lock(err_mutex);
        if (idx < first_err_idx) {
            first_err_idx = idx;
            first_err = std::move(err);
        }
    };

    const auto worker = [&]() noexcept {
        try {
            std::vector<std::byte> head_buf;
            std::vector<std::byte> tail_buf;
            head_buf.resize(static_cast<std::size_t>(budget.head));
            tail_buf.resize(static_cast<std::size_t>(budget.tail));

            for (;;) {
                if (stop.stop_requested()) {
                    record_error(std::numeric_limits<std::size_t>::max() - 1,
                                 Error{ErrorCode::cancelled, "packing cancelled"});
                    return;
                }
                if (failed.load(std::memory_order_acquire)) {
                    return;
                }
                const std::size_t i = next.fetch_add(1, std::memory_order_relaxed);
                if (i >= n) {
                    return;
                }
                const auto &f = files_[i];
                if (f.size == 0) {
                    continue;
                }
                Lease cache{*this, owner_[i]};
                auto file = tree_of(i).open_file(f, cache.get());
                if (!file) {
                    record_error(i, std::move(file.error()));
                    return;
                }

                if (f.size <= whole_limit) {
                    std::vector<std::byte> buf;
                    buf.resize(static_cast<std::size_t>(f.size));
                    const auto got = file->read(buf);
                    if (!got) {
                        record_error(i, got.error());
                        return;
                    }
                    if (*got != buf.size()) {
                        record_error(i, input_changed(f.path));
                        return;
                    }
                    if (auto ok = file->confirm_unchanged(); !ok) {
                        record_error(i, std::move(ok.error()));
                        return;
                    }
                    const std::size_t hlen =
                        static_cast<std::size_t>(std::min<std::uint64_t>(f.size, budget.head));
                    const std::size_t tlen =
                        static_cast<std::size_t>(std::min<std::uint64_t>(f.size, budget.tail));
                    kind::Input input;
                    input.head = std::span<const std::byte>{buf}.first(hlen);
                    input.tail = std::span<const std::byte>{buf}.last(tlen);
                    input.size = f.size;
                    input.read_at = [&buf](std::uint64_t off, std::span<std::byte> out) -> bool {
                        if (off > buf.size() || out.size() > buf.size() - off) {
                            return false;
                        }
                        if (!out.empty()) {
                            std::memcpy(out.data(), buf.data() + off, out.size());
                        }
                        return true;
                    };
                    const auto probed = rules.probe(input);
                    if (!probed) {
                        record_error(i, probed.error());
                        return;
                    }
                    flags[i] = (probed->payload == kind::Payload::compressed && !probed->limited)
                                   ? 1U
                                   : 0U;
                    cached_crc_[i] = crc32c(buf);

                    // Reserve from bounded small-file cache so layout & encode skip reopening small
                    // files (eliminates Windows double-open overhead).
                    std::uint64_t cur = cache_left.load(std::memory_order_relaxed);
                    while (cur >= f.size && !cache_left.compare_exchange_weak(
                                                cur, cur - f.size, std::memory_order_relaxed)) {
                    }
                    if (cur >= f.size) {
                        std::lock_guard lock(cache_mutex_);
                        cached_data_[i] = std::move(buf);
                    }
                    continue;
                }

                // Large file (> head + tail): read head and tail on the same open handle, and trap
                // any real I/O or truncation error inside ReadAt so it fails the pack instead of
                // silently turning into limited = true.
                const auto hgot = file->read(head_buf);
                if (!hgot) {
                    record_error(i, hgot.error());
                    return;
                }
                if (*hgot != head_buf.size()) {
                    record_error(i, input_changed(f.path));
                    return;
                }
                if (auto tok = file->read_at(f.size - budget.tail, tail_buf); !tok) {
                    record_error(i, std::move(tok.error()));
                    return;
                }
                std::optional<Error> io_error;
                kind::Input input;
                input.head = head_buf;
                input.tail = tail_buf;
                input.size = f.size;
                input.read_at = [&](std::uint64_t off, std::span<std::byte> out) -> bool {
                    if (io_error) {
                        return false;
                    }
                    if (auto ok = file->read_at(off, out); !ok) {
                        io_error = std::move(ok.error());
                        return false;
                    }
                    return true;
                };
                const auto probed = rules.probe(input);
                if (io_error) {
                    record_error(i, std::move(*io_error));
                    return;
                }
                if (!probed) {
                    record_error(i, probed.error());
                    return;
                }
                if (auto ok = file->confirm_same_metadata(); !ok) {
                    record_error(i, std::move(ok.error()));
                    return;
                }
                flags[i] =
                    (probed->payload == kind::Payload::compressed && !probed->limited) ? 1U : 0U;
                cached_head_crc_[i] = crc32c(head_buf);
            }
        } catch (const std::bad_alloc &) {
            try {
                record_error(0, Error{ErrorCode::resource_limit, "out of memory probing inputs"});
            } catch (...) {
                record_error(0, Error{ErrorCode::resource_limit, {}});
            }
        } catch (...) {
            try {
                record_error(0, Error{ErrorCode::io_error, "unexpected error probing inputs"});
            } catch (...) {
                record_error(0, Error{ErrorCode::io_error, {}});
            }
        }
    };

    const std::size_t workers = std::min<std::size_t>(std::max<unsigned>(1, threads), n);
    if (workers <= 1) {
        worker();
    } else {
        std::vector<std::thread> pool;
        try {
            pool.reserve(workers - 1);
            for (std::size_t w = 1; w < workers; ++w) {
                pool.emplace_back(worker);
            }
        } catch (...) {
            // Fewer threads started than requested; run remaining work on the caller thread.
        }
        worker();
        for (auto &t : pool) {
            t.join();
        }
    }

    if (first_err) {
        return std::unexpected(std::move(*first_err));
    }
    if (stop.stop_requested()) {
        return std::unexpected(Error{ErrorCode::cancelled, "packing cancelled"});
    }
    return flags;
}
} // namespace seedarc::experimental::solid
