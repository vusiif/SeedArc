// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Volumes of a version 2 archive (ADR-0031). EXPERIMENTAL like the version itself. The archive's
// bytes, exactly as in a single file, are cut into pieces; each volume is a head and one piece:
//
//   head      "SEEDARC1", then u32 LE: format version 2, flags (bit 0: experimental, bit 1: a
//             volume), three zeros, CRC32C of the 28 bytes before | set (32) | number (4), from 1 |
//             flags (4; bit 0: the piece ends where an addition ends) | start (8) and length (8) of
//             the piece in the archive | volume size (8), the limit given when packing, head
//             included | SHA-256 of the piece (32) | 12 zero bytes | CRC32C of bytes 32 to 139 (4)
//   set       SHA-256("SARCVS02" | volume size (8) | the raw additional record of addition 0; of an
//             encrypted archive its key parameters and the head of addition 0)
//
// Volumes lie in one directory as <name>.partNNN.sarc. Every volume is full except the last one of
// an addition. Internal to libseedarc.

#include "codec/sha256.hpp"
#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seedarc::experimental::solid {
inline constexpr std::size_t volume_head_bytes = 144;

struct VolumeHead {
    codec::Sha256Digest set{};
    std::uint32_t number = 0;
    bool ends_addition = false;
    std::uint64_t start = 0;
    std::uint64_t length = 0;
    std::uint64_t volume_bytes = 0;
    codec::Sha256Digest sha256{}; // of the piece
    bool operator==(const VolumeHead &) const = default;
};
[[nodiscard]] std::array<std::byte, volume_head_bytes> volume_head(const VolumeHead &head);
// Whether an archive header (header_bytes) says that this is a volume; its checksum must fit.
[[nodiscard]] bool is_volume(std::span<const std::byte> header) noexcept;
// Everything a head can say about itself.
[[nodiscard]] std::expected<VolumeHead, Error> read_volume_head(std::span<const std::byte> bytes);
[[nodiscard]] codec::Sha256Digest volume_set_id(std::uint64_t volume_bytes,
                                                std::span<const std::byte> identity);
// What volumes have to know of the archive in them.
struct ArchiveOutline {
    std::vector<std::byte> identity; // for volume_set_id()
    std::vector<std::uint64_t> ends; // of its additions, ascending
};
// Of one that is not encrypted.
[[nodiscard]] std::expected<ArchiveOutline, Error> outline_of(const ReadAt &read,
                                                              const Index &index);
// Where the additions of an archive end.
[[nodiscard]] std::uint64_t addition_end(const Addition &a) noexcept;

// "<before>NNN<after>": `before` ends with ".part", `after` is ".sarc" (in the case found).
struct VolumeName {
    std::string before;
    std::string after;
    std::uint32_t number = 1;
    [[nodiscard]] std::string of(std::uint32_t n) const;
};
[[nodiscard]] std::optional<VolumeName> parse_volume_name(std::string_view basename);
// For an output called `basename`: "x.sarc", "x" and "x.part001.sarc" all give x.partNNN.sarc.
[[nodiscard]] VolumeName volume_names_for(std::string_view basename);

// The volumes of one archive, read as the archive they hold.
class VolumeSet {
  public:
    struct Volume {
        VolumeHead head;
        std::filesystem::path path;
        std::span<const std::byte> memory; // instead of a path
    };
    // What salvage opens: whatever volumes there are.
    struct Holes {
        std::vector<std::uint32_t> missing;  // numbers, as far as they can be known
        std::vector<std::uint32_t> unusable; // there, but damaged or of another set
        std::vector<std::uint32_t> headless; // used although the head is damaged
        bool end_missing = false;            // the last volume there does not end an addition
    };

    // Whether `path` is to be read as a volume: its header (as many of the first header_bytes as
    // there are) says so, or its name does and the header is no archive's.
    [[nodiscard]] static bool applies(const std::filesystem::path &path,
                                      std::span<const std::byte> header);
    // `path` is any of the volumes; the others are looked for beside it. `count`: only volumes 1
    // to `count`, whatever else there is (an append that was not finished).
    [[nodiscard]] static std::expected<VolumeSet, Error>
    open(const std::filesystem::path &path, std::optional<std::uint32_t> count = std::nullopt);
    // The same for salvage: what is missing or damaged reads as zeros and is told in holes().
    [[nodiscard]] static std::expected<VolumeSet, Error>
    open_damaged(const std::filesystem::path &path);
    // Volumes in memory, which must outlive this object, in order; `whole`: all of them.
    [[nodiscard]] static std::expected<VolumeSet, Error>
    of_bytes(std::span<const std::span<const std::byte>> volumes, bool whole);

    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    [[nodiscard]] std::span<const Volume> volumes() const noexcept { return volumes_; }
    [[nodiscard]] std::uint64_t volume_bytes() const noexcept { return volume_bytes_; }
    [[nodiscard]] const Holes &holes() const noexcept { return holes_; }
    // [start, end) of what is missing before the last volume there.
    [[nodiscard]] std::vector<std::pair<std::uint64_t, std::uint64_t>> gaps() const;
    // How many of the `size` bytes at `offset` there are before the first that is missing.
    [[nodiscard]] std::uint64_t bytes_there(std::uint64_t offset, std::uint64_t size) const;
    [[nodiscard]] const VolumeName &names() const noexcept { return names_; }
    // Fills `to` from `offset` of the archive, all of it within size(). One thread at a time.
    [[nodiscard]] std::expected<void, Error> read(std::uint64_t offset, std::span<std::byte> to);
    // The volumes against the archive read from them: the set, and which end an addition.
    [[nodiscard]] std::expected<void, Error> check(const ArchiveOutline &outline) const;
    // Only the set, for volumes with holes: of the archive as it should be.
    [[nodiscard]] std::expected<void, Error> check_set(const ArchiveOutline &outline) const;
    // Every volume's piece against its SHA-256: an error that names all that do not match.
    [[nodiscard]] std::expected<void, Error> check_contents(const std::stop_token &stop);

    // Of volumes 1 to n, opened with a count: the bytes in the volumes numbered higher.
    [[nodiscard]] std::uint64_t newer_bytes() const;
    // Removes those, if every one is a volume of this set that lies where an append to this
    // archive would have put it; else nothing. Returns their bytes.
    [[nodiscard]] std::expected<std::uint64_t, Error> remove_newer() const;

  private:
    [[nodiscard]] std::expected<void, Error> join(bool whole);
    [[nodiscard]] std::expected<void, Error> select(std::size_t i);

    std::vector<Volume> volumes_; // by start
    std::uint64_t size_ = 0;
    std::uint64_t volume_bytes_ = 0;
    VolumeName names_;
    Holes holes_;
    std::ifstream stream_; // of volumes_[*open_]: one file at a time, since 999 may be too many
    std::optional<std::size_t> open_;
};

struct EncryptWith;     // encryption.hpp
struct OpenedArchive;   // encryption.hpp
class EncryptedArchive; // encryption.hpp

// The name a scratch file would have if it were ever published.
inline constexpr std::string_view scratch_name = ".seedarc-scratch";

// Where a new archive goes: one file, or volumes. Everything lies in exclusive temporaries until
// commit(), which never replaces anything; without it nothing is left.
class ArchiveOutput {
  public:
    // `volume_bytes`: volumes of at most that size, only for format version 2. None of the 999
    // names may exist then.
    [[nodiscard]] static std::expected<ArchiveOutput, Error>
    begin(const std::filesystem::path &output, std::optional<std::uint64_t> volume_bytes,
          std::uint32_t format);
    // New volumes behind `before`, whose bytes they continue; nothing else is touched.
    [[nodiscard]] static std::expected<ArchiveOutput, Error>
    continue_after(const VolumeSet &before);

    // Of a single file only: SafeOutputFile::set_next_name.
    void set_next_name(NextName next) { files_.front().set_next_name(std::move(next)); }

    // The first temporary, for leaving it out when it lies inside the input.
    [[nodiscard]] const ObjectId &identity() const noexcept { return files_.front().identity(); }
    // From here on the archive goes out encrypted (ADR-0034), before its first byte; append() and
    // bytes_written() still go by the plain archive. `password` must outlive this object. What was
    // written is read with reopen(), not read(). The first addition is sealed with `padded` and
    // gets recovery data as `recovery` says.
    [[nodiscard]] std::expected<void, Error> encrypt(std::string_view password, bool padded,
                                                     const RecoverySetting &recovery,
                                                     const EncryptWith &with);
    // The same after continue_after(), for another addition to `before`, unlocked.
    [[nodiscard]] std::expected<void, Error> encrypt_more(const EncryptedArchive &before,
                                                          std::string_view password, bool padded,
                                                          const RecoverySetting &recovery);
    [[nodiscard]] bool encrypted() const noexcept { return sealing_ != nullptr; }
    // How the next addition is sealed (default: as the one before).
    void next_addition(bool padded, const RecoverySetting &recovery) noexcept;
    // Ends the addition whose bytes were appended; the next append() begins another. Nothing to do
    // when the archive is not encrypted.
    [[nodiscard]] std::expected<void, Error> end_addition(const std::stop_token &stop = {});
    // What was written, opened with the password as any reader does. Not after this moves. `old`
    // reads the encrypted archive this was continued from.
    [[nodiscard]] std::expected<OpenedArchive, Error> reopen(const ReadAt &old = {});
    // Recovery data of the last addition of an encrypted archive.
    [[nodiscard]] std::uint64_t recovery_bytes() const noexcept;
    // The archive's size so far.
    [[nodiscard]] std::uint64_t bytes_written() const noexcept;
    // The same with what encryption adds.
    [[nodiscard]] std::uint64_t file_bytes() const noexcept { return written_; }
    // How many volumes this wrote; 0 for a single file.
    [[nodiscard]] std::uint32_t volumes() const noexcept {
        return volume_bytes_ ? static_cast<std::uint32_t>(files_.size()) : 0;
    }
    [[nodiscard]] std::expected<void, Error> append(std::span<const std::byte> bytes);
    // Where this started in the archive: not 0 after continue_after().
    [[nodiscard]] std::uint64_t start() const noexcept {
        return heads_.empty() ? 0 : heads_.front().start;
    }
    // Bytes of the archive written here, before commit(); not of an encrypted one.
    [[nodiscard]] std::expected<std::vector<std::byte>, Error> read(std::uint64_t offset,
                                                                    std::uint64_t size);
    // A temporary beside the archive that must not be committed.
    [[nodiscard]] std::expected<SafeOutputFile, Error> scratch() const {
        return directory_.begin_file(scratch_name);
    }
    // Publishes the archive `index` describes; `read` reads its records. The last volume gets its
    // name first, so an interruption never leaves what looks like a whole archive.
    [[nodiscard]] std::expected<void, Error> commit(const Index &index, const ReadAt &read,
                                                    std::stop_token stop);
    // The same for bytes copied from an archive with this outline.
    [[nodiscard]] std::expected<void, Error> commit(const ArchiveOutline &outline,
                                                    std::stop_token stop);
    // The most volumes one of the frames written lies in.
    [[nodiscard]] std::uint32_t most_volumes(const Index &index) const noexcept;
    // Removes what commit() published, as long as they are the same files. After a failure it can
    // be called again, for what is left.
    [[nodiscard]] std::expected<void, Error> remove_published();

  private:
    ArchiveOutput(SafeOutputDirectory directory, std::string basename)
        : directory_(std::move(directory)), basename_(std::move(basename)) {}
    struct Sealing;
    [[nodiscard]] std::expected<void, Error> put_out(std::span<const std::byte> bytes);
    [[nodiscard]] std::expected<void, Error> put_out_sealed();
    [[nodiscard]] std::expected<std::vector<std::byte>, Error> read_out(std::uint64_t offset,
                                                                        std::uint64_t size);
    [[nodiscard]] std::expected<void, Error> next_volume();
    [[nodiscard]] std::expected<void, Error> commit_volumes(const ArchiveOutline &outline,
                                                            const std::stop_token &stop);

    SafeOutputDirectory directory_;
    std::string basename_; // of a single file
    VolumeName names_;
    std::optional<std::uint64_t> volume_bytes_;
    std::vector<SafeOutputFile> files_;
    std::vector<VolumeHead> heads_; // one per file; the last one's length is still growing
    codec::Sha256Stream hash_;      // of the last file's piece
    std::uint64_t written_ = 0;
    std::shared_ptr<Sealing> sealing_; // only here; shared for the sake of the incomplete type
    std::vector<std::pair<std::string, ObjectId>> published_;
};
} // namespace seedarc::experimental::solid
