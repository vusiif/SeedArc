// SPDX-License-Identifier: GPL-3.0-or-later
#include "codec/sha256.hpp"

#include <Sha256.h>

namespace seedarc::experimental::codec {
Sha256Digest sha256(std::initializer_list<std::span<const std::byte>> parts) noexcept {
    // Sha256Prepare, which picks the implementation, has run before main():
    // third_party/7zip/CPP/Common/Sha256Prepare.cpp, linked whole (core/CMakeLists.txt).
    CSha256 state;
    Sha256_Init(&state);
    for (const auto part : parts) {
        Sha256_Update(&state, reinterpret_cast<const Byte *>(part.data()), part.size());
    }
    Sha256Digest digest{};
    Sha256_Final(&state, reinterpret_cast<Byte *>(digest.data()));
    return digest;
}
} // namespace seedarc::experimental::codec
