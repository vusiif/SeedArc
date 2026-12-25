// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The pieces of an encrypted archive (layout: encryption.hpp), each read by itself: for opening one
// (encryption.cpp) and for finding what is left of a damaged one (encrypted_salvage.cpp). None of
// these functions looks at where a piece lies: every piece says its own offset, and the caller
// compares. Internal to libseedarc.

#include "codec/crypto.hpp"
#include "seedarc/error.hpp"
#include "solid/encryption.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace seedarc::experimental::solid::sealed {
using Tag = std::array<char, 8>;
inline constexpr Tag parameters_tag{'S', 'A', 'R', 'C', 'E', 'N', 'C', '2'};
inline constexpr Tag segment_tag{'S', 'A', 'R', 'C', 'S', 'E', 'G', '2'};
inline constexpr Tag end_tag{'S', 'A', 'R', 'C', 'E', 'N', 'D', 'E'};
inline constexpr std::size_t end_tag_at = end_mark_bytes - end_tag.size();
inline constexpr std::uint64_t pad_field = 8;
inline constexpr std::uint64_t first_segment = header_bytes + key_parameters_bytes;
inline constexpr std::uint64_t stride = sealed_block + codec::seal_bytes; // of a whole block

[[nodiscard]] bool has_tag(std::span<const std::byte> bytes, const Tag &tag) noexcept;
constexpr std::uint64_t blocks_of(std::uint64_t sealed) { return (sealed - 1) / sealed_block + 1; }
constexpr std::uint64_t sealed_bytes(std::uint64_t sealed) {
    return sealed + blocks_of(sealed) * codec::seal_bytes;
}
[[nodiscard]] std::array<std::byte, codec::nonce_bytes> nonce(std::uint64_t block, bool last);

// key_parameters_bytes bytes; checksum, tag, methods and limits.
[[nodiscard]] std::expected<KeyCost, Error> read_parameters(std::span<const std::byte> bytes);
// The master key when `password` is the one; else invalid_argument with wrong_password.
[[nodiscard]] std::expected<codec::SecretKey, Error>
master_key(std::span<const std::byte, key_parameters_bytes> parameters, const KeyCost &cost,
           std::string_view password);
[[nodiscard]] std::expected<codec::SecretKey, Error>
segment_key(const codec::SecretKey &master, std::span<const std::byte> head,
            std::span<const std::byte, segment_random_bytes> random_before);

// segment_head_bytes bytes. head_at is where it says it lies; `sealed` and what follows from it are
// not known yet.
[[nodiscard]] std::expected<EncryptedArchive::Segment, Error>
read_segment_head(std::span<const std::byte> bytes);

struct EndMark {
    std::uint64_t own = 0; // where it says it lies
    std::uint64_t head_at = 0;
    std::uint64_t sealed = 0;
    bool recovery = false;
};
// end_mark_bytes bytes.
[[nodiscard]] std::expected<EndMark, Error> read_end_mark(std::span<const std::byte> bytes);

// How many zeros the last pad_field bytes of what is sealed say; nullopt when padding never gives
// that.
[[nodiscard]] std::optional<std::uint64_t> padding_in(std::uint64_t sealed, bool padded,
                                                      std::span<const std::byte, pad_field> field);
} // namespace seedarc::experimental::solid::sealed
