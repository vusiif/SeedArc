// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Cancellation from Ctrl+C or signals, and the console's output code page (moved out of
// main.cpp unchanged, review 2026-12-14 batch 4). Only main.cpp includes it.
#include <stop_token>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <ctime>
#include <thread>

#include <signal.h>
#endif

namespace seedarc::cli {
inline std::stop_source &cancellation() {
    static std::stop_source source;
    return source;
}

#ifdef _WIN32
inline BOOL WINAPI on_console_event(DWORD) {
    cancellation().request_stop(); // the running operation cleans up and exits with code 4
    return TRUE;
}

// Ctrl+C / Ctrl+Break / closing the console request cancellation while a command runs. The
// handler is removed when the command ends, before the static stop_source can be destroyed
// (REV-002 3.2 item 6).
class CancelOnConsoleEvent {
  public:
    CancelOnConsoleEvent() : installed_(SetConsoleCtrlHandler(on_console_event, TRUE) != FALSE) {}
    CancelOnConsoleEvent(const CancelOnConsoleEvent &) = delete;
    CancelOnConsoleEvent &operator=(const CancelOnConsoleEvent &) = delete;
    ~CancelOnConsoleEvent() {
        if (installed_) {
            SetConsoleCtrlHandler(on_console_event, FALSE);
        }
    }

  private:
    bool installed_;
};
#else
// SIGINT / SIGTERM / SIGHUP request cancellation (the operation cleans up and exits with code
// 4), as Ctrl+C does on Windows. The signals are blocked and received by a dedicated thread with
// sigtimedwait, so no work happens in a signal handler (request_stop is not async-signal-safe).
// The signals are blocked before any worker thread starts, so the workers inherit the mask.
// SIGUSR2 is blocked too and only wakes the waiter when the command ends: without it the waiter
// noticed the end only after its sigtimedwait timed out, and every command waited up to that
// timeout (100 ms) before exiting (perceived-speed-r1 smoke test, 2026-12-10).
class CancelOnSignal {
  public:
    CancelOnSignal() {
        sigemptyset(&signals_);
        sigaddset(&signals_, SIGINT);
        sigaddset(&signals_, SIGTERM);
        sigaddset(&signals_, SIGHUP);
        sigaddset(&signals_, wake_signal);
        if (pthread_sigmask(SIG_BLOCK, &signals_, nullptr) != 0) {
            return; // signals keep their default action
        }
        waiter_ = std::jthread{[this](std::stop_token done) {
            const timespec interval{1, 0}; // a fallback only; the destructor wakes the waiter
            while (!done.stop_requested()) {
                const int got = sigtimedwait(&signals_, nullptr, &interval);
                if (got > 0 && got != wake_signal) {
                    cancellation().request_stop();
                }
            }
        }};
    }
    CancelOnSignal(const CancelOnSignal &) = delete;
    CancelOnSignal &operator=(const CancelOnSignal &) = delete;
    ~CancelOnSignal() {
        if (waiter_.joinable()) {
            waiter_.request_stop();
            // A blocked signal stays pending, so the wake-up is not lost even if the waiter is
            // not inside sigtimedwait yet. The jthread joins after this body.
            pthread_kill(waiter_.native_handle(), wake_signal);
        }
    }

  private:
    static constexpr int wake_signal = SIGUSR2;
    sigset_t signals_{};
    std::jthread waiter_;
};
#endif

#ifdef _WIN32
// Output is UTF-8: a console shows it as such while the command runs, and gets its own code
// page back afterwards (review 2026-12-14 R23). Nothing changes without a console.
struct Utf8Console {
    UINT previous = GetConsoleOutputCP(); // 0 without a console
    Utf8Console() {
        if (previous != 0 && previous != CP_UTF8) {
            SetConsoleOutputCP(CP_UTF8);
        }
    }
    ~Utf8Console() {
        if (previous != 0 && previous != CP_UTF8) {
            SetConsoleOutputCP(previous);
        }
    }
    Utf8Console(const Utf8Console &) = delete;
    Utf8Console &operator=(const Utf8Console &) = delete;
};
#endif
} // namespace seedarc::cli
