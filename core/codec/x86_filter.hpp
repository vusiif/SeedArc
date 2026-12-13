// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// ADR-0019 (seed mapping revision 5): the per-file x86 BCJ filter of a recipe with the x86 field.
// Part of the codec boundary (ADR-0003): the liblzma calls stay here. Every part of this rule is
// permanent semantics of revision 5; changing any of it is a new mapping revision.
//
// A whole file (not split over frames) is filtered when it is larger than x86_head_bytes and its
// first x86_head_bytes bytes classify as an x86 executable image:
//   * PE: "MZ", the u32 at 0x3c points to "PE\0\0" with its 2-byte machine field inside the head,
//     machine 0x8664 (x86-64) or 0x014c (i386);
//   * ELF: "\x7fELF", e_type (u16 at 16) 2 or 3 (executable, shared object), e_machine (u16 at 18)
//     62 (x86-64) or 3 (i386);
//   * Mach-O: 0xfeedfacf little-endian (thin 64-bit), cputype (u32 at 4) 0x01000007 (x86-64).
// The head stays as it is; bytes [x86_head_bytes, size) go through liblzma 5.8.4's
// lzma_bcj_x86_encode with start offset x86_head_bytes (at most 4 bytes at the end stay
// unfiltered, as that function leaves them). The decoder sees the same head before it inverts,
// so it decides the same way. The filter never changes a file's size.

#include <cstddef>
#include <cstdint>
#include <span>

namespace seedarc::experimental::codec {
inline constexpr std::size_t x86_head_bytes = 4096;

// Whether the rule applies to a whole file with these bytes (only its head is read).
[[nodiscard]] bool x86_filter_applies(std::span<const std::byte> file) noexcept;
// In place; the file must be one x86_filter_applies accepts.
void x86_filter_encode(std::span<std::byte> file) noexcept;
void x86_filter_decode(std::span<std::byte> file) noexcept;
} // namespace seedarc::experimental::codec
