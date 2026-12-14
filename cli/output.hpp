// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What the CLI prints besides command results: errors with their exit codes, text escaped for a
// terminal or JSON, times (moved out of main.cpp unchanged, review 2026-12-14 batch 4).
#include "seedarc/error.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace seedarc::cli {
int exit_code(ErrorCode code);
// Text for a person's terminal: controls that move the cursor, reorder or break the line are
// shown as <U+XXXX>.
std::string terminal_text(std::string_view text);
bool stdout_is_terminal();
// Prints "seedarc: message" to stderr; returns the error's exit code.
int report_error(const Error &error);
int usage_error(std::string message);
// A JSON string literal, controls escaped as in terminal_text.
std::string json_string(std::string_view value);
std::string_view code_name(ErrorCode code);
// Nanoseconds since 1970 as 2020-01-02T03:04:05.123456789Z (also before 1970).
std::string utc_text(std::int64_t ns);
} // namespace seedarc::cli
