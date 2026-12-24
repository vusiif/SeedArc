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

struct Sha256Stream::State {
    CSha256 sha;
};
Sha256Stream::Sha256Stream() : state_(std::make_unique<State>()) { Sha256_Init(&state_->sha); }
Sha256Stream::Sha256Stream(Sha256Stream &&) noexcept = default;
Sha256Stream &Sha256Stream::operator=(Sha256Stream &&) noexcept = default;
Sha256Stream::~Sha256Stream() = default;
void Sha256Stream::update(std::span<const std::byte> bytes) noexcept {
    Sha256_Update(&state_->sha, reinterpret_cast<const Byte *>(bytes.data()), bytes.size());
}
Sha256Digest Sha256Stream::finish() noexcept {
    Sha256Digest digest{};
    Sha256_Final(&state_->sha, reinterpret_cast<Byte *>(digest.data()));
    Sha256_Init(&state_->sha);
    return digest;
}
} // namespace seedarc::experimental::codec
