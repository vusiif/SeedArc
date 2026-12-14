// SPDX-License-Identifier: GPL-3.0-or-later
#include "codec/x86_filter.hpp"

#include <lzma.h>

#include <cstring>
#include <string_view>

namespace seedarc::experimental::codec {
namespace {
std::uint32_t le(std::span<const std::byte> b, std::size_t at, std::size_t n) noexcept {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < n; ++i) {
        v |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b[at + i])) << (8 * i);
    }
    return v;
}

bool starts(std::span<const std::byte> b, std::string_view magic) noexcept {
    return b.size() >= magic.size() && std::memcmp(b.data(), magic.data(), magic.size()) == 0;
}

bool x86_machine_pe(std::uint32_t m) noexcept { return m == 0x8664 || m == 0x014c; }

bool x86_image(std::span<const std::byte> head) noexcept {
    if (starts(head, "MZ")) {
        if (head.size() < 0x40) {
            return false;
        }
        const auto off = le(head, 0x3c, 4);
        return off <= head.size() - 6 && std::memcmp(head.data() + off, "PE\0\0", 4) == 0 &&
               x86_machine_pe(le(head, off + 4, 2));
    }
    if (starts(head, "\x7f"
                     "ELF")) {
        if (head.size() < 20) {
            return false;
        }
        const auto type = le(head, 16, 2), machine = le(head, 18, 2);
        return (type == 2 || type == 3) && (machine == 62 || machine == 3);
    }
    return starts(head, "\xcf\xfa\xed\xfe") && head.size() >= 8 && le(head, 4, 4) == 0x01000007;
}
} // namespace

bool x86_filter_applies(std::span<const std::byte> file) noexcept {
    return file.size() > x86_head_bytes && x86_image(file.first(x86_head_bytes));
}

void x86_filter_encode(std::span<std::byte> file) noexcept {
    const auto body = file.subspan(x86_head_bytes);
    lzma_bcj_x86_encode(static_cast<std::uint32_t>(x86_head_bytes),
                        reinterpret_cast<std::uint8_t *>(body.data()), body.size());
}

void x86_filter_decode(std::span<std::byte> file) noexcept {
    const auto body = file.subspan(x86_head_bytes);
    lzma_bcj_x86_decode(static_cast<std::uint32_t>(x86_head_bytes),
                        reinterpret_cast<std::uint8_t *>(body.data()), body.size());
}
} // namespace seedarc::experimental::codec
