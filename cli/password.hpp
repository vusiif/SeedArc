// SPDX-License-Identifier: GPL-3.0-or-later
// The password of an encrypted archive of another program (FMT-001, ADR-0023 D5): asked on the
// terminal with echo off, or the first line of standard input with --password-stdin; never taken
// from the arguments, never stored or logged. Only main.cpp includes this.
#pragma once

#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace seedarc::cli {
// Overwrites the characters before releasing them.
void wipe(std::string &s) noexcept;

// Whether standard input is an interactive terminal (a console on Windows).
[[nodiscard]] bool stdin_is_terminal() noexcept;

// Writes `prompt` to standard error and reads one line from the terminal without echo. nullopt
// without a terminal, at the end of input, on a read error or once `stop` is requested.
[[nodiscard]] std::optional<std::string> ask_password(std::string_view prompt,
                                                      std::stop_token stop);

// The first line of standard input, without its line end; nullopt if the input is empty or once
// `stop` is requested, also while nothing has arrived yet.
[[nodiscard]] std::optional<std::string> password_from_stdin(std::stop_token stop);
} // namespace seedarc::cli
