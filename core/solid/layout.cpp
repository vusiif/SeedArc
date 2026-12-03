// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/layout.hpp"

#include <map>
#include <optional>
#include <utility>

namespace seedarc::experimental::solid {
std::expected<std::vector<FramePlan>, Error> plan_frames(std::vector<Entry> &entries,
                                                         const FileSource &files,
                                                         std::size_t groups,
                                                         const RecipeFields &recipe,
                                                         std::stop_token stop) {
    const auto limit = frame_limit(recipe);
    std::vector<FramePlan> plan;
    for (std::size_t g = 0; g < groups; ++g) {
        bool open = false;
        std::uint64_t budget = 0;
        std::map<std::pair<std::uint64_t, std::uint32_t>, std::vector<std::size_t>> firsts;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].group != g) {
                continue;
            }
            if (stop.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "packing cancelled"});
            }
            const auto size = files.size(i);
            if (size > limit) {
                return std::unexpected(Error{ErrorCode::resource_limit,
                                             "file exceeds the recipe's frame limit: " +
                                                 entries[i].path});
            }
            if (!open || size > limit - budget) {
                plan.push_back({static_cast<std::uint8_t>(g), {}, 0});
                open = true;
                budget = 0;
            }
            budget += size;
            auto &frame = plan.back();
            auto &e = entries[i];
            const auto crc = files.crc(i);
            if (!crc) {
                return std::unexpected(crc.error());
            }
            e.crc = *crc;
            if (recipe.dedup && size > 0) {
                auto &bucket = firsts[{size, e.crc}];
                std::optional<std::size_t> same;
                for (const auto j : bucket) {
                    const auto equal = files.same(j, i);
                    if (!equal) {
                        return std::unexpected(equal.error());
                    }
                    if (*equal) {
                        same = j;
                        break;
                    }
                }
                if (same) {
                    e.frame = entries[*same].frame;
                    e.frame_offset = entries[*same].frame_offset;
                    continue;
                }
                bucket.push_back(i);
            }
            e.frame = static_cast<std::uint32_t>(plan.size() - 1);
            e.frame_offset = frame.raw;
            frame.members.push_back(i);
            frame.raw += size;
        }
    }
    return plan;
}
} // namespace seedarc::experimental::solid
