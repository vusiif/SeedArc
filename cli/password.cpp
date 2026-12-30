// SPDX-License-Identifier: GPL-3.0-or-later
// See password.hpp.
#include "password.hpp"

#include <chrono>
#include <iostream>
#include <iterator>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <poll.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace seedarc::cli {
namespace {
constexpr std::size_t reserve = 256; // fewer reallocations, so fewer stale copies in freed memory

template <class C> void wipe_chars(std::basic_string<C> &s) noexcept {
    volatile C *p = s.data();
    for (std::size_t i = 0; i < s.size(); ++i) {
        p[i] = C{};
    }
    s.clear();
}
} // namespace

void wipe(std::string &s) noexcept { wipe_chars(s); }

#ifdef _WIN32
bool stdin_is_terminal() noexcept {
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
}

namespace {
// One line from the console, as UTF-8.
std::optional<std::string> console_line(HANDLE in, const std::stop_token &stop) {
    std::wstring line;
    line.reserve(reserve);
    wchar_t buffer[64];
    bool ended = false;
    while (!ended && !stop.stop_requested()) {
        DWORD got = 0;
        SetLastError(ERROR_SUCCESS);
        const BOOL read =
            ReadConsoleW(in, buffer, static_cast<DWORD>(std::size(buffer)), &got, nullptr);
        if (!read || got == 0) {
            // Ctrl+C ends the read; the handler that requests stop runs on a thread of its own and
            // may come later.
            const bool interrupted = GetLastError() == ERROR_OPERATION_ABORTED;
            for (int i = 0; interrupted && !stop.stop_requested() && i < 200; ++i) {
                Sleep(10);
            }
            break;
        }
        for (DWORD i = 0; i < got && !ended; ++i) {
            if (buffer[i] == L'\n') {
                ended = true;
            } else if (buffer[i] != L'\r') {
                line.push_back(buffer[i]);
            }
        }
    }
    SecureZeroMemory(buffer, sizeof(buffer));
    std::optional<std::string> out;
    if (ended && !stop.stop_requested()) {
        out.emplace();
        if (!line.empty()) {
            const int n =
                WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), nullptr,
                                    0, nullptr, nullptr);
            if (n > 0) {
                out->resize(static_cast<std::size_t>(n));
                WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()),
                                    out->data(), n, nullptr, nullptr);
            } else {
                out.reset(); // not convertible (a lone surrogate)
            }
        }
    }
    wipe_chars(line);
    return out;
}

// One byte of standard input: false at its end, on an error or once `stop` is requested. An empty
// pipe is asked again and again, since a read of it could not be cancelled.
bool read_byte(HANDLE in, bool pipe, const std::stop_token &stop, char &c) {
    while (pipe && !stop.stop_requested()) {
        DWORD waiting = 0;
        if (!PeekNamedPipe(in, nullptr, 0, nullptr, &waiting, nullptr) || waiting != 0) {
            break; // the read tells the end of the pipe
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    DWORD got = 0;
    return !stop.stop_requested() && ReadFile(in, &c, 1, &got, nullptr) && got == 1;
}
} // namespace

std::optional<std::string> ask_password(std::string_view prompt, std::stop_token stop) {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(in, &mode) || stop.stop_requested()) {
        return std::nullopt;
    }
    std::cerr << prompt << std::flush;
    struct RestoreMode {
        HANDLE handle;
        DWORD mode;
        ~RestoreMode() {
            SetConsoleMode(handle, mode);
            std::cerr << '\n';
        }
    } const restore{in, mode};
    SetConsoleMode(in, (mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT)) | ENABLE_LINE_INPUT |
                           ENABLE_PROCESSED_INPUT);
    return console_line(in, stop);
}
#else
namespace {
// One byte of standard input: false at its end, on an error or once `stop` is requested. Polled,
// so a cancellation (SIGINT is received by a waiting thread, see console.hpp) ends the wait
// instead of leaving read() blocked until something arrives.
bool read_byte(const std::stop_token &stop, char &c) {
    while (!stop.stop_requested()) {
        pollfd p{STDIN_FILENO, POLLIN, 0};
        const int ready = poll(&p, 1, 200);
        if (ready < 0 && errno != EINTR) {
            return false;
        }
        if (ready <= 0) {
            continue;
        }
        const auto got = read(STDIN_FILENO, &c, 1);
        if (got < 0 && (errno == EINTR || errno == EAGAIN)) {
            continue;
        }
        return got == 1;
    }
    return false;
}
} // namespace

bool stdin_is_terminal() noexcept { return isatty(STDIN_FILENO) != 0; }

std::optional<std::string> ask_password(std::string_view prompt, std::stop_token stop) {
    constexpr std::size_t max_password_bytes = 64 * 1024;
    termios old{};
    if (isatty(STDIN_FILENO) == 0 || tcgetattr(STDIN_FILENO, &old) != 0 || stop.stop_requested()) {
        return std::nullopt;
    }
    std::cerr << prompt << std::flush;
    struct RestoreTermios {
        termios old;
        ~RestoreTermios() {
            tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
            std::cerr << '\n';
        }
    } const restore{old};
    termios quiet = old;
    quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
    std::string line;
    line.reserve(reserve);
    bool ended = false;
    bool too_long = false;
    for (char c = 0; !ended && read_byte(stop, c); c = 0) {
        if (c == '\n') {
            ended = true;
        } else if (line.size() >= max_password_bytes) {
            too_long = true;
            break;
        } else {
            line.push_back(c);
        }
    }
    std::optional<std::string> out;
    if (ended && !too_long && !stop.stop_requested()) {
        out.emplace(std::move(line));
    } else {
        wipe_chars(line);
    }
    return out;
}
#endif

std::optional<std::string> password_from_stdin(std::stop_token stop) {
    constexpr std::size_t max_password_bytes = 64 * 1024;
#ifdef _WIN32
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (stdin_is_terminal()) {
        return console_line(in, stop);
    }
    const auto next = [in, pipe = GetFileType(in) == FILE_TYPE_PIPE, &stop](char &c) {
        return read_byte(in, pipe, stop, c);
    };
#else
    const auto next = [&stop](char &c) { return read_byte(stop, c); };
#endif
    std::string line;
    line.reserve(reserve);
    bool ended = false;
    bool too_long = false;
    for (char c = 0; !ended && next(c); c = 0) {
        if (c == '\n') {
            ended = true;
        } else if (line.size() >= max_password_bytes) {
            too_long = true;
            break;
        } else {
            line.push_back(c);
        }
    }
    if (too_long || stop.stop_requested() || (!ended && line.empty())) {
        wipe_chars(line);
        return std::nullopt;
    }
    if (!line.empty() && line.back() == '\r') {
        line.back() = '\0';
        line.pop_back();
    }
    return line;
}
} // namespace seedarc::cli
