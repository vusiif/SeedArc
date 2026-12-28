// SPDX-License-Identifier: GPL-3.0-or-later
#include "eggs.hpp"

#include <algorithm>
#include <array>

namespace seedarc::cli {
namespace {
constexpr std::array<Egg, 1> all{{
    {"egg/photos@1", "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store/jpeg",
     "folders of JPEG photos: each JPEG is recompressed and restored byte for byte, everything "
     "else is packed as tier medium does",
     "JPEG files about 17% smaller (34 public photos, 2026-12-28)",
     "packing about 3 MB/s and extracting about 8 MB/s per thread; up to 1 GiB of memory per photo "
     "to pack, 512 MiB to extract"},
}};
constexpr std::uint64_t worth_a_hint = std::uint64_t{100} << 20;
} // namespace

std::span<const Egg> eggs() noexcept { return all; }

const Egg *find_egg(std::string_view name) noexcept {
    const auto it = std::ranges::find(all, name, &Egg::name);
    return it == all.end() ? nullptr : &*it;
}

std::optional<std::string> photo_hint(std::uint64_t photos, std::uint64_t total) {
    if (photos < worth_a_hint || photos > total || photos < total - photos) {
        return std::nullopt;
    }
    const auto share = static_cast<double>(photos) / static_cast<double>(total);
    const auto percent = [](double v) { return std::to_string(static_cast<int>(v * 100 + 0.5)); };
    return percent(share) + "% of this input is JPEG; --recipe " + std::string{all[0].name} +
           " would make the archive about " + percent(share * 0.17) +
           "% smaller, but much slower to pack and extract (seedarc egg --list)";
}
} // namespace seedarc::cli
