// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Where the blocks of the space map go. Knows nothing of widgets, files or colours.

#include <QRectF>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace seedarc::gui {

struct SpaceMapBox {
    static constexpr int kRest = -1;

    QRectF box;
    int item = kRest; // index into the sizes; kRest: everything without a block of its own
};

inline constexpr std::size_t kSpaceMapMost = 2'000;
inline constexpr double kSpaceMapSmallest = 120.0; // square pixels
inline constexpr double kSpaceMapNarrowest = 7.0;  // the short side, in pixels

// Blocks as large as the sizes, the largest first, which together fill `area`. No more than `most`
// items get one, and none that would be smaller than `smallest` or narrower than
// kSpaceMapNarrowest; the others, and those of size 0, share one block, which has at least a
// fiftieth of the area.
[[nodiscard]] std::vector<SpaceMapBox> layoutSpaceMap(std::span<const std::uint64_t> sizes,
                                                      const QRectF &area,
                                                      std::size_t most = kSpaceMapMost,
                                                      double smallest = kSpaceMapSmallest);

} // namespace seedarc::gui
