// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/encode.hpp"

#include "codec/lzma_sdk.hpp"
#include "codec/solid.hpp"
#include "seedarc/archive.hpp"

#include <algorithm>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <new>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <psapi.h>
#else
#include <unistd.h>
#endif

namespace seedarc::experimental::solid {
namespace {
std::optional<std::uint64_t> physical_memory_bytes() {
#ifdef _WIN32
    MEMORYSTATUSEX s{};
    s.dwLength = sizeof(s);
    if (GlobalMemoryStatusEx(&s)) {
        return s.ullTotalPhys;
    }
#else
    const auto pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page > 0) {
        return static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(page);
    }
#endif
    return std::nullopt;
}

std::optional<std::uint64_t> resident_bytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS m{};
    m.cb = sizeof(m);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof(m))) {
        return m.WorkingSetSize;
    }
#else
    std::ifstream statm("/proc/self/statm");
    std::uint64_t size = 0, resident = 0;
    const auto page = sysconf(_SC_PAGESIZE);
    if (statm >> size >> resident && page > 0) {
        return resident * static_cast<std::uint64_t>(page);
    }
#endif
    return std::nullopt;
}

std::expected<std::vector<std::byte>, Error> compress(const RecipeFields &f,
                                                      std::span<const std::byte> joined) {
    if (f.encoder == encoder_sdk) {
        return codec::compress_lzma2_sdk(f.level, f.extreme, dict_size(f), joined);
    }
    return codec::compress_solid_codec(f.codec, f.level, joined, f.extreme, dict_size(f));
}

Error cancelled() { return {ErrorCode::cancelled, "packing cancelled"}; }
} // namespace

JobChoice choose_jobs(std::uint64_t available, std::uint64_t per_worker, std::uint64_t cores,
                      std::uint64_t frames) noexcept {
    const auto cap = std::max<std::uint64_t>(
        1, std::min({std::uint64_t{max_encode_jobs}, std::max<std::uint64_t>(cores, 1), frames}));
    const auto by_memory = per_worker == 0 ? cap : available / per_worker;
    if (by_memory == 0) {
        return {1, "memory_over_budget"};
    }
    if (by_memory < cap) {
        return {static_cast<std::size_t>(by_memory), "memory"};
    }
    const std::string_view reason = cap == frames            ? "frames"
                                    : cap == max_encode_jobs ? "cap"
                                                             : "cores";
    return {static_cast<std::size_t>(cap), reason};
}

std::expected<JobsReport, Error> encode_frames(const RecipeFields &recipe,
                                               const std::vector<FramePlan> &plan,
                                               std::vector<Entry> &entries,
                                               const FileSource &files,
                                               const EncodeOptions &options,
                                               const DeliverFrame &deliver, std::stop_token stop) {
    const auto count = plan.size();
    std::vector<std::expected<std::vector<std::byte>, Error>> encoded(
        count, std::unexpected(Error{ErrorCode::io_error, "frame not encoded"}));
    std::vector<std::uint32_t> piece_crc(count, 0); // split files: the CRC32C of each piece
    // Joins, encodes, then decodes the frame and compares it with what was joined.
    const auto encode_one = [&](std::size_t f) {
        try {
            std::vector<std::byte> joined;
            joined.reserve(static_cast<std::size_t>(std::max<std::uint64_t>(plan[f].raw, 1)));
            const auto &members = plan[f].members;
            if (plan[f].segment) {
                auto added = files.append(members.front(), plan[f].source_offset, plan[f].raw,
                                          std::nullopt, joined);
                if (!added) {
                    encoded[f] = std::unexpected(added.error());
                    return;
                }
                piece_crc[f] = *added; // combined in frame order once every piece is done
            }
            for (std::size_t m = 0; !plan[f].segment && m < members.size(); ++m) {
                const auto i = members[m];
                const bool known = plan[f].crc_known[m] != 0;
                auto added = files.append(i, 0, files.size(i),
                                          known ? std::optional{entries[i].crc} : std::nullopt,
                                          joined);
                if (!added) {
                    encoded[f] = std::unexpected(added.error());
                    return;
                }
                entries[i].crc = *added; // each member belongs to one frame only
            }
            if (joined.empty()) {
                joined.push_back(std::byte{0}); // retain a frame for all-empty files
            }
            auto out = compress(recipe, joined);
            if (!out) {
                encoded[f] = std::unexpected(out.error());
                return;
            }
            std::vector<std::byte> check(joined.size());
            if (auto d = codec::decompress_solid_codec(recipe.codec, *out, check); !d) {
                encoded[f] = std::unexpected(Error{
                    ErrorCode::integrity_error,
                    "written frame does not decode: " + d.error().message});
                return;
            }
            if (check != joined) {
                encoded[f] = std::unexpected(
                    Error{ErrorCode::integrity_error, "written frame decodes to other bytes"});
                return;
            }
            encoded[f] = std::move(*out);
        } catch (const std::bad_alloc &) {
            encoded[f] = std::unexpected(
                Error{ErrorCode::resource_limit, "out of memory encoding a frame"});
        }
    };

    JobsReport report;
    std::size_t jobs = 1;
    std::optional<std::size_t> budget_window;
    if (options.jobs) {
        if (*options.jobs < 1 || *options.jobs > max_encode_jobs) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "jobs must be between 1 and 16"});
        }
        jobs = *options.jobs;
    } else if (count != 0) {
        // ADR-0009, streamed: per worker the largest frame, its encoder state and (verification
        // while writing) a buffer the frame decodes into; nothing is reserved for frames held
        // until layout, the window below bounds those.
        report.automatic = true;
        std::uint64_t largest = 1;
        for (const auto &f : plan) {
            largest = std::max(largest, f.raw);
        }
        const bool sdk = recipe.encoder == encoder_sdk;
        const auto encoder =
            sdk ? codec::lzma2_sdk_encoder_memory(recipe.level, recipe.extreme, dict_size(recipe),
                                                  largest)
                : codec::solid_encoder_memory(recipe.codec, recipe.level, largest,
                                              recipe.extreme, dict_size(recipe));
        const auto physical = physical_memory_bytes();
        const auto resident = resident_bytes();
        if (!encoder || (!options.memory_budget && !physical) || !resident) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "cannot read the memory budget for the workers"});
        }
        const auto budget = options.memory_budget
                                ? *options.memory_budget
                                : *physical / 100 * options.memory_budget_percent;
        const auto available = budget > *resident ? budget - *resident : 0;
        const auto per_worker = 2 * largest + *encoder;
        const std::uint64_t hardware = std::max(1U, std::thread::hardware_concurrency());
        // An SDK worker runs its match finder in a second thread and keeps about 1.5 CPUs busy
        // (DEV-060 / 061): round(cores / 1.4), at least 1; liblzma and Zstd keep every core.
        const auto cores = sdk ? std::max<std::uint64_t>(1, (hardware * 5 + 3) / 7) : hardware;
        const auto choice = choose_jobs(available, per_worker, cores, count);
        jobs = choice.jobs;
        // Frames past the first unwritten one wait as encoded bytes; the extra ones (up to one
        // per worker) only out of the budget left after the workers.
        const auto waiting_bound = largest + largest / 16 + (std::uint64_t{1} << 20);
        const auto held = static_cast<std::uint64_t>(choice.jobs) * per_worker;
        const auto slack = available > held ? available - held : 0;
        const auto extra = std::min<std::uint64_t>(choice.jobs, slack / waiting_bound);
        budget_window = std::min<std::size_t>(count, choice.jobs + static_cast<std::size_t>(extra));
        report.limited_by = choice.limited_by;
        report.budget_bytes = budget;
        report.resident_bytes = *resident;
        report.per_worker_bytes = per_worker;
        report.hardware_cores = hardware;
        report.cores = cores;
    }
    const auto deliver_frame = [&](std::size_t f) -> std::expected<void, Error> {
        auto bytes = std::move(*encoded[f]);
        encoded[f] = std::vector<std::byte>{}; // delivered: release the slot
        return deliver(f, bytes);
    };
    // After every frame: each split file's CRC32C from its pieces, in order. A file whose CRC32C
    // the layout read (dedup) must still have it; the pieces were read through separate opens.
    const auto finish_split_files = [&]() -> std::expected<JobsReport, Error> {
        for (std::size_t f = 0; f < count; ++f) {
            if (!plan[f].segment || plan[f].source_offset != 0) {
                continue;
            }
            const auto i = plan[f].members.front();
            auto crc = piece_crc[f];
            for (auto k = f + 1; k < count && plan[k].segment && plan[k].members.front() == i; ++k) {
                crc = crc32c_combine(crc, piece_crc[k], plan[k].raw);
            }
            if (plan[f].crc_known.front() != 0 && crc != entries[i].crc) {
                return std::unexpected(
                    Error{ErrorCode::io_error, "input changed while packing: " + entries[i].path});
            }
            entries[i].crc = crc;
        }
        return report;
    };
    const auto workers = std::min<std::size_t>(jobs, count);
    report.workers = std::max<std::size_t>(workers, 1);
    if (workers <= 1) {
        report.window = count == 0 ? 0 : 1;
        for (std::size_t f = 0; f < count; ++f) {
            if (stop.stop_requested()) {
                return std::unexpected(cancelled());
            }
            encode_one(f);
            if (!encoded[f]) {
                return std::unexpected(encoded[f].error());
            }
            if (auto r = deliver_frame(f); !r) {
                return std::unexpected(r.error());
            }
        }
        return finish_split_files();
    }
    const auto window = budget_window ? std::clamp(*budget_window, workers, count)
                                      : std::min(count, 2 * workers);
    report.window = window;
    std::mutex mutex;
    std::condition_variable progress;
    std::size_t next_take = 0, next_deliver = 0;
    std::vector<char> done(count, 0);
    bool failed = false, stopped = false;
    std::optional<Error> deliver_error;
    {
        std::vector<std::jthread> pool;
        pool.reserve(workers);
        for (std::size_t w = 0; w < workers; ++w) {
            pool.emplace_back([&] {
                for (;;) {
                    std::size_t f = 0;
                    {
                        std::unique_lock lock(mutex);
                        progress.wait(lock, [&] {
                            return failed || next_take == count ||
                                   next_take < next_deliver + window;
                        });
                        if (!failed && stop.stop_requested()) {
                            failed = stopped = true;
                            progress.notify_all();
                        }
                        if (failed || next_take == count) {
                            return;
                        }
                        f = next_take++;
                    }
                    encode_one(f);
                    std::lock_guard lock(mutex);
                    done[f] = 1;
                    failed = failed || !encoded[f];
                    while (!failed && next_deliver < count && done[next_deliver] != 0) {
                        if (auto r = deliver_frame(next_deliver); !r) {
                            deliver_error = r.error();
                            failed = true;
                            break;
                        }
                        ++next_deliver;
                    }
                    progress.notify_all();
                }
            });
        }
    } // joins
    if (deliver_error) {
        return std::unexpected(*deliver_error);
    }
    // Frames are taken in order, so the first undelivered frame that ran and failed is the
    // first failure in frame order (the error the serial path would report).
    for (std::size_t f = next_deliver; f < count; ++f) {
        if (done[f] != 0 && !encoded[f]) {
            return std::unexpected(encoded[f].error());
        }
    }
    if (stopped) {
        return std::unexpected(cancelled());
    }
    if (next_deliver != count) {
        return std::unexpected(Error{ErrorCode::io_error, "solid frames not all delivered"});
    }
    return finish_split_files();
}
} // namespace seedarc::experimental::solid
