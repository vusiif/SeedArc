// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace seedarc::experimental {
// Incremental CRC32C (Castagnoli, reflected polynomial 0x82f63b78) for data that is produced or
// read in pieces.
class Crc32c {
  public:
    void update(std::span<const std::byte> bytes) noexcept;
    [[nodiscard]] std::uint32_t value() const noexcept { return ~state_; }

  private:
    std::uint32_t state_ = 0xffffffffU;
};

[[nodiscard]] std::uint32_t crc32c(std::span<const std::byte> bytes) noexcept;
// The CRC32C of A followed by B from crc32c(A), crc32c(B) and the length of B.
[[nodiscard]] std::uint32_t crc32c_combine(std::uint32_t first, std::uint32_t second,
                                           std::uint64_t second_length) noexcept;
} // namespace seedarc::experimental
