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

// ---- seed mapping revision 4 (ADR-0015)
// ----------------------------------------------------------
struct CodecSetting {
    std::uint8_t codec = 0;
    std::uint8_t level = 0;
    bool extreme = false;
    std::uint8_t dict_code = 0;
    std::uint8_t encoder = 0;
};

// The LZMA SDK encoder's presets in revision 4: the SDK has every binary-tree match finder and
// HC4, so it takes every liblzma preset except 0 without extreme (HC3). Fixed here, not asked of
// liblzma, so that the numbering never depends on a library; solid.archive checks that it equals
// codec::lzma2_sdk_supports.
constexpr bool sdk_preset(std::uint8_t level, bool extreme) noexcept {
    return extreme || level >= 1;
}

struct CodecTable {
    std::array<CodecSetting, codec_setting_count> items{};
    std::size_t filled = 0;
};

constexpr CodecTable make_codec_table() {
    CodecTable t;
    const auto add = [&t](CodecSetting s) {
        if (t.filled < t.items.size()) {
            t.items[t.filled] = s;
        }
        ++t.filled;
    };
    for (std::uint8_t level = 1; level <= 19; ++level) {
        add({static_cast<std::uint8_t>(codec::solid_zstd), level, false, 0, encoder_liblzma});
    }
    for (const auto encoder : {encoder_liblzma, encoder_sdk}) {
        for (std::uint8_t level = 0; level <= 9; ++level) {
            for (const bool extreme : {false, true}) {
                if (encoder == encoder_sdk && !sdk_preset(level, extreme)) {
                    continue;
                }
                for (std::uint8_t dict = 0; dict < dict_sizes.size(); ++dict) {
                    add({static_cast<std::uint8_t>(codec::solid_lzma2), level, extreme, dict,
                         encoder});
                }
            }
        }
    }
    return t;
}
constexpr CodecTable codec_table = make_codec_table();
static_assert(codec_table.filled == codec_setting_count, "codec setting count");
static_assert(recipe_count_r4 == 74'472, "revision 4 recipe count (ADR-0015)");
static_assert(recipe_count_r5 == 148'944, "revision 5 recipe count (ADR-0019)");
static_assert(recipe_count_r6 == 297'888, "revision 6 recipe count (ADR-0022)");
static_assert(recipe_count_r7 == 1'191'552, "revision 7 recipe count (ADR-0032)");
static_assert(recipe_count == 2'383'104, "revision 9 recipe count (ADR-0038)");

// By block_*: the shared limit (0: none, the frame limit applies) and the recipe text.
struct Block {
    std::uint64_t limit;
    std::string_view text;
};
constexpr std::array<Block, 4> blocks{{
    {0, ""},
    {4ULL << 20, "/block-4MiB"},
    {1ULL << 20, "/block-1MiB"},
    {0, "/block-file"},
}};
static_assert(recipe_count_r7 == blocks.size() * recipe_count_r6, "one band per block setting");

std::uint32_t plan_index(const Plan &p) noexcept {
    return p.k == 1 ? 0U : 1U + (std::uint32_t{p.k} - 2) * 4 + p.rule;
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
             codec::lzma2_sdk_supports(f.level, f.extreme))) &&
           f.filter <= filter_x86 && f.store <= store_kindprobe_r2 && f.block < blocks.size();
}

std::uint64_t frame_limit(const RecipeFields &f) noexcept { return frame_limits[f.frame_code]; }

std::uint64_t shared_limit(const RecipeFields &f) noexcept {
    return f.block == block_none ? frame_limit(f) : std::min(blocks[f.block].limit, frame_limit(f));
}

std::uint32_t dict_size(const RecipeFields &f) noexcept { return dict_sizes[f.dict_code]; }

std::uint32_t encode_seed(const Recipe &r) noexcept {
    const auto &f = r.fields;
    std::uint32_t c = 0;
    while (c + 1 < codec_setting_count &&
           !(codec_table.items[c].codec == f.codec && codec_table.items[c].level == f.level &&
             codec_table.items[c].extreme == f.extreme &&
             codec_table.items[c].dict_code == f.dict_code &&
             codec_table.items[c].encoder == f.encoder)) {
        ++c;
    }
    return ((c * static_cast<std::uint32_t>(frame_limits.size()) + f.frame_code) * 2 +
            (f.dedup ? 1U : 0U)) *
               plan_count +
           plan_index(r.plan) + (f.filter == filter_x86 ? recipe_count_r4 : 0U) +
           (f.store == store_kindprobe_r2 ? recipe_count_r5 : 0U) + f.block * recipe_count_r6 +
           (f.jpeg ? recipe_count_r7 : 0U);
}

Recipe decode_seed(std::uint32_t value) noexcept {
    auto n = value % recipe_count;
    const bool jpeg = n >= recipe_count_r7;
    n %= recipe_count_r7;
    const auto block = static_cast<std::uint8_t>(n / recipe_count_r6);
    n %= recipe_count_r6;
    const auto store = n >= recipe_count_r5 ? store_kindprobe_r2 : store_none;
    n %= recipe_count_r5;
    const auto filter = n >= recipe_count_r4 ? filter_x86 : filter_none;
    n %= recipe_count_r4;
    const auto p = n % plan_count;
    n /= plan_count;
    const bool dedup = n % 2 != 0;
    n /= 2;
    const auto frame = n % static_cast<std::uint32_t>(frame_limits.size());
    const auto &s = codec_table.items[n / static_cast<std::uint32_t>(frame_limits.size())];
    Recipe r;
    r.plan = p == 0 ? Plan{0, 1}
                    : Plan{static_cast<std::uint8_t>((p - 1) % 4),
                           static_cast<std::uint8_t>((p - 1) / 4 + 2)};
    r.fields = {static_cast<std::uint8_t>(frame),
                s.codec,
                s.level,
                s.extreme,
                dedup,
                s.dict_code,
                s.encoder,
                filter,
                store,
                block,
                jpeg};
    return r;
}

std::optional<std::uint32_t> parse_seed_text(std::string_view text) noexcept {
    if (!text.starts_with("0x")) {
        return std::nullopt;
    }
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

std::string recipe_text(const Recipe &r) {
    const auto &f = r.fields;
    const auto frame =
        f.frame_code == 0 ? std::string{"whole"} : std::to_string(frame_limit(f) >> 20) + "MiB";
    return "solid/" + std::string{codec_names[f.codec]} + "-" + std::to_string(f.level) +
           (f.extreme ? "e" : "") +
           (f.dict_code != 0 ? "-dict" + std::to_string(dict_size(f) >> 20) + "MiB" : "") +
           (f.encoder == encoder_sdk ? "-sdk" : "") + "/g" + std::to_string(r.plan.k) + "-r" +
           std::to_string(r.plan.rule) + "/frame-" + frame + std::string{blocks[f.block].text} +
           (f.dedup ? "/dedup" : "") + (f.filter == filter_x86 ? "/x86" : "") +
           (f.store == store_kindprobe_r2 ? "/store" : "") + (f.jpeg ? "/jpeg" : "");
}

std::optional<Recipe> parse_recipe(std::string_view text, std::uint32_t format) {
    if (text.starts_with("0x")) {
        const auto value = parse_seed_text(text);
        return value ? std::optional{decode_seed(format == 1 ? *value % recipe_count_r6 : *value)}
                     : std::nullopt;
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
    const auto field_number = [](std::optional<std::string_view> s) -> std::optional<std::uint8_t> {
        if (!s || s->size() > 3) {
            return std::nullopt;
        }
        const auto n = decimal(*s);
        return n && *n < 256 ? std::optional{static_cast<std::uint8_t>(*n)} : std::nullopt;
    };
    Recipe r;
    if (text.ends_with("/jpeg")) {
        r.fields.jpeg = true; // revision 9 (ADR-0038)
        text.remove_suffix(5);
    }
    if (text.ends_with("/store")) {
        r.fields.store = store_kindprobe_r2; // revision 6 (ADR-0022)
        text.remove_suffix(6);
    }
    if (text.ends_with("/x86")) {
        r.fields.filter = filter_x86; // revision 5 (ADR-0019)
        text.remove_suffix(4);
    }
    if (text.ends_with("/dedup")) {
        r.fields.dedup = true; // the canonical check below rejects any other spelling
        text.remove_suffix(6);
    }
    for (std::uint8_t b = block_none + 1; b < blocks.size(); ++b) { // revision 7 (ADR-0032)
        if (text.ends_with(blocks[b].text)) {
            r.fields.block = b;
            text.remove_suffix(blocks[b].text.size());
            break;
        }
    }
    const auto codec_name = take("solid/", '-');
    const auto codec = codec_name ? std::ranges::find(codec_names, *codec_name) : codec_names.end();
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

std::uint32_t trailer_level(const Recipe &r) {
    // India, 2026-12-04, dev "all" tree (1.48 MB raw trailer): level 19 about 237.5 KB in
    // 0.7-1.2 s, 9 about 256 KB in 0.06 s, 3 about 285 KB in 0.015 s; level 19 took about a third
    // of the fastest tier's 2.86 s and 0.3 % of the smallest tier's 298 s.
    struct Level {
        std::string_view recipe;
        std::uint32_t level;
    };
    constexpr std::array<Level, 5> levels{{
        {"solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup", 19},
        {"solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup", 19},
        {"solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup", 9},
        {"solid/zstd-17/g1-r0/frame-32MiB/dedup", 9},
        {"solid/zstd-3/g1-r0/frame-32MiB/dedup", 3},
    }};
    auto base = r; // revisions 5 to 9: these fields do not change the trailer level
    base.fields.filter = filter_none;
    base.fields.store = store_none;
    base.fields.block = block_none;
    base.fields.jpeg = false;
    const auto text = recipe_text(base);
    for (const auto &l : levels) {
        if (l.recipe == text) {
            return l.level;
        }
    }
    return default_trailer_level;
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
