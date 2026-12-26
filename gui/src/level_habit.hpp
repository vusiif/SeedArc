// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Where the axes start for some files (V2-F5): from how much of them is compressed already, and
// from where the user last moved them. The points themselves never change, and the two ends are
// only ever chosen by hand. Design: research/ideas/default-offset-r0.md; how well it does:
// research/experiments/20261225-start-by-files-main-001.

#include "compression_axis.hpp"

#include <cstddef>
#include <optional>

namespace seedarc::gui {

struct LevelHabit {
    // How much larger than at medium the archive may be, for the sake of speed: 0.07 is 7 %.
    double larger = 0.01;
    // Above 1: rather a smaller archive, at that many times the time of medium. How many files are
    // compressed already does not count then; nobody has measured whether it should.
    double slower = 1.0;

    [[nodiscard]] bool operator==(const LevelHabit &) const = default;
};

// Within what can be learned; nullopt when it is no number at all.
[[nodiscard]] std::optional<LevelHabit> sanitizeLevelHabit(const LevelHabit &habit) noexcept;

// The point of the axes to start at. `packedShare`: of the bytes, 0 to 1, by the names.
[[nodiscard]] std::size_t startingPoint(const LevelHabit &habit, double packedShare) noexcept;

// The same once sizes are known: `start`, or the fastest one where the size is as good as the same
// at all of them. With few and small files (an exact estimate) nothing is won by a larger archive,
// so there it is never one, whatever the habit.
[[nodiscard]] std::size_t startingPoint(const LevelHabit &habit, std::size_t start,
                                        const SizeEstimate &estimate) noexcept;

// The habit after the user has moved to `chosen` with such files.
[[nodiscard]] LevelHabit learnedHabit(const LevelHabit &before, std::size_t chosen,
                                      double packedShare) noexcept;

} // namespace seedarc::gui
