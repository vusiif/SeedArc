// SPDX-License-Identifier: GPL-3.0-or-later
// Names a zip, tar or old RAR does not mark as Unicode (ADR-0023 D5, FMT-001, FMT-004): decoding
// them in a legacy code page (the unicode.org tables of third_party/unicode-codepages) and guessing
// which one. The guess follows the scoring of the user's mojibake tool (lolicon-toolbox,
// CandidateScorer, GPL-3.0), rewritten without Qt; see name_encoding.cpp.
#pragma once

#include "seedarc/foreign_archive.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace seedarc::experimental::foreign {
// `bytes` in `encoding` (not automatic), as UTF-8; nullopt when a byte or pair has no character in
// it (no replacement, no best fit). A NUL byte never decodes.
[[nodiscard]] std::optional<std::string> decode_name(ForeignNameEncoding encoding,
                                                     std::string_view bytes);
// The same, with U+FFFD for each byte that does not decode (for showing the name).
[[nodiscard]] std::string decode_name_lossy(ForeignNameEncoding encoding, std::string_view bytes);

// A stored name as an entry path in `encoding`; U+FFFD where it does not decode, which extraction
// refuses. '\' counts as a separator and a directory's trailing '/' goes.
[[nodiscard]] std::string legacy_path(ForeignNameEncoding encoding, std::string_view bytes);

// The encoding of `names` (as stored): utf8 when every name is valid UTF-8, otherwise the legacy
// code page whose decoding fails for the fewest names and, among those, reads most like ordinary
// text; ties go to gbk, big5, shift_jis, euc_kr in that order. cp437 only when every name reads as
// western words in it and the CJK reading fails or gives nothing but lone characters.
// Deterministic: the same names give the same answer on every platform.
[[nodiscard]] ForeignNameEncoding guess_name_encoding(std::span<const std::string> names);
} // namespace seedarc::experimental::foreign
