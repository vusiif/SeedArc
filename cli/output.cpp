// SPDX-License-Identifier: GPL-3.0-or-later
// What the CLI prints besides command results (moved out of main.cpp unchanged, review
// 2026-12-14 batch 4).
#include "output.hpp"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <iostream>
#include <optional>
#include <utility>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace seedarc::cli {
int exit_code(ErrorCode code) {
    switch (code) {
    case ErrorCode::malformed_archive:
    case ErrorCode::integrity_error:
    case ErrorCode::arithmetic_overflow:
        return 1;
    case ErrorCode::invalid_argument:
        return 2;
    case ErrorCode::not_implemented:
        return 3;
    case ErrorCode::cancelled:
        return 4;
    case ErrorCode::unsupported_feature:
    case ErrorCode::resource_limit:
    case ErrorCode::unsafe_path:
    case ErrorCode::io_error:
    case ErrorCode::output_conflict:
        return 5;
    }
    return 5;
}

namespace {
// The code point of the UTF-8 sequence starting at text[i] if it is one a terminal acts on or
// that reorders or breaks the visible line: C0 and DEL, C1 (U+0080..U+009F, 8-bit CSI and OSC
// among them), the bidirectional marks, embeddings, overrides and isolates (U+061C, U+200E,
// U+200F, U+202A..U+202E, U+2066..U+2069) and the line and paragraph separators (U+2028,
// U+2029); with its length in bytes. Archive paths may hold all but C0 and DEL (ADR-0005).
std::optional<std::pair<char32_t, std::size_t>> control_at(std::string_view text, std::size_t i) {
    const auto b = [&](std::size_t k) { return static_cast<unsigned char>(text[i + k]); };
    const auto c = b(0);
    if (c < 0x20 || c == 0x7f) {
        return std::pair{static_cast<char32_t>(c), std::size_t{1}};
    }
    if (c == 0xc2 && i + 1 < text.size() && b(1) >= 0x80 && b(1) <= 0x9f) {
        return std::pair{static_cast<char32_t>(b(1)), std::size_t{2}};
    }
    if (c == 0xd8 && i + 1 < text.size() && b(1) == 0x9c) {
        return std::pair{char32_t{0x061c}, std::size_t{2}};
    }
    if ((c == 0xe2) && i + 2 < text.size() && (b(1) == 0x80 || b(1) == 0x81)) {
        const auto cp = static_cast<char32_t>(0x2000 + ((b(1) & 0x3f) << 6) + (b(2) & 0x3f));
        if (cp == 0x200e || cp == 0x200f || (cp >= 0x2028 && cp <= 0x202e) ||
            (cp >= 0x2066 && cp <= 0x2069)) {
            return std::pair{cp, std::size_t{3}};
        }
    }
    return std::nullopt;
}

} // namespace

// Text for a person's terminal: every control_at code point shown as <U+XXXX> (review
// 2026-12-14 R20: an archive path could move the cursor, set the window title or reorder what
// is shown). Everything else is unchanged.
std::string terminal_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        if (const auto control = control_at(text, i)) {
            constexpr char hex[] = "0123456789ABCDEF";
            out += "<U+";
            for (int shift = 12; shift >= 0; shift -= 4) {
                out += hex[(control->first >> shift) & 15];
            }
            out += '>';
            i += control->second;
        } else {
            out += text[i++];
        }
    }
    return out;
}

bool stdout_is_terminal() {
#ifdef _WIN32
    return _isatty(_fileno(stdout)) != 0;
#else
    return ::isatty(STDOUT_FILENO) != 0;
#endif
}

int report_error(const Error &error) {
    std::cerr << "seedarc: " << terminal_text(error.message) << '\n';
    return exit_code(error.code);
}

int usage_error(std::string message) {
    return report_error({ErrorCode::invalid_argument, std::move(message)});
}

// JSON string; besides what JSON requires, DEL, C1, the bidirectional controls and U+2028 /
// U+2029 are escaped too (review 2026-12-14 R20), so the text is safe to show and to embed.
std::string json_string(std::string_view value) {
    std::string out = "\"";
    for (std::size_t i = 0; i < value.size();) {
        const auto raw = value[i];
        if (raw == '"' || raw == '\\') {
            out += '\\';
            out += raw;
            ++i;
        } else if (const auto control = control_at(value, i)) {
            constexpr char hex[] = "0123456789abcdef";
            out += "\\u";
            for (int shift = 12; shift >= 0; shift -= 4) {
                out += hex[(control->first >> shift) & 15];
            }
            i += control->second;
        } else {
            out += raw;
            ++i;
        }
    }
    return out + '"';
}

std::string_view code_name(ErrorCode code) {
    switch (code) {
    case ErrorCode::invalid_argument:
        return "invalid_argument";
    case ErrorCode::arithmetic_overflow:
        return "arithmetic_overflow";
    case ErrorCode::not_implemented:
        return "not_implemented";
    case ErrorCode::malformed_archive:
        return "malformed_archive";
    case ErrorCode::unsupported_feature:
        return "unsupported_feature";
    case ErrorCode::resource_limit:
        return "resource_limit";
    case ErrorCode::unsafe_path:
        return "unsafe_path";
    case ErrorCode::io_error:
        return "io_error";
    case ErrorCode::output_conflict:
        return "output_conflict";
    case ErrorCode::integrity_error:
        return "integrity_error";
    case ErrorCode::cancelled:
        return "cancelled";
    }
    return "unknown";
}

// Nanoseconds since 1970 as 2020-01-02T03:04:05.123456789Z (also before 1970).
std::string utc_text(std::int64_t ns) {
    using namespace std::chrono;
    constexpr std::int64_t per_day = 86'400'000'000'000;
    auto days_since = ns / per_day;
    auto in_day = ns % per_day;
    if (in_day < 0) {
        --days_since;
        in_day += per_day;
    }
    const year_month_day ymd{sys_days{days{days_since}}};
    const auto seconds = in_day / 1'000'000'000;
    // One formatting call (review 2026-12-14 R24: about 15 strings per line before); snprintf
    // instead of std::format keeps <format> out of the CLI (SLIM-005, same text). int64
    // nanoseconds span the years 1677-2262, so the text is always 30 characters.
    char text[40];
    const int length = std::snprintf(
        text, sizeof text, "%04d-%02u-%02uT%02lld:%02lld:%02lld.%09lldZ",
        static_cast<int>(ymd.year()), static_cast<unsigned>(ymd.month()),
        static_cast<unsigned>(ymd.day()), static_cast<long long>(seconds / 3600),
        static_cast<long long>(seconds / 60 % 60), static_cast<long long>(seconds % 60),
        static_cast<long long>(in_day % 1'000'000'000));
    if (length < 0 || static_cast<std::size_t>(length) >= sizeof text) {
        return {};
    }
    return std::string(text, static_cast<std::size_t>(length));
}
} // namespace seedarc::cli
