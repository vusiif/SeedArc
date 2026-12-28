// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Eggs: named recipes for one kind of input, which the user picks (ADR-0038). A name stands for a
// recipe and lives in the command line only; archives record the recipe.
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace seedarc::cli {
struct Egg {
    std::string_view name; // egg/<what>@<revision>: a revision never changes its recipe
    std::string_view recipe;
    std::string_view what;
    std::string_view gain;
    std::string_view cost;
};
inline constexpr std::string_view egg_prefix = "egg/";
[[nodiscard]] std::span<const Egg> eggs() noexcept;
[[nodiscard]] const Egg *find_egg(std::string_view name) noexcept;

// What to say of an input of `total` bytes with `photos` bytes of JPEG files; none when an egg
// would not help much.
[[nodiscard]] std::optional<std::string> photo_hint(std::uint64_t photos, std::uint64_t total);
} // namespace seedarc::cli
