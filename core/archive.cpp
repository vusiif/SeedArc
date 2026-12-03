// SPDX-License-Identifier: GPL-3.0-or-later
#include "seedarc/archive.hpp"

#include <array>

namespace seedarc::experimental {
namespace {
// CRC32C slice-by-8 tables (reflected polynomial 0x82f63b78). tables[0] is the classic
// byte table; tables[k][i] advances tables[k - 1][i] by one more zero byte, so eight input
// bytes fold into one step. Same values as the bitwise definition (DEV-046: ~22x faster).
constexpr auto crc32c_tables = [] {
    std::array<std::array<std::uint32_t, 256>, 8> tables{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t crc = i;
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1U) != 0 ? 0x82f63b78U : 0U);
        }
        tables[0][i] = crc;
    }
    for (std::size_t k = 1; k < tables.size(); ++k) {
        for (std::uint32_t i = 0; i < 256; ++i) {
            const auto previous = tables[k - 1][i];
            tables[k][i] = (previous >> 8) ^ tables[0][previous & 0xffU];
        }
    }
    return tables;
}();

std::uint32_t byte_at(std::span<const std::byte> bytes, std::size_t i) noexcept {
    return std::to_integer<std::uint32_t>(bytes[i]);
}
} // namespace

void Crc32c::update(std::span<const std::byte> bytes) noexcept {
    const auto &t = crc32c_tables;
    auto crc = state_;
    std::size_t i = 0;
    // Bytes are assembled explicitly in little-endian order: no unaligned loads, no host
    // byte-order dependence.
    for (; bytes.size() - i >= 8; i += 8) {
        const auto lo = crc ^ (byte_at(bytes, i) | byte_at(bytes, i + 1) << 8 |
                               byte_at(bytes, i + 2) << 16 | byte_at(bytes, i + 3) << 24);
        const auto hi = byte_at(bytes, i + 4) | byte_at(bytes, i + 5) << 8 |
                        byte_at(bytes, i + 6) << 16 | byte_at(bytes, i + 7) << 24;
        crc = t[7][lo & 0xffU] ^ t[6][(lo >> 8) & 0xffU] ^ t[5][(lo >> 16) & 0xffU] ^
              t[4][lo >> 24] ^ t[3][hi & 0xffU] ^ t[2][(hi >> 8) & 0xffU] ^
              t[1][(hi >> 16) & 0xffU] ^ t[0][hi >> 24];
    }
    for (; i < bytes.size(); ++i) {
        crc = (crc >> 8) ^ t[0][(crc ^ byte_at(bytes, i)) & 0xffU];
    }
    state_ = crc;
}

std::uint32_t crc32c(std::span<const std::byte> bytes) noexcept {
    Crc32c crc;
    crc.update(bytes);
    return crc.value();
}
} // namespace seedarc::experimental
