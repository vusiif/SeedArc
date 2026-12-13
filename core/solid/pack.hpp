// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// pack_tree with two hooks, for consolidate_archive (port plan P7). Internal to libseedarc.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <stop_token>

namespace seedarc::experimental::solid {
struct PackHooks {
    // After the input is listed (paths, sizes, times, groups set), before any file is read.
    std::function<std::expected<void, Error>(Index &)> adjust;
    // On the index read back from the written bytes, before the archive is published.
    std::function<std::expected<void, Error>(const Index &)> before_commit;
    // Research only (block-split-r0, solid/encode.hpp EncodeOptions): the archive's frames do
    // not then match its Seed, so such an archive is a measurement, never a product output.
    std::uint64_t lzma2_block_bytes = 0;
    unsigned lzma2_block_threads = 1;
};

[[nodiscard]] std::expected<PackSummary, Error>
pack_tree_with(std::span<const std::filesystem::path> inputs, const std::filesystem::path &output,
               const PackOptions &options, const PackHooks &hooks, std::stop_token stop);
} // namespace seedarc::experimental::solid
