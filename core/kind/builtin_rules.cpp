// SPDX-License-Identifier: GPL-3.0-or-later
// The pinned KindProbe ruleset, built in. core/CMakeLists.txt checks the SHA256 of
// third_party/kindprobe/seedarc/rules.json and writes its bytes to kind_rules_json.inc.
#include "seedarc/kind_probe.hpp"

#include <string_view>

namespace seedarc::experimental::kind {
namespace {
constexpr unsigned char rules_json[] = {
#include "seedarc/kind_rules_json.inc"
};
} // namespace

const std::expected<Ruleset, Error> &builtin_ruleset() {
    static const std::expected<Ruleset, Error> ruleset = []() -> std::expected<Ruleset, Error> {
        auto parsed = Ruleset::parse(
            std::string_view{reinterpret_cast<const char *>(rules_json), sizeof rules_json});
        if (parsed && parsed->ruleset_id() != builtin_ruleset_id) {
            return std::unexpected(Error{ErrorCode::integrity_error,
                                         "kindprobe: the built-in rules.json declares an unexpected ruleset_id"});
        }
        return parsed;
    }();
    return ruleset;
}

} // namespace seedarc::experimental::kind
