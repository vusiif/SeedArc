// SPDX-License-Identifier: GPL-3.0-or-later
#include "seedarc/archive_path.hpp"

#include "filesystem/unicode_profile.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

namespace seedarc::experimental {
namespace {
namespace unicode = internal::unicode;

Error unsafe(std::string message) { return {ErrorCode::unsafe_path, std::move(message)}; }

// Windows device names (ADR-0001), compared after ASCII uppercasing of the part before the
// first dot, with trailing spaces removed.
bool reserved_name(std::u32string_view component) {
    auto base = component.substr(0, component.find(U'.'));
    while (!base.empty() && base.back() == U' ') {
        base.remove_suffix(1);
    }
    if (base.size() < 3 || base.size() > 7) {
        return false; // every reserved name has 3 to 7 characters
    }
    std::u32string upper{base};
    for (auto &c : upper) {
        if (c >= U'a' && c <= U'z') {
            c = c - U'a' + U'A';
        }
    }
    if (upper == U"CON" || upper == U"PRN" || upper == U"AUX" || upper == U"NUL" ||
        upper == U"CLOCK$" || upper == U"CONIN$" || upper == U"CONOUT$") {
        return true;
    }
    return upper.size() == 4 && (upper.starts_with(U"COM") || upper.starts_with(U"LPT")) &&
           ((upper[3] >= U'1' && upper[3] <= U'9') || upper[3] == U'\u00b9' ||
            upper[3] == U'\u00b2' || upper[3] == U'\u00b3');
}

// The platform's wide form of a validated component: UTF-16 on Windows (NT names), UTF-32
// where wchar_t holds a full scalar value (Linux; callers there use the original UTF-8 bytes).
std::wstring to_wide(std::u32string_view component) {
    std::wstring wide;
    wide.reserve(component.size());
    for (const auto c : component) {
        if constexpr (sizeof(wchar_t) == 2) {
            if (c >= 0x10000) {
                const auto v = c - 0x10000;
                wide.push_back(static_cast<wchar_t>(0xd800 + (v >> 10)));
                wide.push_back(static_cast<wchar_t>(0xdc00 + (v & 0x3ff)));
                continue;
            }
        }
        wide.push_back(static_cast<wchar_t>(c));
    }
    return wide;
}

// Archive path profile (ADR-0005): strict UTF-8, every code point assigned in the pinned
// Unicode version, and already in NFC. Paths are never silently renamed.
std::expected<std::u32string, Error> decode_path(std::string_view path) {
    auto decoded = unicode::decode_utf8(path);
    if (!decoded) {
        return std::unexpected(unsafe("archive path is not valid UTF-8"));
    }
    if (!std::ranges::all_of(*decoded, unicode::is_assigned)) {
        return std::unexpected(unsafe("archive path contains a code point unassigned in Unicode " +
                                      std::string{unicode::ucd_version()}));
    }
    if (!unicode::is_nfc(*decoded)) {
        return std::unexpected(unsafe("archive path must already be NFC normalized"));
    }
    return std::move(*decoded);
}

// Splits a decoded path into checked components.
std::expected<std::vector<std::u32string>, Error> components_of(std::string_view path,
                                                                const PathLimits &limits) {
    if (path.empty()) {
        return std::unexpected(unsafe("empty archive path"));
    }
    if (path.size() > limits.max_path_bytes || path.size() > 4096) {
        return std::unexpected(Error{ErrorCode::resource_limit, "archive path exceeds byte limit"});
    }
    const auto decoded = decode_path(path);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const std::u32string &text = *decoded;
    for (const auto c : text) {
        if (c < 32 || c == 127 ||
            std::u32string_view{U"\\:<>\"|?*~"}.find(c) != std::u32string_view::npos) {
            return std::unexpected(unsafe("archive path contains a prohibited character"));
        }
    }
    std::vector<std::u32string> parts;
    std::size_t begin = 0;
    while (begin <= text.size()) {
        const auto slash = text.find(U'/', begin);
        const auto end = slash == std::u32string::npos ? text.size() : slash;
        const auto part = std::u32string_view{text}.substr(begin, end - begin);
        if (part.empty() || part == U"." || part == U".." || part.back() == U'.' ||
            part.back() == U' ' || reserved_name(part)) {
            return std::unexpected(unsafe("archive path contains an unsafe component"));
        }
        // 255 UTF-8 bytes: the Linux NAME_MAX, and at most 255 UTF-16 units on Windows.
        std::size_t utf8_bytes = 0;
        for (const auto c : part) {
            utf8_bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        }
        if (utf8_bytes > 255 || parts.size() >= limits.max_components || parts.size() >= 64) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "archive path component limit"});
        }
        parts.emplace_back(part);
        if (slash == std::u32string::npos) {
            break;
        }
        begin = slash + 1;
    }
    return parts;
}

// The manifest key of a path: its checked components, simple-case-folded, joined by '/', as
// UTF-8 (one-to-one, so keys collide exactly when the folded code points do). An all-ASCII path
// takes a byte-level route that applies components_of's checks in the same order with the same
// errors (ASCII is assigned, NFC, and folds exactly A-Z); anything else goes through
// components_of. tests/path_tests.cpp compares both routes.
std::expected<std::string, Error> folded_key(std::string_view path, const PathLimits &limits) {
    if (!std::ranges::all_of(path, [](char c) { return static_cast<unsigned char>(c) < 0x80; })) {
        auto parts = components_of(path, limits);
        if (!parts) {
            return std::unexpected(parts.error());
        }
        std::u32string key;
        for (const auto &component : *parts) {
            if (!key.empty()) {
                key += U'/';
            }
            for (const auto c : component) {
                key += unicode::simple_fold(c);
            }
        }
        return unicode::encode_utf8(key);
    }
    if (path.empty()) {
        return std::unexpected(unsafe("empty archive path"));
    }
    if (path.size() > limits.max_path_bytes || path.size() > 4096) {
        return std::unexpected(Error{ErrorCode::resource_limit, "archive path exceeds byte limit"});
    }
    for (const auto c : path) {
        if (static_cast<unsigned char>(c) < 32 || c == 127 ||
            std::string_view{"\\:<>\"|?*~"}.find(c) != std::string_view::npos) {
            return std::unexpected(unsafe("archive path contains a prohibited character"));
        }
    }
    std::string key;
    key.reserve(path.size());
    std::size_t begin = 0, count = 0;
    while (begin <= path.size()) {
        const auto slash = path.find('/', begin);
        const auto end = slash == std::string_view::npos ? path.size() : slash;
        const auto part = path.substr(begin, end - begin);
        // reserved_name only looks at the part before the first dot, without trailing spaces,
        // and only 3 to 7 characters can match: widen just that.
        auto base = part.substr(0, part.find('.'));
        while (!base.empty() && base.back() == ' ') {
            base.remove_suffix(1);
        }
        const bool reserved = base.size() >= 3 && base.size() <= 7 &&
                              reserved_name(std::u32string{base.begin(), base.end()});
        if (part.empty() || part == "." || part == ".." || part.back() == '.' ||
            part.back() == ' ' || reserved) {
            return std::unexpected(unsafe("archive path contains an unsafe component"));
        }
        if (part.size() > 255 || count >= limits.max_components || count >= 64) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "archive path component limit"});
        }
        ++count;
        if (!key.empty()) {
            key += '/';
        }
        for (const auto c : part) {
            key += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
        if (slash == std::string_view::npos) {
            break;
        }
        begin = slash + 1;
    }
    return key;
}
} // namespace

std::expected<std::vector<std::wstring>, Error> validate_archive_path(std::string_view path,
                                                                      const PathLimits &limits) {
    auto parts = components_of(path, limits);
    if (!parts) {
        return std::unexpected(parts.error());
    }
    std::vector<std::wstring> wide;
    wide.reserve(parts->size());
    for (const auto &part : *parts) {
        wide.push_back(to_wide(part));
    }
    return wide;
}

std::expected<void, Error> validate_manifest_paths(std::span<const PathEntry> entries,
                                                   const PathLimits &limits) {
    if (entries.size() > limits.max_entries) {
        return std::unexpected(Error{ErrorCode::resource_limit, "manifest entry limit"});
    }
    // Keyed by the simple case folding of every code point (ADR-0005), so that names differing
    // only in case collide on every platform; '/' folds to itself. Each path is checked on its
    // own first (profile, length, at most 64 components), so nothing below grows faster than the
    // paths' own bytes: the directories the paths imply are never materialised.
    struct Item {
        std::string key;
        std::string_view path;
        bool directory = false;
    };
    std::vector<Item> items;
    items.reserve(entries.size());
    std::size_t used = 0;
    const auto budget = limits.max_metadata_bytes;
    for (const auto &entry : entries) {
        if (used > budget || budget - used < 32 || entry.path.size() > budget - used - 32) {
            return std::unexpected(Error{ErrorCode::resource_limit, "manifest metadata limit"});
        }
        used += 32 + entry.path.size();
        auto key = folded_key(entry.path, limits);
        if (!key) {
            return std::unexpected(key.error());
        }
        items.push_back({std::move(*key), entry.path, entry.directory});
    }
    // In archive order ('/' below every other byte), a name is followed directly by everything
    // below it, and the names sharing an ancestor are contiguous. So comparing neighbours finds
    // every duplicate, every file used as a directory and every ancestor spelled two ways.
    std::ranges::sort(items,
                      [](const Item &a, const Item &b) { return archive_path_less(a.key, b.key); });
    // The two spellings that clash, named in the message. Both passed the profile, which forbids
    // '"', so quoting them is unambiguous. They are put in archive order themselves: equal keys
    // leave the sort free to place them either way, and the message must not depend on that.
    const auto clash = [](std::string_view what, std::string_view x, std::string_view y) {
        if (archive_path_less(y, x)) {
            std::swap(x, y);
        }
        return unsafe(std::string{what} + ": \"" + std::string{x} + "\" and \"" + std::string{y} +
                      "\"");
    };
    for (std::size_t i = 1; i < items.size(); ++i) {
        const auto &a = items[i - 1];
        const auto &b = items[i];
        if (a.key == b.key) {
            return std::unexpected(
                clash("duplicate or case-colliding archive path", a.path, b.path));
        }
        // The leading components the two share: whole components equal under folding, a's last
        // one included when a is an ancestor of b.
        const auto n = std::min(a.key.size(), b.key.size());
        std::size_t same = 0, shared = 0;
        while (same < n && a.key[same] == b.key[same]) {
            if (a.key[same] == '/') {
                ++shared;
            }
            ++same;
        }
        if (same == a.key.size() && same < b.key.size() && b.key[same] == '/') {
            if (!a.directory) {
                return std::unexpected(
                    clash("file is also used as an archive directory", a.path, b.path));
            }
            ++shared;
        }
        if (shared == 0) {
            continue;
        }
        // The same components in the original spelling: the folded key keeps every '/' where the
        // path has it, component for component, so the prefix ends at the same slash count.
        const auto prefix = [shared](std::string_view path) {
            std::size_t slashes = 0;
            for (std::size_t j = 0; j < path.size(); ++j) {
                if (path[j] == '/' && ++slashes == shared) {
                    return path.substr(0, j);
                }
            }
            return path;
        };
        // Named by the two spellings of the shared directory, the part that actually clashes.
        if (const auto pa = prefix(a.path), pb = prefix(b.path); pa != pb) {
            return std::unexpected(clash("duplicate or case-colliding archive path", pa, pb));
        }
    }
    return {};
}

namespace {
unsigned order_key(char value) noexcept {
    return value == '/' ? 0U : static_cast<unsigned>(static_cast<unsigned char>(value)) + 1U;
}
} // namespace

bool archive_path_less(std::string_view left, std::string_view right) noexcept {
    return std::ranges::lexicographical_compare(left, right, {}, order_key, order_key);
}
} // namespace seedarc::experimental
