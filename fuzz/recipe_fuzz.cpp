// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: the recipe texts and the seed mapping (solid/recipe.hpp, revisions 4 to 7;
// review 2026-12-14 R29, ADR-0022). The whole input is one text for parse_recipe and
// parse_seed_text; when it has at least 4 bytes, the first 4 (little endian) are also a Seed
// value. Only what the header promises is asserted:
//   * any value decodes to a valid recipe, whose encode_seed is the canonical Seed, value mod
//     recipe_count, and is the number a GEN record of the recipe's own revision may hold;
//   * recipe_text prints a valid recipe in the canonical spelling that parse_recipe reads back to
//     the same recipe, and seed_text prints a value that parse_seed_text and parse_recipe read
//     back;
//   * parse_recipe accepts a text without "0x" only when it is that canonical spelling of a valid
//     recipe, and a "0x" text exactly when parse_seed_text does, meaning decode_seed of the value
//     (in format version 1, of the value mod recipe_count_r6);
//   * neither the x86 filter (revision 5), KindProbe store routing (revision 6) nor small blocks
//     (revision 7) change a recipe's trailer level.
// fuzz/make_recipe_seeds.py writes the seeds.
#include "solid/recipe.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace seedarc::experimental;

namespace {
void require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

std::uint32_t base_trailer_level(solid::Recipe r) {
    r.fields.filter = solid::filter_none;
    r.fields.store = solid::store_none;
    r.fields.block = solid::block_none;
    r.fields.jpeg = false;
    return solid::trailer_level(r);
}

// Properties every valid recipe has.
void check_recipe(const solid::Recipe &r) {
    require(solid::valid_recipe(r));
    const auto seed = solid::encode_seed(r);
    require(solid::canonical_seed(seed));
    require(solid::canonical_record(solid::mapping_revision(r), seed));
    require(solid::decode_seed(seed) == r);
    const auto text = solid::recipe_text(r);
    const auto parsed = solid::parse_recipe(text);
    require(parsed && *parsed == r);
    std::string_view base = text;
    require(r.fields.jpeg == base.ends_with("/jpeg"));
    if (r.fields.jpeg) {
        base.remove_suffix(5);
    }
    if (r.fields.store == solid::store_kindprobe_r2) {
        require(base.ends_with("/store"));
        base.remove_suffix(6);
    } else {
        require(!base.ends_with("/store"));
    }
    require((r.fields.filter == solid::filter_x86) == base.ends_with("/x86"));
    require(solid::trailer_level(r) == base_trailer_level(r));
}

void check_value(std::uint32_t value) {
    const auto r = solid::decode_seed(value);
    check_recipe(r);
    require(solid::encode_seed(r) == value % solid::recipe_count);
    require(solid::canonical_seed(value) == (solid::encode_seed(r) == value));
    const auto text = solid::seed_text(value);
    require(solid::parse_seed_text(text) == value);
    const auto parsed = solid::parse_recipe(text, 2);
    require(parsed && *parsed == r);
    const auto first = solid::parse_recipe(text); // format version 1: revision 6's numbers
    require(first && *first == solid::decode_seed(value % solid::recipe_count_r6));
}

void check_text(std::string_view text) {
    const auto value = solid::parse_seed_text(text);
    if (value) {
        require(text.starts_with("0x") && text.size() >= 3 && text.size() <= 10);
        require(solid::parse_seed_text(solid::seed_text(*value)) == value);
    }
    const auto r = solid::parse_recipe(text, 2);
    if (text.starts_with("0x")) {
        require(r.has_value() == value.has_value());
        require(!r || *r == solid::decode_seed(*value));
    } else {
        require(!r || solid::recipe_text(*r) == text);
    }
    if (r) {
        check_recipe(*r);
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    check_text(std::string_view{reinterpret_cast<const char *>(data), size});
    if (size >= 4) {
        check_value(std::uint32_t{data[0]} | (std::uint32_t{data[1]} << 8) |
                    (std::uint32_t{data[2]} << 16) | (std::uint32_t{data[3]} << 24));
    }
    return 0;
}
