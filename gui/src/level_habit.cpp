// SPDX-License-Identifier: GPL-3.0-or-later
#include "level_habit.hpp"

#include "compression_axis.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace seedarc::gui {

namespace {

// Neither end is a place to start at.
constexpr std::size_t kFirst = 1;
constexpr std::size_t kLast = kAxisPointCount - 2;

// Medians over the 12 trees of AXIS-001 in India that are not nearly all compressed already.
constexpr double kPlainAtMedium = 0.1496; // archive bytes per byte of the other files, at medium
// Those archive bytes at the points from the fastest up to medium, against medium: one for each of
// them, so a new point of the axes needs one here as well.
constexpr std::array kAgainstMedium{1.4257, 1.2844, 1.2216, 1.1871, 1.1691,
                                    1.1533, 1.0385, 1.0134, 1.0};
constexpr std::size_t kMedium = kAgainstMedium.size() - 1;

constexpr double kLeastLarger = LevelHabit{}.larger; // less than this counts as the same size
constexpr double kMostLarger = 0.5;
constexpr double kMostSlower = 3.0;
// Where even the fastest start costs less than this, a choice does not tell what is accepted.
constexpr double kTelling = 0.05;

// How much larger than at medium the archive is expected to be; `point` is at most kMedium.
double largerAt(std::size_t point, double packedShare) noexcept {
    const double packed = std::clamp(packedShare, 0.0, 1.0);
    const double plain = (1 - packed) * kPlainAtMedium;
    return plain * (kAgainstMedium[point] - 1) / (packed + plain);
}

} // namespace

std::optional<LevelHabit> sanitizeLevelHabit(const LevelHabit &habit) noexcept {
    if (!std::isfinite(habit.larger) || !std::isfinite(habit.slower)) {
        return std::nullopt;
    }
    return LevelHabit{std::clamp(habit.larger, kLeastLarger, kMostLarger),
                      std::clamp(habit.slower, 1.0, kMostSlower)};
}

std::size_t startingPoint(const LevelHabit &habit, double packedShare) noexcept {
    if (habit.slower > 1) {
        // By the time, so that it still means something when the points are others.
        std::size_t best = kMedium;
        for (std::size_t i = kMedium + 1; i <= kLast; ++i) {
            if (std::abs(std::log(axisPoints()[i].time / habit.slower)) <
                std::abs(std::log(axisPoints()[best].time / habit.slower))) {
                best = i;
            }
        }
        return best;
    }
    constexpr double kRounding = 1e-9; // the point it was learned from has to fit again
    for (std::size_t i = kFirst; i < kMedium; ++i) {
        if (largerAt(i, packedShare) <= habit.larger + kRounding) {
            return i;
        }
    }
    return kMedium;
}

std::size_t startingPoint(const LevelHabit &habit, std::size_t start,
                          const SizeEstimate &estimate) noexcept {
    const auto size = [&](std::size_t i) { return static_cast<double>(estimate.bytes[i]); };
    if (estimate.exact) {
        const std::size_t wanted = habit.slower > 1 ? std::max(start, kMedium) : kMedium;
        for (std::size_t i = kFirst; i < wanted; ++i) {
            if (sameSize(size(i), size(wanted))) {
                return i;
            }
        }
        return wanted;
    }
    if (start > estimate.last()) {
        return start;
    }
    return sameSize(size(kFirst), size(start)) ? std::min(kFirst, start) : start;
}

LevelHabit learnedHabit(const LevelHabit &before, std::size_t chosen, double packedShare) noexcept {
    const std::size_t point = std::clamp(chosen, kFirst, kLast);
    LevelHabit habit = before;
    if (point > kMedium) {
        habit.slower = axisPoints()[point].time;
        return habit;
    }
    habit.slower = 1.0;
    if (largerAt(kFirst, packedShare) >= kTelling) {
        habit.larger = std::max(largerAt(point, packedShare), kLeastLarger);
    }
    return habit;
}

} // namespace seedarc::gui
