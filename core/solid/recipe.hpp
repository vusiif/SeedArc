// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Solid recipes, seed mapping revision 4 (ADR-0015; the recipes themselves are those of ADR-0006
// as widened by ADR-0007 / 0008 / 0011 / 0012), and the grouping rules they select. Pure
// computation, no I/O. The one definition of the mapping: the research tool uses it too
// (research/tools/solid_plan.hpp). Internal to libseedarc; the public entry point is
// seedarc/solid_archive.hpp.

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace seedarc::experimental::solid {
// ADR-0019: revision 5 is revision 4 plus the x86 filter field. ADR-0022: revision 6 adds the
// KindProbe seedarc-r2 store-routing field (already-compressed files routed to store_group 0xff).
// Each recipe is written with the lowest revision that carries its fields (4, 5 or 6); all three
// are read forever (ADR-0017).
inline constexpr std::uint16_t mapping_revision_4 = 4;
inline constexpr std::uint16_t mapping_revision_5 = 5;
inline constexpr std::uint16_t mapping_revision_6 = 6;
// ADR-0032 (EXPERIMENTAL, format version 2 only): revision 7 adds the small-block field.
inline constexpr std::uint16_t mapping_revision_7 = 7;
// ADR-0038 (EXPERIMENTAL, format version 2 only): revision 9 adds the photo field. Revision 8 is
// kept for mixed recipes (ADR-0036).
inline constexpr std::uint16_t mapping_revision_9 = 9;
inline constexpr std::uint8_t filter_none = 0;
inline constexpr std::uint8_t filter_x86 = 1; // codec/x86_filter.hpp
inline constexpr std::uint8_t store_none = 0;
inline constexpr std::uint8_t store_kindprobe_r2 = 1; // kind_probe.hpp builtin_ruleset (seedarc-r2)
// Small blocks (ADR-0032): files up to this size share frames of at most this size; a larger file
// has frames of its own, split at the frame limit. block_file: no file shares a frame.
inline constexpr std::uint8_t block_none = 0; // files up to the frame limit share frames
inline constexpr std::uint8_t block_4mib = 1;
inline constexpr std::uint8_t block_1mib = 2;
inline constexpr std::uint8_t block_file = 3;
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
    bool extreme = false;              // LZMA2 only (ADR-0007)
    bool dedup = false;                // whole-file duplicates are aliases (ADR-0008)
    std::uint8_t dict_code = 0;        // LZMA2 only, index into dict_sizes (ADR-0011)
    std::uint8_t encoder = 0;          // LZMA2 only, encoder_* (ADR-0012)
    std::uint8_t filter = filter_none; // filter_* (ADR-0019, revision 5; any codec)
    std::uint8_t store = store_none;   // store_* (ADR-0022, revision 6; any codec)
    std::uint8_t block = block_none;   // block_* (ADR-0032, revision 7; any codec)
    bool jpeg = false;                 // JPEG files as photo frames (ADR-0038, revision 9)
    bool operator==(const RecipeFields &) const = default;
};

struct Recipe {
    Plan plan;
    RecipeFields fields;
    bool operator==(const Recipe &) const = default;
};

[[nodiscard]] bool valid_recipe(const Recipe &r) noexcept;
[[nodiscard]] std::uint64_t frame_limit(const RecipeFields &f) noexcept;
// The most bytes that files sharing a frame may have together, and so the largest file that may
// share one; at most the frame limit, and equal to it without small blocks.
[[nodiscard]] std::uint64_t shared_limit(const RecipeFields &f) noexcept;
[[nodiscard]] std::uint32_t dict_size(const RecipeFields &f) noexcept; // 0: the preset's own

// Seed mapping revision 4 (ADR-0015): the valid recipes are numbered densely, 0 to
// recipe_count - 1, as ((codec setting x 6 + frame code) x 2 + dedup) x 29 + plan, where the
// codec setting counts, in order, Zstandard 1-19; LZMA2 liblzma preset 0-9 x extreme off / on x
// dictionary code 0-4; LZMA2 SDK (preset 1-9 without extreme, 0-9 with it) x dictionary code
// 0-4; and plan 0 is k = 1, plan 1 + (k - 2) x 4 + rule for k = 2-8. Every 32-bit value is a
// Seed: it means recipe value mod recipe_count. The canonical Seed of a recipe is its number, the
// smallest of its Seeds; archives store only canonical Seeds. Any change to this order or to the
// set of recipes is a new revision.
//
// Seed mapping revision 5 (ADR-0019): the revision 4 numbers, then the same recipes with the x86
// filter: number = revision 4 number + filter x recipe_count_r4.
//
// Seed mapping revision 6 (ADR-0022): the revision 5 numbers, then the same recipes with KindProbe
// seedarc-r2 store routing: number = revision 5 number + store x recipe_count_r5.
//
// Seed mapping revision 7 (ADR-0032, EXPERIMENTAL): the revision 6 numbers, then the same recipes
// with small blocks: number = revision 6 number + block x recipe_count_r6.
//
// Seed mapping revision 9 (ADR-0038, EXPERIMENTAL): the revision 7 numbers, then the same recipes
// with photo frames: number = revision 7 number + recipe_count_r7. recipe_count,
// encode_seed, decode_seed, canonical_seed and parse_recipe's 0x form are revision 9's; each GEN
// record holds a Seed in its revision's own canonical band (canonical_record). Format version 1
// holds revisions 4 to 6 only, and there a 0x value keeps its revision 6 meaning (parse_recipe).
inline constexpr std::uint32_t codec_setting_count = 19 + 100 + 95;
inline constexpr std::uint32_t plan_count = 1 + 7 * 4;
inline constexpr std::uint32_t recipe_count_r4 =
    codec_setting_count * static_cast<std::uint32_t>(frame_limits.size()) * 2 * plan_count;
inline constexpr std::uint32_t recipe_count_r5 = 2 * recipe_count_r4;
inline constexpr std::uint32_t recipe_count_r6 = 2 * recipe_count_r5;
inline constexpr std::uint32_t recipe_count_r7 = 4 * recipe_count_r6;
inline constexpr std::uint32_t recipe_count = 2 * recipe_count_r7;
// `r` must be valid (valid_recipe); the result is canonical.
[[nodiscard]] std::uint32_t encode_seed(const Recipe &r) noexcept;
// Any value; the recipe is always valid.
[[nodiscard]] Recipe decode_seed(std::uint32_t value) noexcept;
[[nodiscard]] constexpr bool canonical_seed(std::uint32_t value) noexcept {
    return value < recipe_count;
}
// The revision a GEN record of `r` carries: 9 with photo frames, 7 with small blocks, 6 with store
// routing, 5 with x86 filter, else 4.
[[nodiscard]] constexpr std::uint16_t mapping_revision(const Recipe &r) noexcept {
    return r.fields.jpeg                    ? mapping_revision_9
           : r.fields.block != block_none   ? mapping_revision_7
           : r.fields.store != store_none   ? mapping_revision_6
           : r.fields.filter != filter_none ? mapping_revision_5
                                            : mapping_revision_4;
}
// Whether a GEN record may hold `value` under `revision`: the canonical Seed of a recipe whose
// record carries exactly that revision.
[[nodiscard]] constexpr bool canonical_record(std::uint16_t revision,
                                              std::uint32_t value) noexcept {
    return revision == mapping_revision_4   ? value < recipe_count_r4
           : revision == mapping_revision_5 ? value >= recipe_count_r4 && value < recipe_count_r5
           : revision == mapping_revision_6 ? value >= recipe_count_r5 && value < recipe_count_r6
           : revision == mapping_revision_7 ? value >= recipe_count_r6 && value < recipe_count_r7
           : revision == mapping_revision_9 ? value >= recipe_count_r7 && value < recipe_count
                                            : false;
}
// "0x" then 1-8 lower-case hex digits.
[[nodiscard]] std::optional<std::uint32_t> parse_seed_text(std::string_view text) noexcept;

// Canonical text, e.g. solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup; optional
// "/block-..." (revision 7) after the frame, "/x86" (revision 5), "/store" (revision 6) and "/jpeg"
// (revision 9) at the end in that order.
[[nodiscard]] std::string recipe_text(const Recipe &r);
// The canonical text (it must print back exactly) or any Seed value as "0x" + lower-case hex. A
// Seed value means what it does in archives of format version `format`: version 1 is frozen with
// the numbers of revision 6, so there it is taken mod recipe_count_r6 and never has small blocks or
// photo frames.
[[nodiscard]] std::optional<Recipe> parse_recipe(std::string_view text, std::uint32_t format = 1);
// "0x" + lower-case hex without leading zeros, as the research tool's describe prints it.
[[nodiscard]] std::string seed_text(std::uint32_t value);

// Part of the seed mapping since revision 3 amendment 2 (ADR-0006 §7, ADR-0014 decision 6; kept
// by revision 4, ADR-0015 decision 6): the Zstandard level of a SeedArc format-version-1 trailer
// is part of what a recipe means, so one Seed gives one archive (the strict-seed rule). The five
// tier recipes map to 19 / 19 / 9 / 9 / 3 (smallest to fastest); every other recipe to 19.
// Revisions 5 to 9: filter, store, block and jpeg do not change the trailer level.
// Changing this table changes archive bytes for the same Seed and needs a new mapping revision.
inline constexpr std::uint32_t default_trailer_level = 19;
[[nodiscard]] std::uint32_t trailer_level(const Recipe &r);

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
