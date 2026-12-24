// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The points of the time / size axes (AXIS-001): the five tiers and six recipes between them, from
// the fastest to the smallest. A point is a recipe and so a Seed; its name is what the settings
// keep. Which ones, and their numbers: research/experiments/20261223-tier-axis-main-001.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

#include <QString>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

namespace seedarc::gui {

struct AxisPoint {
    std::string_view name;
    std::string_view recipe; // empty: a tier, whose recipe the core has
    // Against medium, the mean over 13 trees. Single trees differ by a factor of two and more.
    double time;
    double size;
    // Archive bytes per byte that packing a sample predicts; see sizeEstimate().
    double sizeFactor;
    bool zstd; // which of the two samples
};

inline constexpr std::size_t kAxisPointCount = 11;
// Beyond this one the size cannot be told in advance, only that it is hardly ever above.
inline constexpr std::size_t kLastSizedPoint = 8;

[[nodiscard]] const std::array<AxisPoint, kAxisPointCount> &axisPoints() noexcept;
// Unknown names: the default tier's.
[[nodiscard]] std::size_t axisIndex(const QString &name);
[[nodiscard]] bool isTierPoint(std::size_t index) noexcept;
// The tier whose time is closest, for formats that know the five tiers only.
[[nodiscard]] QString nearestTier(const QString &name);

// find_tier() that knows the points in between as well.
[[nodiscard]] std::expected<seedarc::experimental::Tier, seedarc::Error>
findLevel(std::string_view name);
// "均衡 (medium)", "极速与较快之间 (zstd-9)".
[[nodiscard]] QString levelDisplayName(const QString &name);
// The name of the point with exactly that recipe; empty when there is none.
[[nodiscard]] QString levelOfRecipe(std::string_view recipe);

// How large the archive will be at every point, never growing towards the smallest.
struct SizeEstimate {
    std::array<std::uint64_t, kAxisPointCount> bytes{};
    [[nodiscard]] bool operator==(const SizeEstimate &) const = default;
};

// What is known of the files before packing them.
struct SampleResult {
    std::uint64_t packedBytes = 0; // already compressed, stored as they are
    std::uint64_t plainBytes = 0;  // the others
    std::uint64_t sampleBytes = 0; // taken from the plain ones; 0 only when there are none
    std::uint64_t zstdBytes = 0;   // the sample packed at fastest
    std::uint64_t lzma2Bytes = 0;  // and at lzma2-5
};
[[nodiscard]] SizeEstimate sizeEstimate(const SampleResult &sample) noexcept;

} // namespace seedarc::gui
