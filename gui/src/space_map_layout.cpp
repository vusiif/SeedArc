// SPDX-License-Identifier: GPL-3.0-or-later
#include "space_map_layout.hpp"

#include <algorithm>
#include <limits>

namespace seedarc::gui {

namespace {

constexpr double kRestShare = 0.02; // the least of the area for what has no block of its own

struct Part {
    double area = 0;
    int item = SpaceMapBox::kRest;
};

// Squarified layout (Bruls, Huizing, van Wijk 2000). `parts` from the largest; they fill `free`.
std::vector<SpaceMapBox> squarify(const std::vector<Part> &parts, QRectF free) {
    std::vector<SpaceMapBox> out;
    out.reserve(parts.size());
    std::size_t first = 0;
    while (first < parts.size()) {
        const double side = std::min(free.width(), free.height());
        double sum = 0;
        double worst = std::numeric_limits<double>::infinity();
        std::size_t last = first;
        for (; last < parts.size(); ++last) {
            const double next = sum + parts[last].area;
            const double ratio = std::max(side * side * parts[first].area / (next * next),
                                          next * next / (side * side * parts[last].area));
            if (last > first && ratio > worst) {
                break;
            }
            worst = ratio;
            sum = next;
        }
        // The last row and the last block of a row take what is left, so rounding leaves no gap.
        const bool wide = free.width() >= free.height();
        const double across = wide ? free.width() : free.height();
        const double depth = last == parts.size() ? across : std::min(across, sum / side);
        double at = 0;
        for (std::size_t i = first; i < last; ++i) {
            const double length = i + 1 == last ? side - at : side * (parts[i].area / sum);
            out.push_back({wide ? QRectF(free.x(), free.y() + at, depth, length)
                                : QRectF(free.x() + at, free.y(), length, depth),
                           parts[i].item});
            at += length;
        }
        if (wide) {
            free.setLeft(free.left() + depth);
        } else {
            free.setTop(free.top() + depth);
        }
        first = last;
    }
    return out;
}

} // namespace

std::vector<SpaceMapBox> layoutSpaceMap(std::span<const std::uint64_t> sizes, const QRectF &area,
                                        std::size_t most, double smallest) {
    if (sizes.empty() || area.isEmpty()) {
        return {};
    }
    std::vector<int> order;
    order.reserve(sizes.size());
    double total = 0;
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        if (sizes[i] > 0) {
            order.push_back(static_cast<int>(i));
            total += static_cast<double>(sizes[i]);
        }
    }
    const auto size = [sizes](int item) { return sizes[static_cast<std::size_t>(item)]; };
    std::size_t shown = std::min(most, order.size());
    std::partial_sort(
        order.begin(), order.begin() + static_cast<std::ptrdiff_t>(shown), order.end(),
        [&size](int a, int b) { return size(a) != size(b) ? size(a) > size(b) : a < b; });
    const double pixels = area.width() * area.height();
    while (shown > 0 && static_cast<double>(size(order[shown - 1])) / total * pixels < smallest) {
        --shown;
    }

    // A block may still turn out a sliver nobody can hit: then it and all smaller ones go to the
    // rest, and the others are laid out again. Each round has fewer of them.
    while (true) {
        std::vector<Part> parts;
        parts.reserve(shown + 1);
        double sum = 0;
        for (std::size_t i = 0; i < shown; ++i) {
            parts.push_back({static_cast<double>(size(order[i])), order[i]});
            sum += parts.back().area;
        }
        if (shown < sizes.size()) {
            const Part rest{shown == 0 ? 1.0 : std::max(total - sum, total * kRestShare)};
            parts.insert(std::ranges::upper_bound(parts, rest.area, std::greater<>(), &Part::area),
                         rest);
            sum += rest.area;
        }
        for (Part &part : parts) {
            part.area *= pixels / sum;
        }
        std::vector<SpaceMapBox> blocks = squarify(parts, area);
        std::size_t wideEnough = 0;
        for (const SpaceMapBox &block : blocks) {
            if (block.item == SpaceMapBox::kRest) {
                continue;
            }
            if (std::min(block.box.width(), block.box.height()) < kSpaceMapNarrowest) {
                break;
            }
            ++wideEnough;
        }
        if (wideEnough == shown) {
            return blocks;
        }
        shown = wideEnough;
    }
}

} // namespace seedarc::gui
