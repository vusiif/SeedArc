// SPDX-License-Identifier: GPL-3.0-or-later
// See password.hpp.
#include "password.hpp"

#include <iostream>
#include <iterator>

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
constexpr std::size_t reserve =
    256; // also keeps it out of the string object itself, which a move would copy

template <class C> void wipe_chars(std::basic_string<C> &s) noexcept {
    s.resize(s.capacity()); // what is behind its end too; allocates nothing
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

std::optional<std::string> ask_password(std::string_view prompt, std::stop_token stop) {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(in, &mode) || stop.stop_requested()) {
        return std::nullopt;
    }
    std::cerr << prompt << std::flush;
    SetConsoleMode(in, (mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT)) | ENABLE_LINE_INPUT |
                           ENABLE_PROCESSED_INPUT);
    std::wstring line;
    line.reserve(reserve);
    wchar_t buffer[64];
    bool ended = false;
    while (!ended && !stop.stop_requested()) {
        DWORD got = 0;
        // Ctrl+C ends the read (the cancellation handler, when one is installed, requests stop).
        if (!ReadConsoleW(in, buffer, static_cast<DWORD>(std::size(buffer)), &got, nullptr) ||
            got == 0) {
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
    SetConsoleMode(in, mode);
    std::cerr << '\n';
    std::optional<std::string> out;
    if (ended && !stop.stop_requested()) {
        out.emplace();
        if (!line.empty()) {
            const int n =
                WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), nullptr,
                                    0, nullptr, nullptr);
            if (n > 0) {
                out->reserve(reserve);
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
#else
bool stdin_is_terminal() noexcept { return isatty(STDIN_FILENO) != 0; }

std::optional<std::string> ask_password(std::string_view prompt, std::stop_token stop) {
    termios old{};
    if (isatty(STDIN_FILENO) == 0 || tcgetattr(STDIN_FILENO, &old) != 0 || stop.stop_requested()) {
        return std::nullopt;
    }
    std::cerr << prompt << std::flush;
    termios quiet = old;
    quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
    std::string line;
    line.reserve(reserve);
    bool ended = false;
    // Polled, so a cancellation (SIGINT is received by a waiting thread, see console.hpp) ends
    // the prompt instead of leaving read() blocked until Enter.
    while (!ended && !stop.stop_requested()) {
        pollfd p{STDIN_FILENO, POLLIN, 0};
        const int ready = poll(&p, 1, 200);
        if (ready < 0 && errno != EINTR) {
            break;
        }
        if (ready <= 0) {
            continue;
        }
        char c = 0;
        const auto got = read(STDIN_FILENO, &c, 1);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got != 1) {
            break; // end of input or an error
        }
        if (c == '\n') {
            ended = true;
        } else {
            line.push_back(c);
        }
        c = 0;
    }
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
    std::cerr << '\n';
    std::optional<std::string> out;
    if (ended && !stop.stop_requested()) {
        out.emplace(std::move(line));
    } else {
        wipe_chars(line);
    }
    return out;
}
#endif

std::optional<std::string> password_from_stdin() {
    std::string line;
    line.reserve(reserve);
    if (!std::getline(std::cin, line) && line.empty()) {
        return std::nullopt;
    }
    if (!line.empty() && line.back() == '\r') {
        line.back() = '\0';
        line.pop_back();
    }
    return line;
}
} // namespace seedarc::cli
