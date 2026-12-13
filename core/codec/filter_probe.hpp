// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Research-only (research/ideas/smallest-order-filter-r0.md, ADR-0019's pre-adoption measurement):
// liblzma's x86 BCJ filter as a plain
// byte transform, so a research tool can filter single files and still put them in one LZMA2
// stream. Built into the research codec library only; no archive format or decoder uses it.
//
// The transform is liblzma's own: forward encodes with the raw chain [x86, LZMA2 preset 0] and
// decodes that stream with [LZMA2] alone, which yields the filter's output; inverse encodes with
// [LZMA2 preset 0] and decodes with [x86, LZMA2]. Positions count from the start of `input` (start
// offset 0). The output has the size of the input.

#include "seedarc/error.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>

namespace seedarc::experimental::codec::research {
inline constexpr std::size_t max_filter_bytes = std::size_t{1} << 30;

[[nodiscard]] std::expected<std::vector<std::byte>, Error>
bcj_x86_forward(std::span<const std::byte> input);
[[nodiscard]] std::expected<std::vector<std::byte>, Error>
bcj_x86_inverse(std::span<const std::byte> input);

// ADR-0019 decision 3: liblzma's single-call x86 BCJ, in place, positions starting at
// `start_offset`. Returns the bytes processed; at most 4 at the end stay unfiltered.
std::size_t bcj_x86_encode_in_place(std::uint32_t start_offset, std::span<std::byte> buf) noexcept;
std::size_t bcj_x86_decode_in_place(std::uint32_t start_offset, std::span<std::byte> buf) noexcept;
} // namespace seedarc::experimental::codec::research
