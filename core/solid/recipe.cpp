// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/recipe.hpp"

#include "codec/lzma_sdk.hpp"
#include "codec/solid.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace seedarc::experimental::solid {
namespace {
constexpr std::array<std::string_view, 2> codec_names{"zstd", "lzma2"};

bool valid_plan(const Plan &p) noexcept {
    return p.rule < 4 && p.k >= 1 && p.k <= max_groups && (p.k != 1 || p.rule == 0);
}

std::optional<std::uint64_t> decimal(std::string_view text) {
    if (text.empty() || text.size() > 12) {
        return std::nullopt;
    }
    std::uint64_t v = 0;
    for (const auto c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        v = v * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return v;
}

// "0x" then 1-8 lower-case hex digits.
std::optional<std::uint32_t> hex32(std::string_view text) {
    text.remove_prefix(2);
    if (text.empty() || text.size() > 8) {
        return std::nullopt;
    }
    std::uint32_t v = 0;
    for (const auto c : text) {
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) {
            return std::nullopt;
        }
        v = (v << 4) | static_cast<std::uint32_t>(d);
    }
    return v;
}
} // namespace

bool valid_recipe(const Recipe &r) noexcept {
    const auto &f = r.fields;
    return valid_plan(r.plan) && f.frame_code < frame_limits.size() &&
           codec::valid_solid_codec(f.codec, f.level) &&
           (!f.extreme || f.codec == codec::solid_lzma2) && f.dict_code < dict_sizes.size() &&
           (f.dict_code == 0 || f.codec == codec::solid_lzma2) &&
           (f.encoder == encoder_liblzma ||
            (f.encoder == encoder_sdk && f.codec == codec::solid_lzma2 &&
             codec::lzma2_sdk_supports(f.level, f.extreme)));
}

std::uint64_t frame_limit(const RecipeFields &f) noexcept { return frame_limits[f.frame_code]; }

std::uint32_t dict_size(const RecipeFields &f) noexcept { return dict_sizes[f.dict_code]; }

std::uint32_t encode_seed(const Recipe &r) noexcept {
    const auto &f = r.fields;
    return std::uint32_t{r.plan.rule} | (static_cast<std::uint32_t>(r.plan.k - 1) << 2) |
           (std::uint32_t{f.frame_code} << 5) | (std::uint32_t{f.codec} << 8) |
           (std::uint32_t{f.level} << 10) | (f.extreme ? 1U << 15 : 0U) |
           (f.dedup ? 1U << 16 : 0U) | (std::uint32_t{f.dict_code} << 17) |
           (std::uint32_t{f.encoder} << 20);
}

std::optional<Recipe> decode_seed(std::uint32_t value) noexcept {
    if ((value >> 22) != 0) {
        return std::nullopt;
    }
    const Recipe r{{static_cast<std::uint8_t>(value & 3), static_cast<std::uint8_t>(((value >> 2) & 7) + 1)},
                   {static_cast<std::uint8_t>((value >> 5) & 7),
                    static_cast<std::uint8_t>((value >> 8) & 3),
                    static_cast<std::uint8_t>((value >> 10) & 31), ((value >> 15) & 1) != 0,
                    ((value >> 16) & 1) != 0, static_cast<std::uint8_t>((value >> 17) & 7),
                    static_cast<std::uint8_t>((value >> 20) & 3)}};
    return valid_recipe(r) ? std::optional{r} : std::nullopt;
}

std::string recipe_text(const Recipe &r) {
    const auto &f = r.fields;
    const auto frame =
        f.frame_code == 0 ? std::string{"whole"} : std::to_string(frame_limit(f) >> 20) + "MiB";
    return "solid/" + std::string{codec_names[f.codec]} + "-" + std::to_string(f.level) +
           (f.extreme ? "e" : "") +
           (f.dict_code != 0 ? "-dict" + std::to_string(dict_size(f) >> 20) + "MiB" : "") +
           (f.encoder == encoder_sdk ? "-sdk" : "") + "/g" + std::to_string(r.plan.k) + "-r" +
           std::to_string(r.plan.rule) + "/frame-" + frame + (f.dedup ? "/dedup" : "");
}

std::optional<Recipe> parse_recipe(std::string_view text) {
    if (text.starts_with("0x")) {
        const auto bits = hex32(text);
        return bits ? decode_seed(*bits) : std::nullopt;
    }
    const std::string_view original = text;
    // Consumes `prefix`, then a non-empty field up to `stop` (or the end when stop is '\0').
    const auto take = [&text](std::string_view prefix,
                              char stop) -> std::optional<std::string_view> {
        if (!text.starts_with(prefix)) {
            return std::nullopt;
        }
        text.remove_prefix(prefix.size());
        const auto end = stop == '\0' ? text.size() : text.find(stop);
        if (end == std::string_view::npos || end == 0) {
            return std::nullopt;
        }
        const auto field = text.substr(0, end);
        text.remove_prefix(stop == '\0' ? end : end + 1);
        return field;
    };
    const auto field_number =
        [](std::optional<std::string_view> s) -> std::optional<std::uint8_t> {
        if (!s || s->size() > 3) {
            return std::nullopt;
        }
        const auto n = decimal(*s);
        return n && *n < 256 ? std::optional{static_cast<std::uint8_t>(*n)} : std::nullopt;
    };
    Recipe r;
    if (text.ends_with("/dedup")) {
        r.fields.dedup = true; // the canonical check below rejects any other spelling
        text.remove_suffix(6);
    }
    const auto codec_name = take("solid/", '-');
    const auto codec =
        codec_name ? std::ranges::find(codec_names, *codec_name) : codec_names.end();
    if (codec == codec_names.end()) {
        return std::nullopt;
    }
    r.fields.codec = static_cast<std::uint8_t>(codec - codec_names.begin());
    auto level_text = take("", '/');
    if (level_text && level_text->ends_with("-sdk")) {
        r.fields.encoder = encoder_sdk;
        level_text->remove_suffix(4);
    }
    if (const auto dict = level_text ? level_text->find("-dict") : std::string_view::npos;
        dict != std::string_view::npos) {
        const auto size = level_text->substr(dict + 5);
        const auto it = std::ranges::find_if(dict_sizes, [&](std::uint32_t v) {
            return v != 0 && std::to_string(v >> 20) + "MiB" == size;
        });
        if (it == dict_sizes.end()) {
            return std::nullopt;
        }
        r.fields.dict_code = static_cast<std::uint8_t>(it - dict_sizes.begin());
        level_text = level_text->substr(0, dict);
    }
    if (level_text && level_text->ends_with('e')) {
        r.fields.extreme = true; // valid_recipe rejects it for Zstd
        level_text->remove_suffix(1);
    }
    const auto level = field_number(level_text);
    const auto k = field_number(take("g", '-'));
    const auto rule = field_number(take("r", '/'));
    const auto frame = take("frame-", '\0');
    if (!level || !k || !rule || !frame) {
        return std::nullopt;
    }
    r.fields.level = *level;
    r.plan.k = *k;
    r.plan.rule = *rule;
    if (*frame != "whole") {
        const auto it = std::ranges::find_if(frame_limits, [&](std::uint64_t v) {
            return std::to_string(v >> 20) + "MiB" == *frame;
        });
        if (it == frame_limits.begin() || it == frame_limits.end()) {
            return std::nullopt;
        }
        r.fields.frame_code = static_cast<std::uint8_t>(it - frame_limits.begin());
    }
    if (!valid_recipe(r)) {
        return std::nullopt;
    }
    // The text must be the canonical spelling of the result (no leading zeros, "+", spaces...).
    return recipe_text(r) == original ? std::optional{r} : std::nullopt;
}

std::string seed_text(std::uint32_t value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out = "0x";
    bool started = false;
    for (int shift = 28; shift >= 0; shift -= 4) {
        const auto d = (value >> shift) & 15;
        started = started || d != 0 || shift == 0;
        if (started) {
            out += digits[d];
        }
    }
    return out;
}

std::string group_key(std::uint8_t rule, std::string_view path, std::uint64_t size) {
    switch (rule) {
    case 0: {
        const auto slash = path.find('/');
        return slash == std::string_view::npos ? std::string{} : std::string{path.substr(0, slash)};
    }
    case 1: {
        const auto first = path.find('/');
        if (first == std::string_view::npos) {
            return {};
        }
        const auto second = path.find('/', first + 1);
        return std::string{second == std::string_view::npos ? path.substr(0, first)
                                                            : path.substr(0, second)};
    }
    case 2: {
        const auto base = path.substr(path.rfind('/') + 1); // npos + 1 == 0
        const auto dot = base.rfind('.');
        std::string ext = dot == std::string_view::npos || dot == 0
                              ? std::string{}
                              : std::string{base.substr(dot + 1)};
        for (auto &c : ext) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return ext;
    }
    default:
        return size <= 1024 ? "s" : size <= 16384 ? "m" : "l";
    }
}

std::uint8_t Grouping::of(std::uint8_t rule, std::string_view path, std::uint64_t size) const {
    const auto it = keys.find(group_key(rule, path, size));
    return it == keys.end() ? other : it->second;
}

Grouping grouping_by_bytes(const Plan &p, const std::map<std::string, std::uint64_t> &bytes) {
    std::vector<std::pair<std::uint64_t, std::string>> order;
    order.reserve(bytes.size());
    for (const auto &[key, n] : bytes) {
        order.emplace_back(n, key);
    }
    std::ranges::sort(order, [](const auto &a, const auto &b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    Grouping g;
    const auto named = std::min<std::size_t>(std::size_t{p.k} - 1, order.size());
    for (std::size_t r = 0; r < named; ++r) {
        g.keys[order[r].second] = static_cast<std::uint8_t>(r);
    }
    g.other = static_cast<std::uint8_t>(named);
    return g;
}
} // namespace seedarc::experimental::solid
