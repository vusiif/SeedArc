// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/layout.hpp"
#include "solid/worker_errors.hpp"

#include <algorithm>
#include <atomic>
#include <limits>
#include <map>
#include <mutex>
#include <new>
#include <optional>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
constexpr auto none = std::numeric_limits<std::size_t>::max();

Error cancelled() { return {ErrorCode::cancelled, "packing cancelled"}; }

// Runs task(k) for every k below `count` on up to `threads` threads. Tasks start in order of k
// and none past the first failure is started, so every task before the first failure has run:
// the error returned (the one of the smallest failing k) never depends on the thread count.
template <class Task>
std::expected<void, Error> for_each_task(std::size_t count, std::size_t threads,
                                         std::stop_token stop, Task &&task) {
    // Only the error of the smallest failing k is kept (REV-002 4.1 item 3: one optional<Error>
    // per task was 48 bytes on x64, about 190 MB at 4 million tasks).
    std::mutex error_mutex;
    std::optional<Error> first_error;
    std::atomic<std::size_t> next{0}, first_failure{none};
    const auto work = [&] {
        for (;;) {
            if (stop.stop_requested()) {
                return;
            }
            const auto k = next.fetch_add(1);
            if (k >= count || k > first_failure.load()) {
                return;
            }
            if (auto done = catching("planning frames", [&] { return task(k); }); !done) {
                const std::scoped_lock lock{error_mutex};
                if (k < first_failure.load()) {
                    first_error = std::move(done.error());
                    first_failure.store(k);
                }
            }
        }
    };
    const auto pool_size = std::min(threads, count);
    if (pool_size <= 1) {
        work();
    } else {
        std::vector<std::jthread> pool;
        try {
            pool.reserve(pool_size);
            for (std::size_t t = 0; t < pool_size; ++t) {
                pool.emplace_back(work);
            }
        } catch (const std::system_error &) { // fewer threads: the work still gets done
        } catch (const std::bad_alloc &) {
        }
        if (pool.empty()) {
            work();
        }
    } // joins
    if (first_error) {
        return std::unexpected(std::move(*first_error));
    }
    if (stop.stop_requested()) {
        return std::unexpected(cancelled());
    }
    return {};
}
} // namespace

std::expected<std::vector<FramePlan>, Error>
plan_frames(std::span<Entry> entries, const FileSource &files, std::size_t groups,
            const RecipeFields &recipe, std::size_t threads, std::stop_token stop) {
    const auto limit = frame_limit(recipe);
    const auto shared = shared_limit(recipe);
    std::uint64_t frame_count = 0; // an upper bound, before dedup
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto need = frames_for(files.size(i), limit);
        if (need > std::numeric_limits<std::uint32_t>::max() - frame_count) {
            return std::unexpected(Error{ErrorCode::resource_limit,
                                         "too many frames for one archive: " + entries[i].path});
        }
        frame_count += need;
    }
    std::vector<char> known(entries.size(), 0);
    std::vector<std::size_t> alias_of(entries.size(), none);
    if (recipe.dedup) {
        // Only a non-empty file whose size another file of its group shares can be an alias or
        // have one; those are read now.
        std::map<std::pair<std::uint8_t, std::uint64_t>, std::size_t> sizes;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (files.size(i) > 0) {
                ++sizes[{entries[i].group, files.size(i)}];
            }
        }
        std::vector<std::size_t> wanted;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (files.size(i) > 0 && sizes[{entries[i].group, files.size(i)}] > 1) {
                wanted.push_back(i);
                known[i] = 1;
            }
        }
        auto read = for_each_task(wanted.size(), threads, stop,
                                  [&](std::size_t k) -> std::expected<void, Error> {
                                      auto crc = files.crc(wanted[k]);
                                      if (!crc) {
                                          return std::unexpected(crc.error());
                                      }
                                      entries[wanted[k]].crc = *crc;
                                      return {};
                                  });
        if (!read) {
            return std::unexpected(read.error());
        }
        // Files of one group with the same size and CRC32C, in archive order. Within a class a
        // file becomes an alias of the first earlier file with the same bytes; the classes are
        // independent, so they are settled in parallel with the same outcome as one pass in
        // archive order.
        std::map<std::tuple<std::uint8_t, std::uint64_t, std::uint32_t>, std::vector<std::size_t>>
            by_key;
        for (const auto i : wanted) {
            by_key[{entries[i].group, files.size(i), entries[i].crc}].push_back(i);
        }
        std::vector<const std::vector<std::size_t> *> classes;
        for (const auto &[key, members] : by_key) {
            if (members.size() > 1) {
                classes.push_back(&members);
            }
        }
        std::ranges::sort(classes, {}, [](const auto *c) { return c->front(); });
        auto compared = for_each_task(classes.size(), threads, stop,
                                      [&](std::size_t k) -> std::expected<void, Error> {
                                          const auto &members = *classes[k];
                                          std::vector<std::size_t> firsts{members.front()};
                                          for (std::size_t m = 1; m < members.size(); ++m) {
                                              const auto i = members[m];
                                              bool matched = false;
                                              for (const auto j : firsts) {
                                                  // A class can hold many files of one size and
                                                  // CRC32C, each compared in full: a stop is seen
                                                  // between comparisons (review 2026-12-14 R19).
                                                  if (stop.stop_requested()) {
                                                      return std::unexpected(cancelled());
                                                  }
                                                  const auto equal = files.same(j, i);
                                                  if (!equal) {
                                                      return std::unexpected(equal.error());
                                                  }
                                                  if (*equal) {
                                                      alias_of[i] = j;
                                                      matched = true;
                                                      break;
                                                  }
                                              }
                                              if (!matched) {
                                                  firsts.push_back(i);
                                              }
                                          }
                                          return {};
                                      });
        if (!compared) {
            return std::unexpected(compared.error());
        }
    }

    std::vector<std::uint8_t> group_order;
    group_order.reserve(groups + 2);
    for (std::size_t g = 0; g < groups; ++g) {
        group_order.push_back(static_cast<std::uint8_t>(g));
    }
    if (recipe.jpeg) {
        group_order.push_back(jpeg_group);
    }
    if (recipe.store != store_none) {
        group_order.push_back(store_group);
    }

    std::vector<FramePlan> plan;
    for (const std::uint8_t g : group_order) {
        // A photo never shares its frame (ADR-0038).
        const auto share = g == jpeg_group ? 0 : shared;
        bool open = false;
        std::uint64_t budget = 0;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].group != g) {
                continue;
            }
            if (stop.stop_requested()) {
                return std::unexpected(cancelled());
            }
            const auto size = files.size(i);
            auto &e = entries[i];
            if (size > share) {
                // The open frame of the group closes; frames of its own, split at the limit.
                open = false;
                e.frame_offset = 0;
                e.frames = static_cast<std::uint32_t>(frames_for(size, limit));
                if (alias_of[i] != none) {
                    e.frame = entries[alias_of[i]].frame;
                    continue;
                }
                e.frame = static_cast<std::uint32_t>(plan.size());
                for (std::uint64_t at = 0; at < size; at += limit) {
                    FramePlan piece;
                    piece.group = g;
                    piece.members.push_back(i);
                    piece.crc_known.push_back(known[i]);
                    piece.raw = std::min(limit, size - at);
                    piece.segment = e.frames > 1;
                    piece.source_offset = at;
                    plan.push_back(std::move(piece));
                }
                continue;
            }
            if (!open || size > share - budget) {
                plan.push_back({g, {}, {}, 0});
                open = true;
                budget = 0;
            }
            budget += size;
            e.frames = 1;
            if (alias_of[i] != none) { // an earlier file of this group, already placed
                e.frame = entries[alias_of[i]].frame;
                e.frame_offset = entries[alias_of[i]].frame_offset;
                continue;
            }
            auto &frame = plan.back();
            e.frame = static_cast<std::uint32_t>(plan.size() - 1);
            e.frame_offset = frame.raw;
            frame.members.push_back(i);
            frame.crc_known.push_back(known[i]);
            frame.raw += size;
        }
    }
    return plan;
}
} // namespace seedarc::experimental::solid
