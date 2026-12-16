// SPDX-License-Identifier: GPL-3.0-or-later
// ADR-0013 amendment 1: the five preference tiers. The one table that maps a tier name to its
// recipe and run default (moved from research/tools/preference_tiers.hpp, port plan P2, with the
// new names).
#include "seedarc/solid_archive.hpp"

#include <array>
#include <string>

namespace seedarc::experimental {
namespace {
// DEV-057 / 062 / 068 / 069, India 4 vCPU, the dev "all" tree (544.7 MB): smallest 64.1 MB in
// 262.5 s; smaller 65.2 MB in 135.8 s with two workers, which needs the 75% budget there; medium
// 73.5 MB in 75.5 s; fastest 106.5 MB in 5.1 s. Each recipe's trailer level is part of the seed
// mapping (solid::trailer_level in recipe.cpp), not of this table.
// faster (tier-fix-r1, 2026-12-08): zstd-15, chosen by a rule fixed before the India run, replaces
// zstd-17, which on incompressible data was slower than medium (holdout-r1 H3: 58.8 s against
// 42.0 s). India, two runs each: "all" 89.4 MB in 27.7 s (zstd-17 84.5 MB in 43.1 s, medium
// 73.5 MB in 79.1 s); incompressible 519 MB in 8.4 s (zstd-17 64.2 s, medium 37.8 s).
// ADR-0019 (user, 2026-12-13, "All five tiers"): every tier adds the per-file x86 filter (seed
// mapping revision 5). Local measurement on the dev trees bin-all / dev-all: -4.3 to -4.8% / -0.57
// to -0.65% archive bytes per tier (research/experiments/20261213-adr0019-gate-main-001).
// ADR-0022 (user, 2026-12-16): smaller, medium, faster and fastest add KindProbe seedarc-r2
// store routing (seed mapping revision 6, "/store"); smallest stays revision 5 and tries to
// compress every file. DEV-073 measured 40.66% of local bytes as compressed & !limited at 0.45-
// 0.74% whole-disk size cost (research/experiments/20261216-kindprobe-store-neon-001).
constexpr std::array<Tier, 5> table{{
    {"smallest", "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86", 50},
    {"smaller", "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86/store", 75},
    {"medium", "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store", 50},
    {"faster", "solid/zstd-15/g1-r0/frame-32MiB/dedup/x86/store", 50},
    {"fastest", "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86/store", 50},
}};

struct Renamed {
    std::string_view old_name;
    std::string_view new_name;
};
// The research tool's names before amendment 1. None of them is a current name.
constexpr std::array<Renamed, 3> renamed{{
    {"small", "smallest"},
    {"middle", "smaller"},
    {"fast", "medium"},
}};
} // namespace

std::span<const Tier> tiers() noexcept { return table; }

std::expected<Tier, Error> find_tier(std::string_view name) {
    for (const auto &tier : table) {
        if (tier.name == name) {
            return tier;
        }
    }
    for (const auto &r : renamed) {
        if (r.old_name == name) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "tier `" + std::string{r.old_name} + "` was renamed to `" +
                                             std::string{r.new_name} + "`"});
        }
    }
    return std::unexpected(Error{ErrorCode::invalid_argument,
                                 "unknown tier (smallest, smaller, medium, faster or fastest)"});
}
} // namespace seedarc::experimental
