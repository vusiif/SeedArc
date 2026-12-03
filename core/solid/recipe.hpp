// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Solid recipes, seed mapping revision 3 (ADR-0006, widened by ADR-0007 / 0008 / 0011 / 0012),
// and the grouping rules they select. Pure computation, no I/O. Ported byte for byte from the
// research tool (research/tools/solid_plan.hpp, append_common.hpp; port plan P2). Internal to
// libseedarc; the public entry point is seedarc/solid_archive.hpp.

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace seedarc::experimental::solid {
inline constexpr std::uint16_t recipe_mapping_revision = 3;
inline constexpr std::uint8_t max_groups = 8;
inline constexpr std::uint8_t encoder_liblzma = 0;
inline constexpr std::uint8_t encoder_sdk = 1;
inline constexpr std::array<std::uint32_t, 5> dict_sizes{0, 128U << 20, 256U << 20, 512U << 20,
                                                         1024U << 20};
// Code 0 is "whole": the 1 GiB bound of a solid frame.
inline constexpr std::array<std::uint64_t, 6> frame_limits{
    std::uint64_t{1} << 30, 16ULL << 20, 32ULL << 20, 64ULL << 20, 128ULL << 20, 256ULL << 20};

// Grouping rule (0 dir1, 1 dir2, 2 ext, 3 size) and group count k (1-8). With k = 1 the rule is 0.
struct Plan {
    std::uint8_t rule = 0;
    std::uint8_t k = 1;
    bool operator==(const Plan &) const = default;
};

struct RecipeFields {
    std::uint8_t frame_code = 0; // index into frame_limits
    std::uint8_t codec = 0;      // codec::solid_zstd / codec::solid_lzma2
    std::uint8_t level = 9;
    bool extreme = false;       // LZMA2 only (ADR-0007)
    bool dedup = false;         // whole-file duplicates are aliases (ADR-0008)
    std::uint8_t dict_code = 0; // LZMA2 only, index into dict_sizes (ADR-0011)
    std::uint8_t encoder = 0;   // LZMA2 only, encoder_* (ADR-0012)
    bool operator==(const RecipeFields &) const = default;
};

struct Recipe {
    Plan plan;
    RecipeFields fields;
    bool operator==(const Recipe &) const = default;
};

[[nodiscard]] bool valid_recipe(const Recipe &r) noexcept;
[[nodiscard]] std::uint64_t frame_limit(const RecipeFields &f) noexcept;
[[nodiscard]] std::uint32_t dict_size(const RecipeFields &f) noexcept; // 0: the preset's own

// Seed value: bits 0-1 rule | 2-4 k - 1 | 5-7 frame | 8-9 codec | 10-14 level | 15 extreme |
// 16 dedup | 17-19 dict | 20-21 encoder | 22-31 zero.
[[nodiscard]] std::uint32_t encode_seed(const Recipe &r) noexcept;
[[nodiscard]] std::optional<Recipe> decode_seed(std::uint32_t value) noexcept;

// Canonical text, e.g. solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup.
[[nodiscard]] std::string recipe_text(const Recipe &r);
// The canonical text (it must print back exactly) or a Seed value as "0x" + lower-case hex.
[[nodiscard]] std::optional<Recipe> parse_recipe(std::string_view text);
// "0x" + lower-case hex without leading zeros, as the research tool's describe prints it.
[[nodiscard]] std::string seed_text(std::uint32_t value);

// The key a file's path and size give under `rule`.
[[nodiscard]] std::string group_key(std::uint8_t rule, std::string_view path, std::uint64_t size);

// The k - 1 keys with the most bytes (ties by key) name groups 0..; everything else is "other".
struct Grouping {
    std::map<std::string, std::uint8_t> keys;
    std::uint8_t other = 0;
    [[nodiscard]] std::size_t groups() const noexcept { return std::size_t{other} + 1; }
    [[nodiscard]] std::uint8_t of(std::uint8_t rule, std::string_view path,
                                  std::uint64_t size) const;
    bool operator==(const Grouping &) const = default;
};
[[nodiscard]] Grouping grouping_by_bytes(const Plan &p,
                                         const std::map<std::string, std::uint64_t> &bytes);
} // namespace seedarc::experimental::solid
