// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The cryptography of an encrypted archive (ADR-0034), all of it from libsodium: Argon2id, keyed
// BLAKE2b, ChaCha20-Poly1305 (RFC 8439) and the system's random numbers. Part of the internal codec
// boundary (ADR-0003): only crypto.cpp includes sodium.h.

#include "seedarc/error.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace seedarc::experimental::codec {
inline constexpr std::size_t key_bytes = 32;
inline constexpr std::size_t salt_bytes = 16;
inline constexpr std::size_t nonce_bytes = 12;
inline constexpr std::size_t seal_bytes = 16; // the authentication code behind sealed bytes
using KeyedHash = std::array<std::byte, 32>;

// A key in memory of its own: between guard pages, kept out of the swap file where the system
// allows it, overwritten when released.
class SecretKey {
  public:
    [[nodiscard]] static std::expected<SecretKey, Error> make();
    [[nodiscard]] std::expected<SecretKey, Error> copy() const;
    [[nodiscard]] std::span<std::byte, key_bytes> bytes() noexcept {
        return std::span<std::byte, key_bytes>{bytes_.get(), key_bytes};
    }
    [[nodiscard]] std::span<const std::byte, key_bytes> bytes() const noexcept {
        return std::span<const std::byte, key_bytes>{bytes_.get(), key_bytes};
    }

  private:
    struct Release {
        void operator()(std::byte *p) const noexcept;
    };
    explicit SecretKey(std::byte *p) : bytes_(p) {}
    std::unique_ptr<std::byte, Release> bytes_;
};

// Overwrites a copy of a password, the whole buffer, when the block that made it ends.
class WipeAtEnd {
  public:
    explicit WipeAtEnd(std::optional<std::string> &password) noexcept : password_(password) {}
    ~WipeAtEnd();
    WipeAtEnd(const WipeAtEnd &) = delete;
    WipeAtEnd &operator=(const WipeAtEnd &) = delete;

  private:
    std::optional<std::string> &password_;
};

// Argon2id version 1.3, one lane. resource_limit when there is not enough memory. The caller keeps
// the cost within its limits.
[[nodiscard]] std::expected<SecretKey, Error> argon2id(std::string_view password,
                                                       std::span<const std::byte, salt_bytes> salt,
                                                       std::uint32_t memory_kib,
                                                       std::uint32_t passes);
// BLAKE2b with a key, 32 bytes, over the parts one after another.
[[nodiscard]] KeyedHash keyed_hash(const SecretKey &key,
                                   std::initializer_list<std::span<const std::byte>> parts);
[[nodiscard]] std::expected<SecretKey, Error>
derive_key(const SecretKey &key, std::initializer_list<std::span<const std::byte>> parts);
// Takes the same time wherever the two differ.
[[nodiscard]] bool equal_secret(std::span<const std::byte, 32> a,
                                std::span<const std::byte, 32> b) noexcept;

// ChaCha20-Poly1305 without additional data. `sealed` has seal_bytes more than `plain`. One key and
// nonce must never seal two different things: the caller sees to that.
void seal(std::span<std::byte> sealed, std::span<const std::byte> plain,
          std::span<const std::byte, nonce_bytes> nonce, const SecretKey &key) noexcept;
// Whether the authentication code fits; if not, `plain` holds nothing of the contents.
[[nodiscard]] bool unseal(std::span<std::byte> plain, std::span<const std::byte> sealed,
                          std::span<const std::byte, nonce_bytes> nonce,
                          const SecretKey &key) noexcept;

// From the system, never from another source: libsodium ends the process when there are none.
[[nodiscard]] std::expected<void, Error> random_bytes(std::span<std::byte> to);
} // namespace seedarc::experimental::codec
