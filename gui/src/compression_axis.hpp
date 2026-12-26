// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The points of the time / size axes (AXIS-001): the five tiers and seven recipes between them,
// from the fastest to the smallest. A point is a recipe and so a Seed; its name is what the
// settings keep. Which ones, and their numbers: research/experiments/20261223-tier-axis-main-001,
// for zstd-14 20261226-axis-zstd14-main-001.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

#include <QString>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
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
};

inline constexpr std::size_t kAxisPointCount = 12;
// Beyond this one the size cannot be told in advance, only that it is hardly ever above.
inline constexpr std::size_t kLastSizedPoint = 9;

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

// Compressed already, by the name (the list the numbers were measured with). What it misses,
// KindProbe finds in the files the sample is taken from.
[[nodiscard]] bool isPackedName(const std::filesystem::path &path);

// How large the archive will be at every point.
struct SizeEstimate {
    std::array<std::uint64_t, kAxisPointCount> bytes{}; // unless exact never growing
    bool exact = false; // packed at every point, not told from a sample
    // The last point whose size is known.
    [[nodiscard]] std::size_t last() const noexcept {
        return exact ? kAxisPointCount - 1 : kLastSizedPoint;
    }
    [[nodiscard]] bool operator==(const SizeEstimate &) const = default;
};

// Less than 1 % apart: not worth waiting for.
[[nodiscard]] constexpr bool sameSize(double larger, double smaller) noexcept {
    return larger <= smaller * 1.01;
}

// Files of at most that many bytes together are packed at every point instead of a sample: the
// factors come from trees a thousand times as large and say nothing about them.
inline constexpr std::uint64_t kPackedWhole = 1ULL << 20;

// What is known of the files before packing them.
struct SampleResult {
    std::uint64_t packedBytes = 0; // already compressed, stored as they are
    std::uint64_t plainBytes = 0;  // the others
    std::uint64_t sampleBytes = 0; // taken from the plain ones; 0 only when there are none
    // The sample packed at fastest. The slower points are told from it as well: packing it at one
    // of them too takes ten times as long and tells hardly more (20261225-sample-points-main-001).
    std::uint64_t packedSampleBytes = 0;
    // All of the files packed at every point; the numbers above are then not set.
    std::optional<std::array<std::uint64_t, kAxisPointCount>> whole;
};
[[nodiscard]] SizeEstimate sizeEstimate(const SampleResult &sample) noexcept;

} // namespace seedarc::gui
