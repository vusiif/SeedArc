// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Reed-Solomon over GF(2^8), polynomial 0x11D, with a Cauchy matrix (ADR-0033). Of k data shards
// and m parity shards, k + m <= 256, any k give back all the others:
//
//   parity r = sum over c of cauchy(k, r, c) * data c,  cauchy(k, r, c) = 1 / ((k + r) xor c)
//
// Every byte position is a code of its own, so shards can be worked on in pieces of any size.
// Internal to libseedarc.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace seedarc::experimental::codec {
inline constexpr unsigned max_shards = 256;

[[nodiscard]] std::uint8_t gf_multiply(std::uint8_t a, std::uint8_t b) noexcept;
// k + r must be below 256, c below k.
[[nodiscard]] std::uint8_t cauchy(unsigned k, unsigned r, unsigned c) noexcept;

// Both ways give the same bytes; `fastest` is chosen by the processor.
enum class GfWay : std::uint8_t { fastest, table };
// out ^= factor * in, for spans of the same size.
void gf_add_scaled(std::span<std::byte> out, std::span<const std::byte> in, std::uint8_t factor,
                   GfWay way = GfWay::fastest) noexcept;

// With the data shards `lost` and as many parity rows: x[j] = sum over i of result[j * n + i] *
// rest[i] is data shard lost[j], where rest[i] is parity rows[i] less what the other data shards
// add to it. Both lists without repetition; nullopt only when they differ in size.
[[nodiscard]] std::optional<std::vector<std::uint8_t>>
cauchy_inverse(unsigned k, std::span<const std::uint16_t> rows,
               std::span<const std::uint16_t> lost);
} // namespace seedarc::experimental::codec
