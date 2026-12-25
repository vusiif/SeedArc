// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Files of an encrypted archive that are to be compressed again (consolidate, remove), without
// their contents or names ever lying on the disk as they are: the decoded contents go into one
// temporary file, sealed with a random key that only this process knows, and are read back from
// there in any order. Internal to libseedarc.

#include "codec/crypto.hpp"
#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/decode.hpp"
#include "solid/input_source.hpp"
#include "solid/progress.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::solid {
// A temporary file that nobody else can read: blocks of 4 KiB, each sealed once under its own
// number. Its key is never stored, so what a crash leaves behind is of no use to anyone.
class SealedScratch {
  public:
    // `file` is empty and never committed.
    [[nodiscard]] static std::expected<SealedScratch, Error> make(SafeOutputFile file);
    [[nodiscard]] std::expected<void, Error> append(std::span<const std::byte> bytes);
    [[nodiscard]] std::expected<void, Error> finish(); // before the first read()
    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    // Any number of threads at once.
    [[nodiscard]] std::expected<void, Error> read(std::uint64_t offset,
                                                  std::span<std::byte> to) const;

  private:
    struct Shared {
        explicit Shared(SafeOutputFile f) : file(std::move(f)) {}
        std::mutex mutex; // one read of the file at a time
        SafeOutputFile file;
    };
    SealedScratch(SafeOutputFile file, codec::SecretKey key)
        : shared_(std::make_unique<Shared>(std::move(file))), key_(std::move(key)) {}
    [[nodiscard]] std::expected<void, Error> put_out(bool all);

    std::unique_ptr<Shared> shared_;
    codec::SecretKey key_;
    std::vector<std::byte> waiting_;
    std::uint64_t blocks_ = 0;
    std::uint64_t size_ = 0;
};

class SealedFiles final : public PackSource {
  public:
    // Decodes and checks the entries of `from` that `chosen` marks (one flag per entry).
    // `progress`, when set, counts their bytes in the phase it is in.
    [[nodiscard]] static std::expected<SealedFiles, Error>
    copy(ArchiveFile &from, std::span<const char> chosen, SafeOutputFile scratch,
         const DecodeOptions &options, ProgressReporter *progress, const std::stop_token &stop);

    // The files, in byte order of their paths as list_input() gives them, without times.
    [[nodiscard]] const std::vector<internal::InputEntry> &files() const noexcept { return files_; }

    [[nodiscard]] std::uint64_t size(std::size_t i) const override { return files_[i].size; }
    [[nodiscard]] std::expected<std::uint32_t, Error> crc(std::size_t i) const override {
        return crc_[i];
    }
    [[nodiscard]] std::expected<bool, Error> same(std::size_t i, std::size_t j) const override;
    [[nodiscard]] std::expected<std::uint32_t, Error>
    append(std::size_t i, std::uint64_t offset, std::uint64_t length,
           std::optional<std::uint32_t> expected, std::vector<std::byte> &joined) const override;
    [[nodiscard]] std::expected<std::vector<std::uint8_t>, Error>
    probe_store(const kind::Ruleset &rules, unsigned threads, std::uint64_t cache_budget_bytes,
                std::stop_token stop) override;

  private:
    explicit SealedFiles(SealedScratch scratch) : scratch_(std::move(scratch)) {}

    SealedScratch scratch_;
    std::vector<internal::InputEntry> files_;
    std::vector<std::uint32_t> crc_;
    std::vector<std::uint64_t> start_; // in the scratch file; files with the same bytes share it
};
} // namespace seedarc::experimental::solid
