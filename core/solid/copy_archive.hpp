// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// An archive's own bytes from one place to another, nothing decoded or compressed: slice, join,
// encrypt and decrypt. Internal to libseedarc.

#include "seedarc/error.hpp"
#include "solid/decode.hpp"
#include "solid/progress.hpp"

#include <cstddef>
#include <expected>
#include <functional>
#include <span>
#include <stop_token>

namespace seedarc::experimental::solid {
// The whole archive in order, each frame against the SHA-256 the index has for it. Counts the bytes
// in the phase `progress` is in.
[[nodiscard]] std::expected<void, Error> copy_archive_bytes(
    ArchiveFile &from,
    const std::function<std::expected<void, Error>(std::span<const std::byte>)> &append,
    ProgressReporter &progress, const std::stop_token &stop);
} // namespace seedarc::experimental::solid
