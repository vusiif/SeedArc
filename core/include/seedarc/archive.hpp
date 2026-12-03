// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace seedarc::experimental {
// Input enumeration limits (core/filesystem/input_tree). They were the M3 container's limits;
// the M3 container was removed on 2026-12-02 (docs/core-port-plan.md section 9.1) and these stay
// only for the input walker until the solid format's own limits replace them (port plan P2).
struct ArchiveLimits {
    std::uint64_t max_index_bytes = 16ULL * 1024 * 1024; // path metadata, see input_tree
    std::uint64_t max_entries = 100'000;
    std::uint64_t max_total_output = 8ULL * 1024 * 1024 * 1024;
};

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
} // namespace seedarc::experimental
