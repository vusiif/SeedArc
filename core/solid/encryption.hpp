// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Encryption of a version 2 archive (ADR-0034). EXPERIMENTAL like the version itself. The archive
// is made as without encryption (and without recovery data): the plain archive. Around it lies:
//
//   header (32) | key parameters (96) | addition 0 | addition 1 | ...
//   addition    segment head (64) | sealed blocks | copy (160) | end mark (44)
//
//   header      as container_v2.hpp, flags also bit 2: encrypted
//   key param.  "SARCENC2" | key derivation (2): 1 | cipher (2): 1 | block (4): 65536 | Argon2id:
//               KiB of memory, passes, lanes (4 each) | 0 (4) | salt (16) | check value (32) |
//               0 (12) | CRC32C of the 92 bytes before
//   segment     "SARCSEG2" | its own offset (8) | which addition (4) | recovery setting: kind (1) |
//   head        padding: 0 or 1 (1) | recovery setting: value (2), volume size (8) | random R (24)
//   |
//               0 (4) | CRC32C of the 60 bytes before
//   copy        the key parameters and the segment head once more
//   end mark    its own offset (8) | the segment head's (8) | length of what is sealed (8) | flags
//               (4; bit 0: experimental, bit 1: recovery data) | 0 (4) | CRC32C of the 32 bytes
//               before | "SARCENDE"
//
// Recovery data (recovery.hpp) lies between the copy and the end mark. It protects what is sealed,
// from the addition's start (addition 0: the archive's) to the end of the copy, and its tables hold
// the end mark, so that repairing needs no password. The setting is only in the segment head; the
// plain archive has none.
//
//   master      Argon2id(password, salt)
//   check       B(master, "SARCCHK2" | header | the first 48 bytes of the key parameters)
//   K(i)        B(master, "SARCKEY2" | the first 60 bytes of segment head i | R(i - 1)), where
//               R(-1) is 24 zeros and B is keyed BLAKE2b with 32 bytes of output
//   sealed      the plain archive's bytes of addition i (0: with its header) | Z zeros | Z (8), in
//               blocks of 64 KiB, the last one shorter but never empty: ChaCha20-Poly1305 with K(i)
//               and the nonce block number (8) | 1 for the last block, else 0 (4)
//
// Z is 0 without padding; with it the sealed length is padded_length(). Integers are little-endian.
// Volumes hold these bytes as they hold any archive's.
// Internal to libseedarc.

#include "codec/crypto.hpp"
#include "codec/sha256.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/recovery.hpp"
#include "solid/volumes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::experimental::solid {
inline constexpr std::size_t key_parameters_bytes = 96;
inline constexpr std::size_t segment_head_bytes = 64;
inline constexpr std::size_t segment_copy_bytes = key_parameters_bytes + segment_head_bytes;
inline constexpr std::size_t end_mark_bytes = 44;
inline constexpr std::uint32_t sealed_block = 65536;
inline constexpr std::size_t segment_random_bytes = 24;

// What one guess of the password costs. Readers take nothing outside these limits.
struct KeyCost {
    std::uint32_t memory_kib = 256 * 1024;
    std::uint32_t passes = 3;
};
inline constexpr std::uint32_t min_key_memory_kib = 8 * 1024;
inline constexpr std::uint32_t max_key_memory_kib = 1024 * 1024;
inline constexpr std::uint32_t max_key_passes = 10;

// Where salts and the R of every addition come from: the system, except in tests.
using RandomBytes = std::function<std::expected<void, Error>(std::span<std::byte>)>;

// The length `length` bytes are padded to: 64 KiB, above that Padmé's (at most 3.1% more).
[[nodiscard]] std::uint64_t padded_length(std::uint64_t length) noexcept;
[[nodiscard]] std::expected<void, Error> check_password_length(std::string_view password);

// Writes an encrypted archive front to back. Nothing it has sealed is ever sealed again: every
// addition has a new R and so a new key, every block its own number, also after an error.
class Encryptor {
  public:
    using Append = std::function<std::expected<void, Error>(std::span<const std::byte>)>;
    // Writes the header and the key parameters.
    [[nodiscard]] static std::expected<Encryptor, Error>
    make(Append out, std::string_view password, const KeyCost &cost, RandomBytes random);
    [[nodiscard]] std::expected<void, Error> begin_addition(bool padded,
                                                            const RecoverySetting &recovery = {});
    // The plain archive's bytes of the addition, in any pieces.
    [[nodiscard]] std::expected<void, Error> append(std::span<const std::byte> bytes);
    // `before_mark` is called between everything else and the end mark, and must write the recovery
    // data there itself, past this object. An archive whose last end mark is there counts as whole
    // without the password, so where the bytes go straight to a finished archive they must be on
    // the disk before the mark is.
    struct OuterEnd {
        std::optional<RecoveryLayout> recovery;
        std::array<std::byte, end_mark_bytes> mark{};
    };
    using BeforeMark = std::function<std::expected<void, Error>(const OuterEnd &)>;
    [[nodiscard]] std::expected<void, Error> end_addition(const BeforeMark &before_mark = {});
    // The key parameters and the head of the addition begun last.
    [[nodiscard]] std::vector<std::byte> copy_of_head() const;

  private:
    friend class EncryptedArchive; // continue_with()
    Encryptor(Append out, RandomBytes random, codec::SecretKey master)
        : out_(std::move(out)), random_(std::move(random)), master_(std::move(master)) {}
    [[nodiscard]] std::expected<void, Error> put_out(std::span<const std::byte> bytes);
    [[nodiscard]] std::expected<void, Error> seal_block(bool last);

    Append out_;
    RandomBytes random_;
    codec::SecretKey master_;
    std::vector<std::byte> parameters_;
    std::uint64_t written_ = 0; // of the encrypted archive
    std::uint32_t additions_ = 0;
    std::array<std::byte, segment_random_bytes> last_random_{};
    // The addition being written.
    std::optional<codec::SecretKey> key_;
    std::vector<std::byte> head_;
    std::uint64_t head_at_ = 0;
    bool padded_ = false;
    RecoverySetting recovery_;
    std::uint64_t length_ = 0; // given to append()
    std::uint64_t next_block_ = 0;
    std::vector<std::byte> block_; // not sealed yet
    std::vector<std::byte> sealed_;
};

// The SHA-256 of a segment head: what an append marker and AppendUndo hold of an encrypted archive
// instead of the content fingerprint, which would tell something about the contents.
[[nodiscard]] codec::Sha256Digest head_digest(std::span<const std::byte> head) noexcept;

// Reads an encrypted archive as the plain one it holds.
class EncryptedArchive {
  public:
    struct Segment {
        std::uint64_t head_at = 0; // in the encrypted archive
        std::uint32_t number = 0;
        std::uint64_t sealed = 0; // length of what is sealed, padding included
        RecoverySetting recovery;
        std::uint64_t recovery_bytes = 0;
        bool padded = false;
        std::array<std::byte, segment_random_bytes> random{};
        std::array<std::byte, segment_head_bytes> head{};
        std::uint64_t start = 0;  // in the plain archive; after unlock()
        std::uint64_t length = 0; // there
        // Where the addition ends in the encrypted archive.
        [[nodiscard]] std::uint64_t end() const noexcept;
        // Of its recovery data; the setting must not be `none`.
        [[nodiscard]] std::expected<RecoveryLayout, Error> layout() const;
    };
    // Every check that needs no password. `read` reads the encrypted archive of `size` bytes.
    [[nodiscard]] static std::expected<EncryptedArchive, Error> open(ReadAt read,
                                                                     std::uint64_t size);
    // invalid_argument with wrong_password when it is not the one. Until this has succeeded
    // nothing may be called that says it needs none, but segments().
    [[nodiscard]] std::expected<void, Error> unlock(std::string_view password);

    [[nodiscard]] std::span<const Segment> segments() const noexcept { return segments_; }
    // For its volumes. This and check_recovery() need no password.
    [[nodiscard]] ArchiveOutline outline() const;
    // The recovery data against what it protects, block by block.
    [[nodiscard]] std::expected<void, Error> check_recovery(const std::stop_token &stop) const;
    [[nodiscard]] std::uint64_t size() const noexcept { return size_; } // of the plain archive
    // Bytes of the plain archive; only blocks whose authentication code fits are ever returned.
    [[nodiscard]] std::expected<std::vector<std::byte>, Error> read(std::uint64_t offset,
                                                                    std::uint64_t size);
    // That the plain archive has one addition for every segment, exactly as long.
    [[nodiscard]] std::expected<void, Error> check(const Index &index) const;
    // Writes further additions behind this archive, whose bytes `out` continues. Each has a new R,
    // so also what follows an addition that failed or was taken back has a key of its own.
    [[nodiscard]] std::expected<Encryptor, Error> continue_with(Encryptor::Append out,
                                                                RandomBytes random) const;
    [[nodiscard]] const KeyCost &cost() const noexcept { return cost_; }
    // That padding is nothing but zeros.
    [[nodiscard]] std::expected<void, Error> check_padding(const std::stop_token &stop);

  private:
    [[nodiscard]] std::expected<void, Error> use_key(std::size_t s);
    // From `offset` of what is sealed in segment s.
    [[nodiscard]] std::expected<void, Error> read_sealed(std::size_t s, std::uint64_t offset,
                                                         std::span<std::byte> to);

    ReadAt read_;
    KeyCost cost_;
    std::array<std::byte, key_parameters_bytes> parameters_{};
    std::vector<Segment> segments_;
    std::uint64_t file_bytes_ = 0;
    std::uint64_t size_ = 0;
    std::optional<codec::SecretKey> master_;
    std::optional<codec::SecretKey> key_; // of segment key_of_
    std::size_t key_of_ = 0;
    // The last block of which only a part was wanted: small records lie side by side.
    std::vector<std::byte> block_;
    std::size_t block_segment_ = 0;
    std::uint64_t block_number_ = 0;
};

// An archive opened for reading, encrypted or not: `file` is the plain archive either way, and
// keeps what it reads from alive.
struct OpenedArchive {
    struct Locked {
        ArchiveFile outer; // unused when the encrypted archive was given as a ReadAt
        EncryptedArchive archive;
        std::uint64_t size = 0;       // of the encrypted archive
        std::uint64_t unfinished = 0; // as ArchiveFile
    };
    // The settings of recovery data are in its index as if the archive were not encrypted, but
    // `recovery_bytes` is 0 there.
    ArchiveFile file;
    std::shared_ptr<Locked> locked; // null: not encrypted
    std::uint64_t file_bytes = 0;   // the encrypted archive's size, else file.size
    // Whether addition `g` is padded; false when the archive is not encrypted.
    [[nodiscard]] bool padded(std::size_t g) const {
        return locked && locked->archive.segments()[g].padded;
    }
    [[nodiscard]] std::uint64_t recovery_bytes(std::size_t g) const {
        return locked ? locked->archive.segments()[g].recovery_bytes
                      : file.index.additions[g].recovery_bytes;
    }
    [[nodiscard]] std::optional<VolumeSet> &volumes() {
        return locked ? locked->outer.volumes : file.volumes;
    }
};
// An archive opened as far as that goes without a password: one of the two is set.
struct AnyArchive {
    std::optional<ArchiveFile> plain;
    std::shared_ptr<OpenedArchive::Locked> locked;
};
// An append in place that was not finished is read past as open_archive does.
[[nodiscard]] std::expected<AnyArchive, Error> open_any(const std::filesystem::path &path);
// Volumes 1 to `count` (default: all there are), whatever a marker says.
[[nodiscard]] std::expected<AnyArchive, Error>
open_any_volumes(const std::filesystem::path &path,
                 std::optional<std::uint32_t> count = std::nullopt);
[[nodiscard]] std::expected<OpenedArchive, Error>
open_any_with(AnyArchive archive, const std::optional<std::string> &password);
// open_any and open_any_with:
// invalid_argument with password_needed or wrong_password when the archive is encrypted and
// `password` is not its own; otherwise `password` is not looked at.
[[nodiscard]] std::expected<OpenedArchive, Error>
open_with_password(const std::filesystem::path &path, const std::optional<std::string> &password);
// The encrypted archive of `size` bytes that `read` gives.
[[nodiscard]] std::expected<OpenedArchive, Error> open_sealed(ReadAt read, std::uint64_t size,
                                                              std::string_view password);

// What encrypting takes from outside; tests give fixed random bytes and a low cost.
struct EncryptWith {
    KeyCost cost;
    RandomBytes random = codec::random_bytes;
};
// For the commands that write archives from others (ADR-0034 section 7): that a password or padding
// is only given for a result that is encrypted, as it is exactly when an archive read was.
[[nodiscard]] std::expected<void, Error>
check_encryption_options(bool encrypted, const std::optional<std::string> &password,
                         std::optional<bool> padding);
// encrypt_archive with it.
[[nodiscard]] std::expected<EncryptSummary, Error>
encrypt_archive_with(const std::filesystem::path &archive, const std::filesystem::path &output,
                     std::string_view new_password, const EncryptOptions &options,
                     const EncryptWith &with, std::stop_token stop);
} // namespace seedarc::experimental::solid
