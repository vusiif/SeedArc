// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The reports of seedarc::experimental::ProgressCallback (GUI-001): one phase at a time, calls
// serialized, throttled, and isolated from the operation (an exception from the callback stops the
// reports, never the work). Internal to libseedarc.

#include "seedarc/solid_archive.hpp"

#include <algorithm>
#include <cstdint>
#include <mutex>

namespace seedarc::experimental::solid {
class ProgressReporter {
  public:
    // `callback` may be empty (then every call here does nothing); it must outlive the reporter.
    explicit ProgressReporter(const ProgressCallback &callback) noexcept
        : callback_(callback ? &callback : nullptr) {}
    ProgressReporter(const ProgressReporter &) = delete;
    ProgressReporter &operator=(const ProgressReporter &) = delete;

    // Starts `phase` with done = 0. `total` 0 means not known in advance.
    void begin(ProgressPhase phase, std::uint64_t total) {
        if (callback_ == nullptr) {
            return;
        }
        const std::lock_guard lock(mutex_);
        now_ = {phase, 0, total};
        // At least 1 MiB, and about a thousandth of the total, between two reports.
        step_ = std::max<std::uint64_t>(std::uint64_t{1} << 20, total / 1000);
        reported_ = 0;
        call();
    }

    // `bytes` more of the current phase done; from any thread.
    void add(std::uint64_t bytes) {
        if (callback_ == nullptr || bytes == 0) {
            return;
        }
        const std::lock_guard lock(mutex_);
        const auto room = now_.total == 0 ? UINT64_MAX - now_.done : now_.total - now_.done;
        now_.done += std::min(bytes, room);
        if (now_.done - reported_ >= step_ && now_.done != now_.total) {
            call();
        }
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
        call();
    }

  private:
    void call() {
        if (broken_) {
            return;
        }
        reported_ = now_.done;
        try {
            (*callback_)(now_);
        } catch (...) {
            broken_ = true; // documented: the operation goes on without reports
        }
    }

    const ProgressCallback *callback_;
    std::mutex mutex_;
    Progress now_{};
    std::uint64_t step_ = 0;
    std::uint64_t reported_ = 0;
    bool broken_ = false;
};
} // namespace seedarc::experimental::solid
