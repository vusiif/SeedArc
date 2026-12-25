// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Putting a damaged version 2 archive back together from its recovery data (ADR-0033 section 7).
// Internal to libseedarc, its tests and the fuzz target.

#include "seedarc/error.hpp"
#include "solid/decode.hpp"
#include "solid/recovery.hpp"
#include "solid/volumes.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <stop_token>
#include <utility>
#include <vector>

namespace seedarc::experimental::solid {
// The archive as it should be: what is there, with patches over what was damaged or lost.
class Mended {
  public:
    struct Patch {
        std::uint64_t at = 0; // in the archive
        std::uint64_t size = 0;
        std::uint64_t from = 0; // in the store
    };
    // Finds the recovery data in `in` (opened without its index, any part of it may be damaged) and
    // rebuilds every block that is not as its hash says; each rebuilt block must be. Fails when
    // there is no recovery data or too little. What it does not cover is taken as it is, so the
    // result has to be opened and checked like any other archive. `in` must outlive it.
    [[nodiscard]] static std::expected<Mended, Error> make(ArchiveFile &in, const Scratch &scratch,
                                                           const std::stop_token &stop,
                                                           std::uint64_t memory = recovery_memory);

    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    // Bytes that were not as they should be, or not there.
    [[nodiscard]] std::uint64_t damaged() const noexcept { return damaged_; }
    // Bytes at the end that no addition owns; not part of size().
    [[nodiscard]] std::uint64_t left_out() const noexcept { return left_out_; }
    // Without a scratch file and with more damage than `memory`: enough recovery data was found,
    // but nothing was rebuilt, and read() must not be used.
    [[nodiscard]] bool only_counted() const noexcept { return only_counted_; }
    [[nodiscard]] std::span<const Patch> patches() const noexcept { return patches_; } // by place
    [[nodiscard]] std::expected<std::vector<std::byte>, Error> read(std::uint64_t offset,
                                                                    std::uint64_t size);

  private:
    Mended(ArchiveFile &in, Spill store) : in_(&in), store_(std::move(store)) {}

    ArchiveFile *in_;
    Spill store_;
    std::vector<Patch> patches_;
    std::uint64_t size_ = 0;
    std::uint64_t damaged_ = 0;
    std::uint64_t left_out_ = 0;
    bool only_counted_ = false;
};

// How the archive of `size` bytes was cut into volumes, of which `there` are left: a volume is full
// unless an addition ends in it (`ends`, ascending: where they end). Their numbers, starts and
// lengths; empty when nothing fits. Where an addition's end lies in volumes that are all lost it
// cannot be known whether they were cut there; every answer is an archive that reads the same.
[[nodiscard]] std::vector<VolumeHead> volume_cuts(std::span<const VolumeSet::Volume> there,
                                                  std::span<const std::uint64_t> ends,
                                                  std::uint64_t size, std::uint64_t volume_bytes);
} // namespace seedarc::experimental::solid
