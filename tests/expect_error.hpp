// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Review 2026-12-14 R30: a test of a refusal checks why it failed, not only that it failed, so a
// regression from one ErrorCode to another (malformed_archive becoming io_error, say) is caught.
// failed_with() returns whether `result` failed with exactly `code`; on a mismatch it prints what
// it got, and the caller's own check() prints the FAIL line.
#include "seedarc/error.hpp"

#include <algorithm>
#include <expected>
#include <initializer_list>
#include <iostream>
#include <string_view>

namespace test_error {
inline std::string_view name(seedarc::ErrorCode code) {
    using seedarc::ErrorCode;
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

// For the few refusals whose code legitimately depends on the host (which OS call refuses first);
// each call site says why it accepts more than one.
template <class T>
bool failed_with_any(const std::expected<T, seedarc::Error> &result,
                     std::initializer_list<seedarc::ErrorCode> codes) {
    if (result) {
        std::cerr << "  expected " << name(*codes.begin()) << ", got success\n";
        return false;
    }
    if (std::ranges::find(codes, result.error().code) == codes.end()) {
        std::cerr << "  expected " << name(*codes.begin()) << ", got " << name(result.error().code)
                  << ": " << result.error().message << '\n';
        return false;
    }
    return true;
}

template <class T>
bool failed_with(const std::expected<T, seedarc::Error> &result, seedarc::ErrorCode code) {
    return failed_with_any(result, {code});
}
} // namespace test_error
