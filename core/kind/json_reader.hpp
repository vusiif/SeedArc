// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A strict reader for the JSON that KindProbe's seedarc bundle uses (rules.json, vectors.jsonl):
// RFC 8259 syntax restricted to ASCII text and non-negative integers. Anything else is refused,
// not guessed at: bytes 0x80 and above, \u escapes beyond U+007F, negative numbers, fractions and
// exponents, leading zeros, integers above UINT64_MAX, duplicate object keys, nesting deeper than
// `max_depth`, and trailing data. Internal to libseedarc (and its tests); not a general JSON API.

#include "seedarc/error.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::json {

struct Value {
    enum class Kind { null, boolean, integer, string, array, object };
    Kind kind = Kind::null;
    bool boolean = false;
    std::uint64_t integer = 0;
    std::string string;
    std::vector<Value> items;       // array elements, or object member values
    std::vector<std::string> keys;  // object member names, parallel to `items`, in input order

    [[nodiscard]] bool is(Kind k) const noexcept { return kind == k; }
    // The member named `key` of an object, or nullptr (also for non-objects).
    [[nodiscard]] const Value *find(std::string_view key) const noexcept;
};

inline constexpr std::size_t default_max_depth = 32;

[[nodiscard]] std::expected<Value, Error> parse(std::string_view text,
                                               std::size_t max_depth = default_max_depth);

} // namespace seedarc::json
