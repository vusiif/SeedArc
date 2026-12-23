// SPDX-License-Identifier: GPL-3.0-or-later
// See name_encoding.hpp.
//
// The guess scores each candidate decoding the way the user's mojibake tool does (lolicon-toolbox,
// tools/encoding/mojibake/CandidateScorer.cpp at 3e49340, GPL-3.0, same author): count the
// evidence of a wrong reading (private-use and control characters, CJK characters outside the
// common first levels of GB2312, Big5, JIS X 0208 and KS X 1001, halfwidth katakana and
// compatibility jamo, kana read from a Chinese code page, hanja from EUC-KR, Han-space-Han), turn
// it into a 0..100 index relative to the length, and break near ties with a small prior that puts
// Simplified Chinese first. Only the rules that apply to legacy CJK names are kept: the tool's
// Latin-1 / Windows-1252 and repair-path rules have no counterpart here. The common sets are built
// from the same tables the decoding uses, as the tool builds them from its codecs.
#include "foreign/name_encoding.hpp"
#include "filesystem/unicode_profile.hpp"

#include "codepages.inc"

#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <memory>
#include <utility>

namespace seedarc::experimental::foreign {
namespace {
struct Table {
    const std::uint16_t *single; // 256
    // (lead - lead_first) * trails + (trail - trail_first); nullptr: no two-byte characters
    const std::uint16_t *pairs;
};

// Code page 437, the original IBM PC set that western DOS and early Windows zip programs used:
// ASCII below 0x80, these 128 characters above it. Every byte has a character.
constexpr std::array<std::uint16_t, 128> cp437_high{
    // clang-format off
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
    // clang-format on
};
constexpr auto cp437_single = [] {
    std::array<std::uint16_t, 256> t{};
    for (unsigned b = 0; b < 256; ++b) {
        t[b] = b < 0x80 ? static_cast<std::uint16_t>(b) : cp437_high[b - 0x80];
    }
    return t;
}();

constexpr unsigned trails = codepages::trail_last - codepages::trail_first + 1;

std::optional<Table> table_of(ForeignNameEncoding e) {
    switch (e) {
    case ForeignNameEncoding::gbk:
        return Table{codepages::cp936_single, codepages::cp936_double};
    case ForeignNameEncoding::big5:
        return Table{codepages::cp950_single, codepages::cp950_double};
    case ForeignNameEncoding::shift_jis:
        return Table{codepages::cp932_single, codepages::cp932_double};
    case ForeignNameEncoding::euc_kr:
        return Table{codepages::cp949_single, codepages::cp949_double};
    case ForeignNameEncoding::cp437:
        return Table{cp437_single.data(), nullptr};
    default:
        return std::nullopt;
    }
}

// The character of the byte or pair at `i` and its length; nullopt when it does not decode.
std::optional<std::pair<char32_t, std::size_t>> char_at(const Table &t, std::string_view bytes,
                                                        std::size_t i) {
    const auto b = static_cast<unsigned char>(bytes[i]);
    const auto c = t.single[b];
    if (b == 0 || c == codepages::no_char) {
        return std::nullopt;
    }
    if (c != codepages::lead_byte) {
        return std::pair{static_cast<char32_t>(c), std::size_t{1}};
    }
    if (i + 1 == bytes.size()) {
        return std::nullopt;
    }
    const auto trail = static_cast<unsigned char>(bytes[i + 1]);
    if (trail < codepages::trail_first || trail > codepages::trail_last) {
        return std::nullopt;
    }
    const auto pair =
        t.pairs[(b - codepages::lead_first) * trails + (trail - codepages::trail_first)];
    if (pair == codepages::no_char) {
        return std::nullopt;
    }
    return std::pair{static_cast<char32_t>(pair), std::size_t{2}};
}

// Strict, or (lossy) with U+FFFD for each byte that does not start a character.
std::optional<std::u32string> decode_table(const Table &t, std::string_view bytes, bool lossy) {
    std::u32string out;
    out.reserve(bytes.size());
    for (std::size_t i = 0; i < bytes.size();) {
        const auto c = char_at(t, bytes, i);
        if (!c) {
            if (!lossy) {
                return std::nullopt;
            }
            out += U'\uFFFD';
            ++i;
            continue;
        }
        out += c->first;
        i += c->second;
    }
    return out;
}

// UTF-8, lossy: U+FFFD for each byte that does not start a valid sequence.
std::u32string decode_utf8_lossy(std::string_view bytes) {
    std::u32string out;
    for (std::size_t i = 0; i < bytes.size();) {
        const auto b = static_cast<unsigned char>(bytes[i]);
        const std::size_t n = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
        if (b != 0 && i + n <= bytes.size()) {
            if (const auto d = internal::unicode::decode_utf8(bytes.substr(i, n));
                d && d->size() == 1) {
                out += d->front();
                i += n;
                continue;
            }
        }
        out += U'\uFFFD';
        ++i;
    }
    return out;
}

std::optional<std::u32string> decode32(ForeignNameEncoding e, std::string_view bytes) {
    if (e == ForeignNameEncoding::utf8) {
        auto d = internal::unicode::decode_utf8(bytes);
        if (d && std::ranges::find(*d, U'\0') != d->end()) {
            return std::nullopt;
        }
        return d;
    }
    const auto t = table_of(e);
    return t ? decode_table(*t, bytes, false) : std::nullopt;
}

// ---- scoring ----

using Common = std::bitset<0x10000>;

// The characters of the first levels: GB2312 level 1 (3755 hanzi), Big5 level 1 (5401 hanzi),
// JIS X 0208 level 1 (2965 kanji) and the 2350 KS X 1001 hangul syllables, as the tool picks them.
Common build_common() {
    Common set;
    const auto add = [&set](const Table &t, unsigned lead_from, unsigned lead_to, auto trail_ok,
                            auto pair_ok) {
        for (auto lead = lead_from; lead <= lead_to; ++lead) {
            for (auto trail = codepages::trail_first; trail <= codepages::trail_last; ++trail) {
                if (!trail_ok(trail) || !pair_ok(lead, trail)) {
                    continue;
                }
                const auto c = t.pairs[(lead - codepages::lead_first) * trails +
                                       (trail - codepages::trail_first)];
                if (c != codepages::no_char && c >= 0x80) {
                    set.set(c);
                }
            }
        }
    };
    const auto any = [](unsigned, unsigned) { return true; };
    const auto high = [](unsigned t) { return t >= 0xA1 && t <= 0xFE; };
    add(*table_of(ForeignNameEncoding::gbk), 0xB0, 0xD7, high,
        [](unsigned lead, unsigned trail) { return lead < 0xD7 || trail <= 0xF9; });
    add(
        *table_of(ForeignNameEncoding::big5), 0xA4, 0xC6,
        [](unsigned t) { return (t >= 0x40 && t <= 0x7E) || (t >= 0xA1 && t <= 0xFE); },
        [](unsigned lead, unsigned trail) { return lead < 0xC6 || trail <= 0x7E; });
    add(
        *table_of(ForeignNameEncoding::shift_jis), 0x88, 0x98,
        [](unsigned t) { return (t >= 0x40 && t <= 0x7E) || (t >= 0x80 && t <= 0xFC); },
        [](unsigned lead, unsigned trail) {
            return (lead > 0x88 || trail >= 0x9F) && (lead < 0x98 || trail <= 0x72);
        });
    add(*table_of(ForeignNameEncoding::euc_kr), 0xB0, 0xC8, high, any);
    return set;
}

const Common &common() {
    static const auto set = std::make_unique<Common>(build_common()); // thread-safe once
    return *set;
}

bool is_han(char32_t u) {
    return (u >= 0x3400 && u <= 0x4DBF) || (u >= 0x4E00 && u <= 0x9FFF) ||
           (u >= 0xF900 && u <= 0xFAFF) || (u >= 0x20000 && u <= 0x3134F);
}
bool is_kana(char32_t u) { return u >= 0x3041 && u <= 0x30FF; }

// CandidateScorer::anomalies (without its Latin-1 patterns) plus scriptPenalty, in halves.
unsigned bad_halves(const std::u32string &text, ForeignNameEncoding codec) {
    const auto &set = common();
    unsigned bad = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto u = text[i];
        if (u >= 0xE000 && u <= 0xF8FF) {
            bad += 2;
        } else if (u < 0x20 || (u >= 0x7F && u < 0xA0)) {
            bad += 6;
        } else if ((u >= 0xFF61 && u <= 0xFF9F) || (u >= 0x3131 && u <= 0x318E)) {
            bad += 2; // halfwidth katakana, compatibility jamo: codec debris in modern text
        } else if ((is_han(u) || (u >= 0xAC00 && u <= 0xD7A3)) && (u > 0xFFFF || !set.test(u))) {
            bad += 2; // rare CJK
        }
        if ((codec == ForeignNameEncoding::gbk || codec == ForeignNameEncoding::big5) &&
            is_kana(u)) {
            bad += 1;
        } else if (codec == ForeignNameEncoding::euc_kr && is_han(u)) {
            bad += 1;
        }
        if (i + 2 < text.size() && is_han(u) && text[i + 1] == U' ' && is_han(text[i + 2])) {
            bad += 1;
        }
    }
    return bad;
}

// CandidateScorer::legacyPrior, in hundredths.
unsigned prior(ForeignNameEncoding codec) {
    switch (codec) {
    case ForeignNameEncoding::gbk:
        return 0;
    case ForeignNameEncoding::big5:
        return 30;
    case ForeignNameEncoding::shift_jis:
        return 40;
    default:
        return 50;
    }
}

// ---- code page 437 ----
//
// It gives every byte a character, so it can never fail and the scoring above cannot weigh it
// against the CJK code pages. It is chosen only when the names look like western words: see
// western_words and only_lone_characters.

bool ascii_lower(unsigned char b) { return b >= 'a' && b <= 'z'; }
bool ascii_upper(unsigned char b) { return b >= 'A' && b <= 'Z'; }
// The accented capitals of code page 437: C-cedilla, A-umlaut, A-ring, E-acute, AE, O-umlaut,
// U-umlaut, N-tilde.
bool accented_upper(unsigned char b) {
    return b == 0x80 || b == 0x8E || b == 0x8F || b == 0x90 || b == 0x92 || b == 0x99 ||
           b == 0x9A || b == 0xA5;
}
// Its other accented letters, and sharp s.
bool accented_lower(unsigned char b) {
    return !accented_upper(b) &&
           ((b >= 0x81 && b <= 0x98) || (b >= 0xA0 && b <= 0xA4) || b == 0xE1);
}

// Whether a word of ASCII and accented letters, at least one of them accented, is spelled like a
// western one. The rules are chosen to turn down CJK characters misread in code page 437 (one
// byte or both as accented letters, the second one often as an ASCII letter):
//  - at least three letters, or the accented letter on its own;
//  - all small, all capitals, or a capital and then small letters;
//  - two accented letters in a row only as e-acute twice or before a sharp s;
//  - n-tilde only before a vowel (0xA4 begins the commonest Big5 characters).
bool western_word(std::string_view word) {
    const auto at = [word](std::size_t i) { return static_cast<unsigned char>(word[i]); };
    if (word.size() == 2) {
        return false;
    }
    std::size_t capitals = 0;
    for (std::size_t i = 0; i < word.size(); ++i) {
        const auto b = at(i);
        capitals += ascii_upper(b) || accented_upper(b) ? 1 : 0;
        const bool last = i + 1 == word.size();
        if (b >= 0x80 && !last && at(i + 1) >= 0x80 && at(i + 1) != 0xE1 &&
            !(b == 0x82 && at(i + 1) == 0x82)) {
            return false;
        }
        if ((b == 0xA4 || b == 0xA5) &&
            (last || std::string_view{"aeiouAEIOU"}.find(word[i + 1]) == std::string_view::npos)) {
            return false;
        }
    }
    return capitals == 0 || capitals == word.size() ||
           (capitals == 1 && (ascii_upper(at(0)) || accented_upper(at(0))));
}

// Whether every byte above 0x7F belongs to such a word.
bool western_words(std::string_view name) {
    const auto at = [name](std::size_t i) { return static_cast<unsigned char>(name[i]); };
    for (std::size_t begin = 0; begin < name.size();) {
        std::size_t end = begin;
        bool accented = false;
        for (; end < name.size(); ++end) {
            const bool accent = accented_upper(at(end)) || accented_lower(at(end));
            if (!accent && !ascii_upper(at(end)) && !ascii_lower(at(end))) {
                break;
            }
            accented = accented || accent;
        }
        if (end < name.size() && at(end) >= 0x80) {
            return false; // a line, a Greek letter, a symbol
        }
        if (accented) {
            // After an accented letter, a sign that can be the second byte of a pair ('\\', '['):
            // more likely that. '_' is common after a word, so it counts only after a lone letter.
            const bool pair_like = end < name.size() && at(end) >= 0x40 && at(end - 1) >= 0x80 &&
                                   (at(end) != '_' || end - begin == 1);
            if (pair_like || !western_word(name.substr(begin, end - begin))) {
                return false;
            }
        }
        begin = std::max(end, begin + 1);
    }
    return true;
}

// Whether no name, read in `codec`, has two characters beyond ASCII next to each other: real CJK
// names nearly always do, an accented letter misread together with its neighbour does not.
bool only_lone_characters(std::span<const std::string> names, ForeignNameEncoding codec) {
    return std::ranges::none_of(names, [codec](const std::string &n) {
        const auto d = decode32(codec, n);
        return d && std::ranges::adjacent_find(*d, [](char32_t a, char32_t b) {
                        return a >= 0x80 && b >= 0x80;
                    }) != d->end();
    });
}
} // namespace

std::optional<std::string> decode_name(ForeignNameEncoding encoding, std::string_view bytes) {
    auto d = decode32(encoding, bytes);
    if (!d) {
        return std::nullopt;
    }
    return internal::unicode::encode_utf8(*d);
}

std::string decode_name_lossy(ForeignNameEncoding encoding, std::string_view bytes) {
    if (const auto t = table_of(encoding)) {
        return internal::unicode::encode_utf8(*decode_table(*t, bytes, true));
    }
    return internal::unicode::encode_utf8(decode_utf8_lossy(bytes));
}

std::string legacy_path(ForeignNameEncoding encoding, std::string_view bytes) {
    auto path = decode_name(encoding, bytes).value_or(std::string{});
    if (path.empty()) {
        path = decode_name_lossy(encoding, bytes);
    }
    std::ranges::replace(path, '\\', '/');
    while (path.size() > 1 && path.back() == '/') {
        path.pop_back();
    }
    return path;
}

ForeignNameEncoding guess_name_encoding(std::span<const std::string> names) {
    if (std::ranges::all_of(names, [](const std::string &n) {
            return decode32(ForeignNameEncoding::utf8, n).has_value();
        })) {
        return ForeignNameEncoding::utf8;
    }
    constexpr std::array candidates{ForeignNameEncoding::gbk, ForeignNameEncoding::big5,
                                    ForeignNameEncoding::shift_jis, ForeignNameEncoding::euc_kr};
    auto best = candidates.front();
    std::size_t best_failed = SIZE_MAX;
    double best_value = -1e300;
    for (const auto codec : candidates) {
        std::size_t failed = 0;
        std::uint64_t halves = 0;
        std::uint64_t length = 0;
        for (const auto &n : names) {
            const auto d = decode32(codec, n);
            if (!d) {
                ++failed;
                continue;
            }
            halves += bad_halves(*d, codec);
            length += d->size();
        }
        // CandidateScorer::score: 100 / (1 + 4 bad / max(8, length)), less 6 for a legacy
        // decoding and the prior. Exact in binary floating point for the same inputs everywhere.
        const auto bad = static_cast<double>(halves) / 2.0;
        const auto len = static_cast<double>(std::max<std::uint64_t>(8, length));
        const double value =
            100.0 / (1.0 + 4.0 * bad / len) - 6.0 - static_cast<double>(prior(codec)) / 100.0;
        if (failed < best_failed || (failed == best_failed && value > best_value)) {
            best = codec;
            best_failed = failed;
            best_value = value;
        }
    }
    if ((best_failed != 0 || only_lone_characters(names, best)) &&
        std::ranges::all_of(names, western_words)) {
        return ForeignNameEncoding::cp437;
    }
    return best;
}
} // namespace seedarc::experimental::foreign
