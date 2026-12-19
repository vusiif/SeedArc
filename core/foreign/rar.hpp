// SPDX-License-Identifier: GPL-3.0-or-later
// RAR archives through unrarun (ADR-0024). Only rar.cpp includes unrarun's headers.
#pragma once

#include "foreign/run.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <span>

namespace seedarc::experimental::foreign {
// What the first bytes of a file say: RAR 5 (RAR 7 shares its signature), an older RAR (4.x and
// 1.5..2.x, or the 1.4 signature), or not RAR. Only offset 0 counts: self-extractors are not
// recognised.
enum class RarSignature { none, rar5, old };
[[nodiscard]] RarSignature rar_signature(std::span<const std::byte> head) noexcept;

// Lists or extracts the RAR 5 archive `path` through `run`, other volumes of a set included.
[[nodiscard]] std::expected<void, Error> read_rar(const std::filesystem::path &path, Run &run);
} // namespace seedarc::experimental::foreign
