// SPDX-License-Identifier: GPL-3.0-or-later
// ADR-0013 amendment 2: constraint rules on a preference tier (preference-search r1 §3,
// constraint rules revision 2, see solid_archive.hpp). Pure functions of the tier and the
// constraints: no probe of the machine or of the files, so one tier and one set of constraints give
// one recipe everywhere.
#include "seedarc/solid_archive.hpp"

#include "codec/jpeg.hpp"
#include "codec/solid.hpp"
#include "solid/encode.hpp"
#include "solid/recipe.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace seedarc::experimental {
namespace {
using solid::RecipeFields;

// Fast decode (r1 §3, DEV-068): the Zstandard recipe nearest each LZMA2 tier in size. Only medium
// has one: zstd-19 with 128 MiB frames, 76.6 MB against 73.5 MB on the dev "all" tree (+4.2%),
// verify 3.4 s against 6.0 s. smallest and smaller have none within reach.
struct FastDecode {
    std::string_view tier;
    std::string_view recipe; // empty: none
};
constexpr std::array<FastDecode, 3> fast_decode{{
    {"smallest", ""},
    {"smaller", ""},
    {"medium",
     "solid/zstd-19/g1-r0/frame-128MiB/dedup/x86/store"}, // keeps filter & store (ADR-0019/0022)
}};

// Frame codes from the largest limit down: whole (1 GiB), 256, 128, 64, 32, 16 MiB.
constexpr std::array<std::uint8_t, 6> frames_down{0, 5, 4, 3, 2, 1};

std::optional<std::uint8_t> lower_frame(std::uint8_t code) noexcept {
    for (std::size_t i = 0; i + 1 < frames_down.size(); ++i) {
        if (frames_down[i] == code) {
            return frames_down[i + 1];
        }
    }
    return std::nullopt;
}

std::string frame_name(const RecipeFields &f) {
    return f.frame_code == 0 ? std::string{"whole"}
                             : std::to_string(solid::frame_limit(f) >> 20) + "MiB";
}

std::string dict_name(const RecipeFields &f) {
    return f.dict_code == 0 ? std::string{"preset"}
                            : std::to_string(solid::dict_size(f) >> 20) + "MiB";
}

Error refused(std::string_view constraint, std::string_view why) {
    return {ErrorCode::invalid_argument, std::string{constraint} + ": " + std::string{why}};
}

std::expected<std::uint64_t, Error> decode_memory(const RecipeFields &f) {
    auto need = codec::solid_decoder_memory(f.codec, solid::frame_limit(f));
    if (need && f.jpeg) { // a photo may take this much whatever the frame limit (ADR-0038)
        need = std::max(*need, codec::JpegLimits{}.decode_memory);
    }
    return need;
}

// Constraint rules revision 2 (tier-fix-r1): one worker at the frame limit as encode.cpp counts it
// (solid::worker_pack_memory), plus the process's own memory, since --max-pack-memory bounds what
// the whole process uses. Revision 1 counted 2 x frame + encoder and was 9% under on a 1 GiB frame
// (holdout-r1 H5).
constexpr std::uint64_t process_allowance = std::uint64_t{64} << 20;

std::expected<std::uint64_t, Error> pack_memory(const RecipeFields &f) {
    const auto worker = solid::worker_pack_memory(f, solid::frame_limit(f));
    if (!worker) {
        return std::unexpected(worker.error());
    }
    return std::max(*worker, f.jpeg ? codec::JpegLimits{}.encode_memory : 0) + process_allowance;
}

class Rules {
  public:
    explicit Rules(solid::Recipe recipe) : recipe_(std::move(recipe)) {}

    [[nodiscard]] RecipeFields &fields() noexcept { return recipe_.fields; }
    [[nodiscard]] const solid::Recipe &recipe() const noexcept { return recipe_; }
    [[nodiscard]] std::vector<ConstraintChange> &changes() noexcept { return changes_; }

    void note(std::string_view constraint, std::string_view field, std::string from,
              std::string to) {
        changes_.push_back(
            {std::string{constraint}, std::string{field}, std::move(from), std::move(to)});
    }

    void set_frame(std::string_view constraint, std::uint8_t code) {
        auto &f = recipe_.fields;
        auto before = frame_name(f);
        f.frame_code = code;
        note(constraint, "frame", std::move(before), frame_name(f));
        // A dictionary larger than the frame does nothing (ADR-0011; the encoders cap it at the
        // input): keep the largest one within the frame, or the preset's.
        if (f.codec == codec::solid_lzma2 && solid::dict_size(f) > solid::frame_limit(f)) {
            auto dict_before = dict_name(f);
            while (f.dict_code != 0 && solid::dict_size(f) > solid::frame_limit(f)) {
                --f.dict_code;
            }
            note(constraint, "dictionary", std::move(dict_before), dict_name(f));
        }
    }

  private:
    solid::Recipe recipe_;
    std::vector<ConstraintChange> changes_;
};
} // namespace

std::expected<ConstrainedTier, Error> constrain_tier(const Tier &tier, const Constraints &c) {
    auto parsed = solid::parse_recipe(tier.recipe);
    if (!parsed) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "tier recipe does not parse"});
    }
    Rules rules{*parsed};
    // No smaller frame or other codec makes a photo need less, so these are refused.
    if (parsed->fields.jpeg) {
        if (c.fast_decode) {
            return std::unexpected(
                refused("fast-decode", "photos (/jpeg) are slow to restore; use a tier"));
        }
        if (c.max_decode_memory && *c.max_decode_memory < codec::JpegLimits{}.decode_memory) {
            return std::unexpected(
                refused("max-decode-memory", "restoring a photo (/jpeg) may take 512 MiB"));
        }
        if (c.max_pack_memory &&
            *c.max_pack_memory < codec::JpegLimits{}.encode_memory + process_allowance) {
            return std::unexpected(
                refused("max-pack-memory", "packing a photo (/jpeg) may take 1 GiB + 64 MiB"));
        }
    }

    if (c.fast_decode && rules.fields().codec == codec::solid_lzma2) {
        std::string_view to;
        for (const auto &row : fast_decode) {
            if (row.tier == tier.name) {
                to = row.recipe;
            }
        }
        if (to.empty()) {
            return std::unexpected(refused(
                "fast-decode", "tier " + std::string{tier.name} +
                                   " has no fast-decode version (no Zstandard recipe comes near "
                                   "its size); choose medium or faster"));
        }
        auto swapped = solid::parse_recipe(to);
        if (!swapped) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "fast-decode recipe does not parse"});
        }
        rules = Rules{*swapped};
        rules.note("fast-decode", "codec", std::string{tier.recipe}, std::string{to});
    }

    if (c.max_extract_bytes && solid::frame_limit(rules.fields()) > *c.max_extract_bytes) {
        std::optional<std::uint8_t> fit;
        for (const auto code : frames_down) {
            if (solid::frame_limits[code] <= *c.max_extract_bytes) {
                fit = code;
                break;
            }
        }
        if (!fit) {
            return std::unexpected(
                refused("max-extract", "below the smallest frame limit (16 MiB)"));
        }
        rules.set_frame("max-extract", *fit);
    }

    if (c.max_decode_memory) {
        for (;;) {
            const auto need = decode_memory(rules.fields());
            if (!need) {
                return std::unexpected(need.error());
            }
            if (*need <= *c.max_decode_memory) {
                break;
            }
            const auto lower = lower_frame(rules.fields().frame_code);
            if (!lower) {
                return std::unexpected(refused("max-decode-memory", "even a 16 MiB frame needs " +
                                                                        std::to_string(*need) +
                                                                        " bytes to decode"));
            }
            rules.set_frame("max-decode-memory", *lower);
        }
    }

    if (c.max_pack_memory) {
        for (;;) {
            const auto need = pack_memory(rules.fields());
            if (!need) {
                return std::unexpected(need.error());
            }
            if (*need <= *c.max_pack_memory) {
                break;
            }
            auto &f = rules.fields();
            if (f.codec == codec::solid_lzma2 && f.dict_code != 0) {
                auto before = dict_name(f);
                --f.dict_code;
                rules.note("max-pack-memory", "dictionary", std::move(before), dict_name(f));
                continue;
            }
            const auto lower = lower_frame(f.frame_code);
            if (!lower) {
                return std::unexpected(refused("max-pack-memory", "even a 16 MiB frame needs " +
                                                                      std::to_string(*need) +
                                                                      " bytes per worker"));
            }
            rules.set_frame("max-pack-memory", *lower);
        }
    }

    if (!solid::valid_recipe(rules.recipe())) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "constrained recipe is not valid"});
    }
    return ConstrainedTier{solid::recipe_text(rules.recipe()), std::move(rules.changes())};
}

std::expected<std::uint64_t, Error> recipe_decode_memory(std::string_view recipe) {
    const auto r = solid::parse_recipe(recipe);
    if (!r) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid recipe"});
    }
    return decode_memory(r->fields);
}

std::expected<std::uint64_t, Error> recipe_pack_memory(std::string_view recipe) {
    const auto r = solid::parse_recipe(recipe);
    if (!r) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid recipe"});
    }
    return pack_memory(r->fields);
}

std::expected<ResolvedRecipe, Error> resolve_recipe(std::string_view recipe, std::uint32_t format) {
    const auto r = solid::parse_recipe(recipe, format); // the parse pack_tree uses
    if (!r) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a solid recipe (canonical text or 0x Seed value)"});
    }
    return ResolvedRecipe{solid::recipe_text(*r), solid::encode_seed(*r),
                          solid::parse_seed_text(recipe)};
}
} // namespace seedarc::experimental
