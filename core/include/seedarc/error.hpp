// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <string_view>

namespace seedarc {
enum class ErrorCode {
    invalid_argument,
    arithmetic_overflow,
    not_implemented,
    malformed_archive,
    unsupported_feature,
    resource_limit,
    unsafe_path,
    io_error,
    output_conflict,
    integrity_error,
    // The caller requested cancellation (std::stop_token); not an I/O or data failure.
    cancelled
};

struct Error {
    ErrorCode code;
    std::string message;
};

// The messages of the two invalid_argument errors that mean "ask the user for a password" of a
// SeedArc archive (ADR-0034); foreign_archive.hpp has those of other archives.
inline constexpr std::string_view password_needed =
    "the archive is encrypted: a password is needed";
inline constexpr std::string_view wrong_password = "wrong password";
} // namespace seedarc
