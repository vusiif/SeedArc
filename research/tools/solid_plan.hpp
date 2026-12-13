// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "append_common.hpp"
#include "codec/lzma_sdk.hpp"
#include "solid/recipe.hpp"

namespace seedarc::research_tools::append {
// Experimental solid-plan-r1, seed mapping revision 2. Zstd-9 solid frames;
// low two bits select the existing grouping rule, next three encode k - 1.
// No dictionary/training fields: those belong to the older block-plan mapping.
inline constexpr std::uint16_t solid_seed_revision = 2;
inline constexpr std::uint8_t solid_max_groups = 8;

inline bool valid_solid_plan(const Plan &p) {
    return p.rule < 4 && p.k >= 1 && p.k <= solid_max_groups && p.k <= max_groups &&
           canonical(p) == p &&
           std::ranges::all_of(
               p.d, [](auto v) { return v == 0; }) &&
           std::ranges::all_of(p.t, [](auto v) { return v == 0; });
}
inline std::optional<Plan> decode_solid_seed(std::uint32_t seed) {
    if (seed > 31) {
        return std::nullopt;
    }
    Plan p;
    p.rule = static_cast<std::uint8_t>(seed & 3);
    p.k = static_cast<std::uint8_t>((seed >> 2) + 1);
    return valid_solid_plan(p) ? std::optional{p} : std::nullopt;
}
inline std::uint32_t encode_solid_seed(const Plan &p) {
    return p.rule | (static_cast<std::uint32_t>(p.k - 1) << 2);
}
// Concrete descriptor bytes: solid layout ID 1, grouping rule, k, Zstd level 9.
inline std::uint32_t encode_solid_explicit(const Plan &p) {
    return 1U | (std::uint32_t{p.rule} << 8) | (std::uint32_t{p.k} << 16) | (9U << 24);
}
inline std::optional<Plan> decode_solid_explicit(std::uint32_t value) {
    if ((value & 255) != 1 || (value >> 24) != 9) {
        return std::nullopt;
    }
    Plan p;
    p.rule = static_cast<std::uint8_t>(value >> 8);
    p.k = static_cast<std::uint8_t>(value >> 16);
    return valid_solid_plan(p) ? std::optional{p} : std::nullopt;
}
// A direct concrete-plan interface, independent of the Seed representation.
inline std::optional<Plan> parse_solid_explicit(std::string_view text) {
    const auto separator = text.find(':');
    if (separator == std::string_view::npos) {
        return std::nullopt;
    }
    const auto rule = number(text.substr(0, separator));
    const auto groups = number(text.substr(separator + 1));
    if (!rule || !groups || *rule >= 4 || *groups < 1 || *groups > solid_max_groups) {
        return std::nullopt;
    }
    Plan p;
    p.rule = static_cast<std::uint8_t>(*rule);
    p.k = static_cast<std::uint8_t>(*groups);
    return valid_solid_plan(p) ? std::optional{p} : std::nullopt;
}
// ---- solid recipes, seed mapping revision 4 (ADR-0015; recipes of ADR-0006) -------------------
// A recipe names the whole solid write strategy: grouping rule and k (as revision 2), the frame
// limit step, the codec and its level, and the ADR-0007 / 0008 / 0011 / 0012 widenings (extreme,
// dedup, LZMA2 dictionary, encoder). Port plan P4: the mapping itself (validity, Seed numbering,
// canonical text) is defined once, in libseedarc (core/solid/recipe.hpp); this tool converts its
// Plan to and from core's and keeps only what is research-only (the explicit descriptor below).
// Revision 3 (Seed bit fields) was dropped with ADR-0015; no archive of it is kept.
namespace core_solid = seedarc::experimental::solid;
// The research container stays on revision 4 (ADR-0019 adds the x86 filter only to libseedarc's
// writer and reader); its recipes never carry the filter.
inline constexpr std::uint16_t solid_recipe_revision = core_solid::mapping_revision_4;
inline constexpr std::uint8_t recipe_encoder_liblzma = core_solid::encoder_liblzma;
inline constexpr std::uint8_t recipe_encoder_sdk = core_solid::encoder_sdk;
inline constexpr auto recipe_dict_sizes = core_solid::dict_sizes;
inline constexpr auto recipe_frame_limits = core_solid::frame_limits;
using RecipeFields = core_solid::RecipeFields;
struct SolidRecipe {
    Plan plan;
    RecipeFields fields;
};
inline core_solid::Recipe to_core(const SolidRecipe &r) {
    return {{r.plan.rule, r.plan.k}, r.fields};
}
inline SolidRecipe from_core(const core_solid::Recipe &r) {
    SolidRecipe out;
    out.plan.rule = r.plan.rule;
    out.plan.k = r.plan.k;
    out.fields = r.fields;
    return out;
}
inline std::optional<SolidRecipe> from_core(const std::optional<core_solid::Recipe> &r) {
    return r ? std::optional{from_core(*r)} : std::nullopt;
}
// The research Plan also carries the block-plan fields (d, t), which a recipe must leave zero.
inline bool valid_recipe(const SolidRecipe &r) {
    return valid_solid_plan(r.plan) && core_solid::valid_recipe(to_core(r)) &&
           r.fields.filter == core_solid::filter_none;
}
// 0 = the preset's own dictionary.
inline std::uint32_t recipe_dict_size(const RecipeFields &f) { return core_solid::dict_size(f); }
inline std::uint64_t recipe_frame_limit(const RecipeFields &f) { return core_solid::frame_limit(f); }
inline std::uint32_t encode_recipe_seed(const SolidRecipe &r) { return core_solid::encode_seed(to_core(r)); }
// A GEN record's Seed: only canonical values (ADR-0015 decision 8), as libseedarc reads them.
inline std::optional<SolidRecipe> decode_recipe_seed(std::uint32_t value) {
    return core_solid::canonical_record(solid_recipe_revision, value)
               ? std::optional{from_core(core_solid::decode_seed(value))}
               : std::nullopt;
}
// Research only: the concrete descriptor (two words) of the explicit representation: layout ID
// 2, rule, k, level | frame code, codec, extreme (bit 16), dedup (bit 17), dict code (bits
// 18-20), encoder (bits 21-22).
inline std::array<std::uint32_t, 2> encode_recipe_explicit(const SolidRecipe &r) {
    return {2U | (std::uint32_t{r.plan.rule} << 8) | (std::uint32_t{r.plan.k} << 16) |
                (std::uint32_t{r.fields.level} << 24),
            std::uint32_t{r.fields.frame_code} | (std::uint32_t{r.fields.codec} << 8) |
                (r.fields.extreme ? 1U << 16 : 0U) | (r.fields.dedup ? 1U << 17 : 0U) |
                (std::uint32_t{r.fields.dict_code} << 18) |
                (std::uint32_t{r.fields.encoder} << 21)};
}
inline std::optional<SolidRecipe> decode_recipe_explicit(std::uint32_t first,
                                                         std::uint32_t second) {
    if ((first & 255) != 2 || (second >> 23) != 0) {
        return std::nullopt;
    }
    SolidRecipe r;
    r.plan.rule = static_cast<std::uint8_t>(first >> 8);
    r.plan.k = static_cast<std::uint8_t>(first >> 16);
    r.fields = {static_cast<std::uint8_t>(second & 255),
                static_cast<std::uint8_t>(second >> 8),
                static_cast<std::uint8_t>(first >> 24),
                ((second >> 16) & 1) != 0,
                ((second >> 17) & 1) != 0,
                static_cast<std::uint8_t>((second >> 18) & 7),
                static_cast<std::uint8_t>((second >> 21) & 3)};
    return valid_recipe(r) ? std::optional{r} : std::nullopt;
}
// Canonical readable form, e.g. solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup.
inline std::string recipe_text(const SolidRecipe &r) { return core_solid::recipe_text(to_core(r)); }
// The canonical text form (it must print back exactly) or a revision-3 Seed value ("0x...").
inline std::optional<SolidRecipe> parse_recipe(std::string_view text) {
    return from_core(core_solid::parse_recipe(text));
}

inline std::vector<Plan> solid_candidates() {
    std::vector<Plan> result;
    for (std::uint8_t groups = 1; groups <= solid_max_groups; ++groups) {
        for (std::uint8_t rule = 0; rule < 4; ++rule) {
            Plan p;
            p.rule = rule;
            p.k = groups;
            if (valid_solid_plan(p)) {
                result.push_back(p);
            }
        }
    }
    return result;
}
} // namespace seedarc::research_tools::append
