// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/encode.hpp"

#include "codec/jpeg.hpp"
#include "codec/lzma_sdk.hpp"
#include "codec/solid.hpp"
#include "codec/x86_filter.hpp"
#include "seedarc/crc32c.hpp"
#include "solid/container_v2.hpp"
#include "solid/worker_errors.hpp"

#include <algorithm>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <new>
#include <string>
#include <system_error>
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

#ifdef __linux__
// The smallest cgroup v2 `memory.max` on the way from this process's cgroup up to the root; none
// when there is no limit or no cgroup v2 (a limit that cannot be read is no limit). hk1
// (2026-12-08): a task capped at 600 MiB on a 961 MB machine sized its workers by the machine and
// was OOM-killed.
std::optional<std::uint64_t> cgroup_memory_limit() {
    std::ifstream self("/proc/self/cgroup");
    std::string line, path;
    while (std::getline(self, line)) {
        if (line.starts_with("0::")) {
            path = line.substr(3);
        }
    }
    if (path.empty() || path.front() != '/' || path.find("/..") != std::string::npos) {
        return std::nullopt;
    }
    std::optional<std::uint64_t> limit;
    for (;;) {
        std::ifstream max("/sys/fs/cgroup" + (path == "/" ? std::string{} : path) + "/memory.max");
        std::string value;
        if (max >> value && value != "max" && !value.empty() &&
            value.find_first_not_of("0123456789") == std::string::npos && value.size() <= 19) {
            const std::uint64_t v = std::stoull(value);
            limit = limit ? std::min(*limit, v) : v;
        }
        if (path == "/") {
            break;
        }
        const auto slash = path.rfind('/');
        path = slash == 0 ? std::string{"/"} : path.substr(0, slash);
    }
    return limit;
}
#endif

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
                                                      std::span<const std::byte> joined,
                                                      const EncodeOptions &options,
                                                      const codec::EncodeWatch &watch) {
    if (f.encoder == encoder_sdk) {
        return codec::compress_lzma2_sdk(f.level, f.extreme, dict_size(f), joined,
                                         options.lzma2_block_bytes, options.lzma2_block_threads,
                                         watch);
    }
    if (options.lzma2_block_bytes != 0) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "LZMA2 blocks need the LZMA SDK encoder"});
    }
    return codec::compress_solid_codec(f.codec, f.level, joined, f.extreme, dict_size(f));
}

Error cancelled() { return {ErrorCode::cancelled, "packing cancelled"}; }

// Shows where the encoder is in one frame: the file there, and the frame's bytes and files so far.
// Used by one thread at a time.
class FrameWatch {
  public:
    FrameWatch(ProgressReporter &progress, const FramePlan &plan, std::span<const Entry> entries,
               const FileSource &files)
        : progress_(progress), plan_(plan), entries_(entries), files_(files) {}
    FrameWatch(const FrameWatch &) = delete;
    FrameWatch &operator=(const FrameWatch &) = delete;
    // A piece of a split file stays shown until its last piece is delivered.
    ~FrameWatch() {
        if (!plan_.segment) {
            progress_.finished(this);
        }
    }

    void reading(std::size_t file) {
        if (plan_.segment) {
            progress_.working_more(&entries_[file], entries_[file].path, 0, files_.size(file));
        } else {
            progress_.working(this, entries_[file].path, 0, files_.size(file));
        }
    }

    // The first `at` bytes of the frame are encoded.
    void encoded(std::uint64_t at) {
        at = std::clamp(at, at_, plan_.raw);
        // The check that follows the encoder takes about this share of the time, so the bar does
        // not stand still at the end of a frame that is the whole archive.
        const auto bytes = at - at / 32;
        ProgressAhead more{bytes - ahead_.bytes, 0};
        if (plan_.segment) {
            const auto file = plan_.members.front();
            progress_.working_more(&entries_[file], entries_[file].path, at - at_,
                                   files_.size(file), more);
        } else if (!plan_.members.empty()) {
            while (member_ + 1 < plan_.members.size() &&
                   start_ + files_.size(plan_.members[member_]) <= at) {
                start_ += files_.size(plan_.members[member_]);
                ++member_;
            }
            more.files = member_ - ahead_.files;
            const auto file = plan_.members[member_];
            progress_.working(this, entries_[file].path, at - start_, files_.size(file), more);
        }
        at_ = at;
        ahead_.bytes += more.bytes;
        ahead_.files += more.files;
    }

    // What was shown for the frame so far: to be settled when the frame is counted.
    [[nodiscard]] ProgressAhead ahead() const noexcept { return ahead_; }

  private:
    ProgressReporter &progress_;
    const FramePlan &plan_;
    std::span<const Entry> entries_;
    const FileSource &files_;
    std::uint64_t at_ = 0;
    std::size_t member_ = 0;  // the file at at_
    std::uint64_t start_ = 0; // and where it begins
    ProgressAhead ahead_{};
};

// Bytes set aside for the frames being encoded. One frame always goes ahead, however large.
class MemoryGate {
  public:
    explicit MemoryGate(std::uint64_t budget) : budget_(budget) {}

    // Holds its bytes until it goes out of scope.
    class Share {
      public:
        Share(MemoryGate &gate, std::uint64_t bytes) : gate_(gate), bytes_(bytes) {
            std::unique_lock lock(gate_.mutex_);
            gate_.freed_.wait(lock, [&] {
                return gate_.used_ == 0 ||
                       (gate_.used_ <= gate_.budget_ && bytes_ <= gate_.budget_ - gate_.used_);
            });
            gate_.used_ += bytes_;
        }
        Share(const Share &) = delete;
        Share &operator=(const Share &) = delete;
        ~Share() { keep(0); }
        // Gives back what is over `bytes`.
        void keep(std::uint64_t bytes) {
            if (bytes >= bytes_) {
                return;
            }
            {
                const std::scoped_lock lock(gate_.mutex_);
                gate_.used_ -= bytes_ - bytes;
            }
            bytes_ = bytes;
            gate_.freed_.notify_all();
        }

      private:
        MemoryGate &gate_;
        std::uint64_t bytes_;
    };

  private:
    std::mutex mutex_;
    std::condition_variable freed_;
    std::uint64_t budget_;
    std::uint64_t used_ = 0;
};
} // namespace

std::expected<std::uint64_t, Error> worker_pack_memory(const RecipeFields &recipe,
                                                       std::uint64_t frame) {
    // tier-fix-r1, India 2026-12-08 (SDK LZMA2 9e, --jobs 1, one 2150 MiB file): measured peaks
    // 0.75 / 1.15 / 4.30 GB for 64 MiB / 256 MiB / 1 GiB frames, 1.75 GB with a 128 MiB and 4.57 GB
    // with a 256 MiB dictionary; this sum is 1.00-1.12x those, the 1 GiB frame 9 MB under (the
    // process's own memory, which the callers add).
    const auto encoder = recipe.encoder == encoder_sdk
                             ? codec::lzma2_sdk_encoder_memory(recipe.level, recipe.extreme,
                                                               dict_size(recipe), frame)
                             : codec::solid_encoder_memory(recipe.codec, recipe.level, frame,
                                                           recipe.extreme, dict_size(recipe));
    if (!encoder) {
        return std::unexpected(encoder.error());
    }
    const auto decoder = codec::solid_decoder_memory(recipe.codec, frame);
    if (!decoder) {
        return std::unexpected(decoder.error());
    }
    return frame + std::max(*encoder, *decoder);
}

std::optional<std::uint64_t> memory_limit_bytes() {
    auto limit = physical_memory_bytes();
#ifdef __linux__
    if (const auto group = cgroup_memory_limit(); group) {
        limit = limit ? std::min(*limit, *group) : *group;
    }
#endif
    return limit;
}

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
                                               std::span<Entry> entries, const FileSource &files,
                                               const EncodeOptions &options,
                                               const DeliverFrame &deliver, std::stop_token stop) {
    const auto count = plan.size();
    // Empty until encode_one sets the slot (every path through it does); nothing reads a slot
    // before its frame is encoded. Review 2026-12-14 R17: a placeholder Error per frame was a
    // heap allocation per frame (its message is past the small-string buffer).
    std::vector<std::expected<std::vector<std::byte>, Error>> encoded(count);
    std::vector<std::uint32_t> piece_crc(count, 0); // split files: the CRC32C of each piece
    if (options.piece_crc != nullptr) {
        options.piece_crc->assign(count, 0);
    }
    if (options.jpeg_blocks != nullptr) {
        options.jpeg_blocks->assign(count, 0);
    }
    // Photos (ADR-0038) need anything up to 1 GiB each, known only once one is read: each sets
    // that much aside and gives back the rest. With an automatic worker count the other frames
    // count too, as the last of them may still be encoded beside the first photos.
    std::optional<MemoryGate> gate;
    const auto frame_cost = [&](const FramePlan &p) -> std::uint64_t {
        if (p.group == jpeg_group) {
            return codec::JpegLimits{}.encode_memory;
        }
        if (options.jobs) {
            return 0; // as many as the caller asked for
        }
        return p.group == store_group
                   ? p.raw
                   : worker_pack_memory(recipe, std::max<std::uint64_t>(p.raw, 1)).value_or(p.raw);
    };
    auto *const progress_reports =
        options.progress != nullptr && options.progress->active() ? options.progress : nullptr;
    std::vector<ProgressAhead> ahead(progress_reports != nullptr ? count : 0); // as `encoded`
    // Joins, encodes, then decodes the frame and compares it with what was joined.
    const auto encode_one = [&](std::size_t f) {
        try {
            const bool is_store = plan[f].group == store_group;
            const bool is_photo = plan[f].group == jpeg_group;
            std::optional<MemoryGate::Share> share;
            if (gate) {
                share.emplace(*gate, frame_cost(plan[f]));
            }
            if (stop.stop_requested()) { // the wait may have been long
                encoded[f] = std::unexpected(cancelled());
                return;
            }
            std::vector<std::byte> joined;
            joined.reserve(static_cast<std::size_t>(std::max<std::uint64_t>(plan[f].raw, 1)));
            const auto &members = plan[f].members;
            std::optional<FrameWatch> shown;
            if (progress_reports != nullptr) {
                shown.emplace(*progress_reports, plan[f], entries, files);
            }
            if (plan[f].segment) {
                if (shown) {
                    shown->reading(members.front());
                }
                auto added = files.append(members.front(), plan[f].source_offset, plan[f].raw,
                                          std::nullopt, joined);
                if (!added) {
                    encoded[f] = std::unexpected(added.error());
                    return;
                }
                piece_crc[f] = *added; // combined in frame order once every piece is done
                if (options.piece_crc != nullptr) {
                    (*options.piece_crc)[f] = *added;
                }
            }
            for (std::size_t m = 0; !plan[f].segment && m < members.size(); ++m) {
                const auto i = members[m];
                const bool known = plan[f].crc_known[m] != 0;
                const auto at = joined.size();
                if (shown) {
                    shown->reading(i);
                }
                auto added =
                    files.append(i, 0, files.size(i),
                                 known ? std::optional{entries[i].crc} : std::nullopt, joined);
                if (!added) {
                    encoded[f] = std::unexpected(added.error());
                    return;
                }
                entries[i].crc = *added; // each member belongs to one frame only; original bytes
                // ADR-0019 / ADR-0022: whole non-store files only (split pieces and store frames
                // never), after the CRC32C of the original.
                if (!is_store && !is_photo && recipe.filter == filter_x86) {
                    const auto file = std::span{joined}.subspan(at);
                    if (codec::x86_filter_applies(file)) {
                        codec::x86_filter_encode(file);
                    }
                }
            }
            if (is_photo) {
                const auto needs = [&share](std::uint64_t bytes) {
                    if (share) {
                        share->keep(bytes);
                    }
                };
                auto photo = codec::compress_jpeg(joined, {}, needs);
                if (!photo) {
                    encoded[f] = std::unexpected(std::move(photo.error()));
                    return;
                }
                if (options.jpeg_blocks != nullptr) {
                    (*options.jpeg_blocks)[f] = *photo ? (*photo)->blocks : 0;
                }
                if (*photo) {
                    joined = std::move((*photo)->bytes);
                }
            }
            if (is_store || is_photo) {
                // ADR-0022: store frames hold uncompressed bytes directly; CRC32C of every member
                // was already computed above.
                if (shown) {
                    shown->encoded(plan[f].raw);
                    ahead[f] = shown->ahead();
                }
                encoded[f] = std::move(joined);
                return;
            }
            if (joined.empty()) {
                joined.push_back(std::byte{0}); // retain a frame for all-empty files
            }
            // Also without progress reports: a frame can take minutes, and a stop should not wait.
            const auto watch = [&](std::uint64_t at) {
                if (shown) {
                    shown->encoded(at);
                }
                return !stop.stop_requested();
            };
            auto out = compress(recipe, joined, options, watch);
            if (shown && out) {
                shown->encoded(plan[f].raw);
                ahead[f] = shown->ahead();
            }
            if (!out) {
                encoded[f] = std::unexpected(out.error());
                return;
            }
            std::vector<std::byte> check(joined.size());
            const auto dictionary =
                options.recorded_dictionary
                    ? frame_facts(recipe, plan[f].group, joined.size()).dictionary
                    : 0;
            if (auto d = codec::decompress_solid_codec(recipe.codec, *out, check, stop, dictionary);
                !d) {
                if (d.error().code == ErrorCode::cancelled) {
                    encoded[f] = std::unexpected(cancelled());
                    return;
                }
                encoded[f] =
                    std::unexpected(Error{ErrorCode::integrity_error,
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
            encoded[f] =
                std::unexpected(Error{ErrorCode::resource_limit, "out of memory encoding a frame"});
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
        std::uint64_t largest_compressed = 0;
        std::uint64_t largest_store = 0;
        for (const auto &f : plan) {
            if (f.group == store_group || f.group == jpeg_group) { // photos: see `gate`
                largest_store = std::max(largest_store, f.raw);
            } else {
                largest_compressed =
                    std::max(largest_compressed, std::max<std::uint64_t>(f.raw, 1));
            }
        }
        const std::uint64_t largest =
            std::max<std::uint64_t>({std::uint64_t{1}, largest_compressed, largest_store});
        const bool sdk = largest_compressed > 0 && recipe.encoder == encoder_sdk;
        std::uint64_t compressed_worker = 0;
        if (largest_compressed > 0) {
            const auto worker = worker_pack_memory(recipe, largest_compressed);
            if (!worker) {
                return std::unexpected(Error{ErrorCode::resource_limit,
                                             "cannot read the memory budget for the workers"});
            }
            compressed_worker = *worker;
        }
        const auto physical = memory_limit_bytes();
        const auto resident = resident_bytes();
        if ((!options.memory_budget && !physical) || !resident) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "cannot read the memory budget for the workers"});
        }
        // Store frames need no codec state or decode-back buffer (~1x frame raw size).
        const auto per_worker = std::max({std::uint64_t{1}, compressed_worker, largest_store});
        // One worker that cannot fit in the memory there is at all would be killed part way
        // (hk1, 2026-12-08): refuse before the first frame. --jobs N skips this check.
        if (physical && per_worker > (*physical > *resident ? *physical - *resident : 0)) {
            return std::unexpected(
                Error{ErrorCode::resource_limit,
                      "one packing worker needs about " + std::to_string(per_worker >> 20) +
                          " MiB for this recipe's largest frame, more than the " +
                          std::to_string(*physical >> 20) +
                          " MiB of memory here; choose a faster tier or --max-pack-memory, or give "
                          "--jobs 1 to try anyway"});
        }
        const auto budget = options.memory_budget ? *options.memory_budget
                                                  : *physical / 100 * options.memory_budget_percent;
        const auto available = budget > *resident ? budget - *resident : 0;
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
    if (std::ranges::any_of(plan, [](const FramePlan &p) { return p.group == jpeg_group; })) {
        const auto physical = memory_limit_bytes().value_or(0);
        const auto resident = resident_bytes().value_or(0);
        const auto budget = options.memory_budget ? *options.memory_budget
                                                  : physical / 100 * options.memory_budget_percent;
        gate.emplace(budget > resident ? budget - resident : 0);
    }
    const auto deliver_frame = [&](std::size_t f) -> std::expected<void, Error> {
        auto bytes = std::move(*encoded[f]);
        encoded[f] = std::vector<std::byte>{}; // delivered: release the slot
        auto r = deliver(f, bytes);
        if (r && progress_reports != nullptr) {
            const auto &p = plan[f];
            const auto file = p.members.empty() ? 0 : p.members.front();
            const bool last = p.segment && p.source_offset + p.raw == files.size(file);
            progress_reports->settle(ahead[f]);
            progress_reports->add(p.raw, p.segment ? (last ? 1U : 0U) : p.members.size());
            if (last) {
                progress_reports->finished(&entries[file]);
            }
        }
        return r;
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
            for (auto k = f + 1; k < count && plan[k].segment && plan[k].members.front() == i;
                 ++k) {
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
    const auto window =
        budget_window ? std::clamp(*budget_window, workers, count) : std::min(count, 2 * workers);
    report.window = window;
    std::mutex mutex;
    std::condition_variable progress;
    std::size_t next_take = 0, next_deliver = 0;
    std::vector<char> done(count, 0);
    bool failed = false, stopped = false;
    // One thread at a time writes finished frames, in frame order, without holding the mutex
    // (REV-002): the others keep encoding meanwhile. The flag hands the job over under the mutex,
    // so each delivery sees the previous one's writes.
    bool delivering = false;
    std::optional<Error> deliver_error;
    bool started = false;
    {
        std::vector<std::jthread> pool;
        // Threads that start take every frame between them: one is enough.
        try {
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
                        std::unique_lock lock(mutex);
                        done[f] = 1;
                        failed = failed || !encoded[f];
                        progress.notify_all();
                        if (delivering) {
                            continue; // the thread writing now takes this frame when its turn comes
                        }
                        delivering = true;
                        while (!failed && next_deliver < count && done[next_deliver] != 0) {
                            const auto d = next_deliver;
                            lock.unlock();
                            // Only this thread touches frame d's slot now: done, not yet delivered.
                            auto r = catching("writing a frame", [&] { return deliver_frame(d); });
                            lock.lock();
                            if (!r) {
                                deliver_error = r.error();
                                failed = true;
                                break;
                            }
                            // Counted once written, so the window still bounds the bytes held.
                            ++next_deliver;
                            progress.notify_all();
                        }
                        delivering = false;
                        progress.notify_all();
                    }
                });
            }
        } catch (const std::system_error &) {
        } catch (const std::bad_alloc &) {
        }
        started = !pool.empty();
    } // joins
    if (!started) {
        return std::unexpected(Error{ErrorCode::resource_limit, "cannot start packing threads"});
    }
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
