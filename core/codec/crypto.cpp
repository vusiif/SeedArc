// SPDX-License-Identifier: GPL-3.0-or-later
#include "codec/crypto.hpp"

#include <sodium.h>

#include <algorithm>
#include <string>

namespace seedarc::experimental::codec {
namespace {
static_assert(key_bytes == crypto_aead_chacha20poly1305_ietf_KEYBYTES);
static_assert(nonce_bytes == crypto_aead_chacha20poly1305_ietf_NPUBBYTES);
static_assert(seal_bytes == crypto_aead_chacha20poly1305_ietf_ABYTES);
static_assert(salt_bytes == crypto_pwhash_argon2id_SALTBYTES);

const unsigned char *in(const std::byte *p) { return reinterpret_cast<const unsigned char *>(p); }
unsigned char *out(std::byte *p) { return reinterpret_cast<unsigned char *>(p); }

// Also picks the fastest code for the processor; any number of times, from any thread.
std::expected<void, Error> start() {
    if (sodium_init() < 0) {
        return std::unexpected(
            Error{ErrorCode::unsupported_feature, "the encryption library cannot be started"});
    }
    return {};
}

void hash_into(std::span<std::byte, 32> to, const SecretKey &key,
               std::initializer_list<std::span<const std::byte>> parts) {
    crypto_generichash_state state;
    crypto_generichash_init(&state, in(key.bytes().data()), key_bytes, to.size());
    for (const auto part : parts) {
        crypto_generichash_update(&state, in(part.data()), part.size());
    }
    crypto_generichash_final(&state, out(to.data()), to.size());
    sodium_memzero(&state, sizeof(state));
}
} // namespace

void SecretKey::Release::operator()(std::byte *p) const noexcept { sodium_free(p); }

WipeAtEnd::~WipeAtEnd() {
    if (password_) {
        password_->resize(password_->capacity()); // what is behind its end too; allocates nothing
        sodium_memzero(password_->data(), password_->size());
        password_.reset();
    }
}

std::expected<SecretKey, Error> SecretKey::make() {
    if (auto r = start(); !r) {
        return std::unexpected(r.error());
    }
    auto *p = static_cast<std::byte *>(sodium_malloc(key_bytes));
    if (p == nullptr) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory for a key"});
    }
    return SecretKey{p};
}

std::expected<SecretKey, Error> SecretKey::copy() const {
    auto key = make();
    if (key) {
        std::ranges::copy(bytes(), key->bytes().begin());
    }
    return key;
}

std::expected<SecretKey, Error> argon2id(std::string_view password,
                                         std::span<const std::byte, salt_bytes> salt,
                                         std::uint32_t memory_kib, std::uint32_t passes) {
    auto key = SecretKey::make();
    if (!key) {
        return key;
    }
    if (crypto_pwhash_argon2id(
            out(key->bytes().data()), key_bytes, password.data(), password.size(), in(salt.data()),
            passes, std::size_t{memory_kib} * 1024, crypto_pwhash_argon2id_ALG_ARGON2ID13) != 0) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "not enough memory to turn the password into the key (" +
                                         std::to_string(memory_kib / 1024) + " MiB are needed)"});
    }
    return key;
}

KeyedHash keyed_hash(const SecretKey &key,
                     std::initializer_list<std::span<const std::byte>> parts) {
    KeyedHash digest{};
    hash_into(digest, key, parts);
    return digest;
}

std::expected<SecretKey, Error>
derive_key(const SecretKey &key, std::initializer_list<std::span<const std::byte>> parts) {
    auto derived = SecretKey::make();
    if (derived) {
        hash_into(derived->bytes(), key, parts);
    }
    return derived;
}

bool equal_secret(std::span<const std::byte, 32> a, std::span<const std::byte, 32> b) noexcept {
    return sodium_memcmp(a.data(), b.data(), a.size()) == 0;
}

void seal(std::span<std::byte> sealed, std::span<const std::byte> plain,
          std::span<const std::byte, nonce_bytes> nonce, const SecretKey &key) noexcept {
    crypto_aead_chacha20poly1305_ietf_encrypt(out(sealed.data()), nullptr, in(plain.data()),
                                              plain.size(), nullptr, 0, nullptr, in(nonce.data()),
                                              in(key.bytes().data()));
}

bool unseal(std::span<std::byte> plain, std::span<const std::byte> sealed,
            std::span<const std::byte, nonce_bytes> nonce, const SecretKey &key) noexcept {
    return sealed.size() == plain.size() + seal_bytes &&
           crypto_aead_chacha20poly1305_ietf_decrypt(out(plain.data()), nullptr, nullptr,
                                                     in(sealed.data()), sealed.size(), nullptr, 0,
                                                     in(nonce.data()), in(key.bytes().data())) == 0;
}

std::expected<void, Error> random_bytes(std::span<std::byte> to) {
    if (auto r = start(); !r) {
        return r;
    }
    randombytes_buf(to.data(), to.size());
    return {};
}
} // namespace seedarc::experimental::codec
