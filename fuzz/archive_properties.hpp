// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// What holds for salvage, repair and volumes whatever the bytes are; shared by the solid and
// encrypted fuzz targets.
#include "solid/decode.hpp"
#include "solid/history.hpp"
#include "solid/inspect.hpp"
#include "solid/repair.hpp"
#include "solid/salvage.hpp"
#include "solid/volumes.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace fuzz {
namespace solid = seedarc::experimental::solid;
using Bytes = std::vector<std::byte>;
using View = std::span<const std::byte>;

inline void require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

inline constexpr std::uint64_t salvage_frame_limit = std::uint64_t{1} << 20;

// ADR-0030 section 7: salvage on any bytes. What it plans must be readable, every file whole, and
// the paths allowed; then `a.index` is what it found.
inline std::optional<solid::SalvagePlan> salvaged(solid::ArchiveFile &a) {
    auto plan = solid::plan_salvage(a, {}, salvage_frame_limit);
    if (!plan) {
        return std::nullopt;
    }
    const auto &m = a.index;
    require(solid::check_paths(m).has_value());
    std::vector<char> frames(m.frames.size(), 0);
    std::uint64_t expected = 0, seen = 0;
    for (const auto &e : m.entries) {
        require(e.frames >= 1 && e.frame < m.frames.size() &&
                e.frames <= m.frames.size() - e.frame);
        std::fill_n(frames.begin() + e.frame, e.frames, char{1});
        expected += e.size;
    }
    const auto visited = solid::visit_files(
        a,
        [&](const solid::Entry &, View piece,
            const solid::Piece &) -> std::expected<void, seedarc::Error> {
            seen += piece.size();
            return {};
        },
        {}, {}, frames);
    require(visited.has_value() && seen == expected);
    return std::move(*plan);
}

// When the archive is intact (`good`), salvage finds the same files and nothing lost.
inline void salvage_property(solid::ArchiveFile a, const solid::Index *good) {
    const auto plan = salvaged(a);
    if (!plan) {
        if (good == nullptr) {
            return;
        }
        if (good->history) {
            const auto snap = solid::resolve_snapshot(
                *good, static_cast<std::uint32_t>(good->generations.size() - 1));
            require(snap.has_value() && snap->files.empty() && snap->empty_directories.empty());
        } else {
            require(good->entries.empty());
        }
        return;
    }
    if (good != nullptr && std::ranges::all_of(good->frames, [](const solid::Frame &f) {
            return f.raw <= salvage_frame_limit;
        })) {
        if (good->history) {
            const auto snap = solid::resolve_snapshot(
                *good, static_cast<std::uint32_t>(good->generations.size() - 1));
            require(snap.has_value());
            require(plan->lost.empty() && plan->unexplained_bytes == 0 &&
                    plan->possibly_stale.empty() && plan->undetermined_records.empty() &&
                    !plan->tail_uncertain && a.index.entries.size() == snap->files.size() &&
                    a.index.directories == snap->empty_directories);
        } else {
            require(plan->lost.empty() && plan->unexplained_bytes == 0 &&
                    a.index.entries.size() == good->entries.size() &&
                    a.index.directories == good->directories);
        }
    }
}

// ADR-0033: whatever a repair of any bytes gives can be read from end to end.
inline constexpr std::uint64_t mend_limit = std::uint64_t{16} << 20;
inline std::optional<Bytes> mended(solid::ArchiveFile in) {
    auto m = solid::Mended::make(in, {}, {}, mend_limit);
    if (!m || m->only_counted() || m->size() > mend_limit) {
        return std::nullopt;
    }
    auto all = m->read(0, m->size());
    require(all.has_value());
    return std::move(*all);
}
inline std::optional<Bytes> mended(View from) { return mended(solid::bytes_without_index(from)); }
// A whole archive with recovery data everywhere stays as it is, also after one byte was changed.
inline void repair_property(View bytes) {
    if (bytes.size() > mend_limit) {
        return;
    }
    const auto same = [&](const std::optional<Bytes> &got) {
        return got && std::ranges::equal(*got, bytes);
    };
    require(same(mended(bytes)));
    Bytes damaged(bytes.begin(), bytes.end());
    const auto at =
        (std::to_integer<std::size_t>(bytes[bytes.size() / 3]) * 65'537U + 11U) % damaged.size();
    damaged[at] ^= std::byte{0x10};
    require(same(mended(damaged)));
}

// ADR-0031: the input as volumes one after another, each as long as its head says, and the bytes
// they hold.
struct Volumes {
    std::vector<View> volumes;
    Bytes joined;
};
inline Volumes volumes_in(View bytes) {
    Volumes out;
    while (!bytes.empty() && out.volumes.size() < 16) {
        const auto head = solid::read_volume_head(bytes);
        const auto rest = bytes.size() - std::min(bytes.size(), solid::volume_head_bytes);
        const auto size = !head || head->length > rest
                              ? bytes.size()
                              : solid::volume_head_bytes + static_cast<std::size_t>(head->length);
        out.volumes.push_back(bytes.first(size));
        if (size > solid::volume_head_bytes) {
            const auto piece = bytes.first(size).subspan(solid::volume_head_bytes);
            out.joined.insert(out.joined.end(), piece.begin(), piece.end());
        }
        bytes = bytes.subspan(size);
    }
    return out;
}
} // namespace fuzz
