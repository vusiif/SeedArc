// SPDX-License-Identifier: GPL-3.0-or-later
// ADR-0013: the preference tiers (fast / middle / small), the one place that maps a tier name to
// its compression (a recipe, which the Seed records) and its run defaults (which never change the
// bytes). A tier is only an entry point: the archive records the recipe, not the tier name, so a
// later change of a tier never changes what an existing archive means.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace seedarc::research_tools {

struct PreferenceTier {
    std::string_view name;
    std::string_view recipe; // solid-recipe-r1 text form (mapping revision 3)
    // `--jobs auto` memory budget as a share of physical memory; 0 keeps the tool's default (half).
    std::uint32_t memory_budget_percent;
};

// DEV-062 (India, 4 vCPU / 5.8 GiB, the DEV-040 "all" tree): fast 75.5 s, +9.8% against 7z -mx9
// multithreaded; middle 135.8 s, -2.6% with 2 workers, which needs the 75% budget there (1 worker:
// 271.8 s, slower than small); small (DEV-057) 262.5 s, -4.3%.
inline constexpr std::array<PreferenceTier, 3> preference_tiers{{
    {.name = "fast",
     .recipe = "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup",
     .memory_budget_percent = 0},
    {.name = "middle",
     .recipe = "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup",
     .memory_budget_percent = 75},
    {.name = "small",
     .recipe = "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup",
     .memory_budget_percent = 0},
}};

inline const PreferenceTier *find_preference_tier(std::string_view name) {
    for (const auto &tier : preference_tiers) {
        if (tier.name == name) {
            return &tier;
        }
    }
    return nullptr;
}

} // namespace seedarc::research_tools
