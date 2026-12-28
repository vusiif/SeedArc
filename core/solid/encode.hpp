// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Solid frame encoding (research encode_solid steps 2-3, port plan P2): frames are independent,
// so several workers may encode them; each result is handed over in frame order, so the bytes
// never depend on the worker count. Every frame is decoded again right after it is encoded and
// compared with its input (verification while writing, port plan 9.3). The CRC32C of a member the
// layout did not read is computed here from the bytes joined and stored in its entry. Internal to
// libseedarc.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/layout.hpp"
#include "solid/progress.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::solid {
inline constexpr unsigned max_encode_jobs = 16;

struct EncodeOptions {
    std::optional<unsigned> jobs; // unset: automatic (ADR-0009)
    std::optional<std::uint64_t> memory_budget;
    std::uint32_t memory_budget_percent = 50;
    // Research only (block-split-r0, codec/lzma_sdk.hpp): LZMA2 SDK frames in blocks of this
    // many bytes, 0 = one block as every Seed means. Not reachable from a Seed, the CLI or the
    // public API; the automatic worker count does not account for the block threads.
    std::uint64_t lzma2_block_bytes = 0;
    unsigned lzma2_block_threads = 1;
    // Format version 2 (ADR-0030). The check of a written frame decodes with the dictionary the
    // archive will record for it, as its readers do.
    bool recorded_dictionary = false;
    // When set: resized to one value per frame; each piece of a split file has its CRC32C there
    // before the frame is delivered.
    std::vector<std::uint32_t> *piece_crc = nullptr;
    // Format version 2: when set, resized to one value per frame; before a photo's frame is
    // delivered it holds its 8 x 8 blocks, or 0 when the photo is stored as it is (ADR-0038).
    std::vector<std::uint32_t> *jpeg_blocks = nullptr;
    // Counts every frame once it is delivered and shows the files in hand; its phase must have
    // begun.
    ProgressReporter *progress = nullptr;
};

// Called once per frame, in frame order, with the encoded bytes.
using DeliverFrame = std::function<std::expected<void, Error>(std::size_t frame,
                                                              std::span<const std::byte> encoded)>;

[[nodiscard]] std::expected<JobsReport, Error>
encode_frames(const RecipeFields &recipe, const std::vector<FramePlan> &plan,
              std::span<Entry> entries, const FileSource &files, const EncodeOptions &options,
              const DeliverFrame &deliver, std::stop_token stop);

// The peak memory of one worker on a frame of `frame` bytes (constraint rules revision 2,
// tier-fix-r1): the joined input, plus the larger of the two phases that follow it: the encoder
// (its state and the output buffer at the codec's bound) and the check (the frame decoded again:
// output, the encoded bytes and the decoder, whose LZMA2 dictionary covers the whole frame).
// Revision 1 added the two phases (2 x frame + encoder) and so missed the decoder's dictionary:
// 3.66 GiB estimated, 4.01 GiB measured for a 1 GiB frame (holdout-r1 H5).
[[nodiscard]] std::expected<std::uint64_t, Error> worker_pack_memory(const RecipeFields &recipe,
                                                                     std::uint64_t frame);

// The memory this process may use: physical memory, or less where a Linux cgroup limits it.
[[nodiscard]] std::optional<std::uint64_t> memory_limit_bytes();

// ADR-0009: the worker count for the automatic choice.
struct JobChoice {
    std::size_t jobs = 1;
    std::string_view limited_by;
};
[[nodiscard]] JobChoice choose_jobs(std::uint64_t available, std::uint64_t per_worker,
                                    std::uint64_t cores, std::uint64_t frames) noexcept;
} // namespace seedarc::experimental::solid
