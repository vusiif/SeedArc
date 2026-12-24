// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The reports of seedarc::experimental::ProgressCallback (GUI-001): one phase at a time, calls
// serialized, throttled, and isolated from the operation (an exception from the callback stops the
// reports, never the work). Internal to libseedarc.

#include "seedarc/solid_archive.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <vector>

namespace seedarc::experimental::solid {
// Work done on something not finished yet (a frame in the encoder): shown, but not counted until
// settle() takes this back and add() has the real bytes.
struct ProgressAhead {
    std::uint64_t bytes = 0;
    std::uint64_t files = 0;
};

class ProgressReporter {
  public:
    // `callback` may be empty (then every call here does nothing); it must outlive the reporter.
    explicit ProgressReporter(const ProgressCallback &callback) noexcept
        : callback_(callback ? &callback : nullptr) {}
    ProgressReporter(const ProgressReporter &) = delete;
    ProgressReporter &operator=(const ProgressReporter &) = delete;

    // Whether anybody listens: without a callback every call here does nothing.
    [[nodiscard]] bool active() const noexcept { return callback_ != nullptr; }

    // Starts `phase` with done = 0. `total` or `files` 0 means not known in advance.
    void begin(ProgressPhase phase, std::uint64_t total, std::uint64_t files = 0) {
        if (callback_ == nullptr) {
            return;
        }
        const std::lock_guard lock(mutex_);
        now_ = {};
        now_.phase = phase;
        now_.total = total;
        now_.files_total = files;
        done_ = files_done_ = 0;
        ahead_ = {};
        keys_.clear();
        files_.clear();
        // At least 1 MiB, and about a thousandth of the total, between two reports.
        step_ = std::max<std::uint64_t>(std::uint64_t{1} << 20, total / 1000);
        reported_ = 0;
        call();
    }

    // `bytes` and `files` more of the current phase done; from any thread, as everything below.
    void add(std::uint64_t bytes, std::uint64_t files = 0) {
        if (callback_ == nullptr || (bytes == 0 && files == 0)) {
            return;
        }
        const std::lock_guard lock(mutex_);
        done_ += std::min(bytes, UINT64_MAX - done_);
        files_done_ += files;
        update();
    }

    // The file `key` stands for is at `done` of `size` bytes; `ahead` is added to what is shown.
    // One key shows one file at a time: a new path replaces the last one.
    void working(const void *key, std::string_view path, std::uint64_t done, std::uint64_t size,
                 ProgressAhead ahead = {}) {
        set_file(key, path, done, false, size, ahead);
    }
    // The same for a file several threads work on: `more` bytes on top of what it had.
    void working_more(const void *key, std::string_view path, std::uint64_t more,
                      std::uint64_t size, ProgressAhead ahead = {}) {
        set_file(key, path, more, true, size, ahead);
    }
    // `key` is no longer worked on. Shown with the next report.
    void finished(const void *key) {
        if (callback_ == nullptr) {
            return;
        }
        const std::lock_guard lock(mutex_);
        if (const auto it = std::ranges::find(keys_, key); it != keys_.end()) {
            files_.erase(files_.begin() + (it - keys_.begin()));
            keys_.erase(it);
        }
    }
    // Takes back an amount given to working(), right before its real bytes are added (the other way
    // round they would show twice). What was shown stays, so nothing falls.
    void settle(ProgressAhead ahead) {
        if (callback_ == nullptr) {
            return;
        }
        const std::lock_guard lock(mutex_);
        ahead_.bytes -= std::min(ahead.bytes, ahead_.bytes);
        ahead_.files -= std::min(ahead.files, ahead_.files);
    }

    // The current phase completed: done = total (when the total is known), reported once.
    void end() {
        if (callback_ == nullptr) {
            return;
        }
        const std::lock_guard lock(mutex_);
        if (now_.total != 0) {
            now_.done = now_.total;
        }
        if (now_.files_total != 0) {
            now_.files_done = now_.files_total;
        }
        keys_.clear();
        files_.clear();
        call();
    }

  private:
    using Clock = std::chrono::steady_clock;

    void set_file(const void *key, std::string_view path, std::uint64_t done, bool more,
                  std::uint64_t size, ProgressAhead ahead) {
        if (callback_ == nullptr) {
            return;
        }
        const std::lock_guard lock(mutex_);
        auto k = static_cast<std::size_t>(std::ranges::find(keys_, key) - keys_.begin());
        try {
            if (k == keys_.size()) {
                keys_.reserve(k + 1);
                files_.emplace_back();
                keys_.push_back(key);
            }
            auto &file = files_[k];
            if (file.path != path) {
                file.done = 0;
                file.path = path;
            }
            file.size = size;
            file.done = std::min(size, more ? file.done + done : done);
        } catch (const std::bad_alloc &) { // reports are never worth failing for
            files_.resize(keys_.size());
        }
        ahead_.bytes += ahead.bytes;
        ahead_.files += ahead.files;
        update();
    }

    // What to show from the counts, then a report if one is due.
    void update() {
        const auto shown = [](std::uint64_t done, std::uint64_t ahead, std::uint64_t total) {
            const auto sum = done + std::min(ahead, UINT64_MAX - done);
            return total == 0 ? sum : std::min(sum, total);
        };
        now_.done = std::max(now_.done, shown(done_, ahead_.bytes, now_.total));
        now_.files_done =
            std::max(now_.files_done, shown(files_done_, ahead_.files, now_.files_total));
        if (now_.done == now_.total && now_.total != 0) {
            return; // end() reports it
        }
        if (now_.done - reported_ >= step_ || Clock::now() - called_ >= interval) {
            call();
        }
    }

    void call() {
        if (broken_) {
            return;
        }
        reported_ = now_.done;
        called_ = Clock::now();
        now_.files = files_;
        try {
            (*callback_)(now_);
        } catch (...) {
            broken_ = true; // documented: the operation goes on without reports
        }
    }

    const ProgressCallback *callback_;
    std::mutex mutex_;
    Progress now_{};
    static constexpr std::chrono::milliseconds interval{100};
    std::uint64_t done_ = 0; // finished; now_ holds what is shown
    std::uint64_t files_done_ = 0;
    ProgressAhead ahead_{};
    // The files in hand and whose they are, position by position: as many as threads.
    std::vector<const void *> keys_;
    std::vector<ProgressFile> files_;
    std::uint64_t step_ = 0;
    std::uint64_t reported_ = 0;
    Clock::time_point called_{};
    bool broken_ = false;
};
} // namespace seedarc::experimental::solid
