// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// SHA-256 (FIPS 180-4) through the LZMA SDK's C code in third_party/7zip, which picks the
// processor's SHA instructions when there are any. Part of the internal codec boundary (ADR-0003).
// Format version 2 uses it for frames and for the content fingerprint (ADR-0030).

#include <array>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <span>

namespace seedarc::experimental::codec {
using Sha256Digest = std::array<std::byte, 32>;

// The digest of the parts one after another.
[[nodiscard]] Sha256Digest sha256(std::initializer_list<std::span<const std::byte>> parts) noexcept;

// The same piece by piece.
class Sha256Stream {
  public:
    Sha256Stream();
    Sha256Stream(Sha256Stream &&) noexcept;
    Sha256Stream &operator=(Sha256Stream &&) noexcept;
    ~Sha256Stream();
    void update(std::span<const std::byte> bytes) noexcept;
    // The digest so far; the next update() starts a new one.
    [[nodiscard]] Sha256Digest finish() noexcept;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace seedarc::experimental::codec
