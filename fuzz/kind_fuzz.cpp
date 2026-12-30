// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: KindProbe file matcher (core/kind/) and Ruleset::parse JSON loader.
// Exercises all 20 built-in container checks against untrusted bytes via in-memory read_at, and
// feeds object-like inputs into Ruleset::parse to exercise the strict JSON reader and schema
// checks.
#include "seedarc/kind_probe.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string_view>

using namespace seedarc::experimental;

namespace {
void require(bool condition) {
    if (!condition) {
        std::abort();
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    const auto &rules = kind::builtin_ruleset();
    require(rules.has_value());

    const std::span<const std::byte> bytes{reinterpret_cast<const std::byte *>(data), size};
    const auto &budget = rules->budget();
    kind::Input in;
    in.head = bytes.first(std::min<std::size_t>(size, static_cast<std::size_t>(budget.head)));
    in.tail = bytes.last(std::min<std::size_t>(size, static_cast<std::size_t>(budget.tail)));
    in.size = size;
    in.read_at = [bytes](std::uint64_t offset, std::span<std::byte> out) {
        if (offset > bytes.size() || out.size() > bytes.size() - offset) {
            return false;
        }
        if (!out.empty()) {
            std::memcpy(out.data(), bytes.data() + static_cast<std::size_t>(offset), out.size());
        }
        return true;
    };
    const auto result = rules->probe(in);
    require(result.has_value());
    require(std::ranges::is_sorted(result->facts, {}, &kind::Fact::name));

    if (size > 0 && (data[0] == '{' || data[0] == ' ' || data[0] == '\n' || data[0] == '\t')) {
        (void)kind::Ruleset::parse(std::string_view{reinterpret_cast<const char *>(data), size});
    }
    return 0;
}
