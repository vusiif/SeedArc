// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// pack_tree with two hooks, for consolidate_archive (port plan P7), and the writing pieces splice
// and split reuse (ADR-0020). Internal to libseedarc.

#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/input_source.hpp"
#include "solid/progress.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::experimental::solid {
// A path's UTF-8 spelling (for output names).
inline std::string utf8(const std::filesystem::path &p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char *>(u.data()), u.size()};
}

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

// The pieces pack_tree and append_tree share with splice and split (ADR-0020):
// The output: an exclusive temporary next to the final name (never replacing it; output_conflict
// when the name exists).
[[nodiscard]] std::expected<SafeOutputFile, Error>
begin_output(const std::filesystem::path &output);
// Trailer and footer after the last frame (index.trailer_offset is set here), the reader's own
// checks over what was written, `before_commit`, then publication. Returns the archive's size.
// Version 2: the last addition's end instead of the trailer; `old` reads the archive it was
// appended to, whose bytes `out` starts with.
[[nodiscard]] std::expected<std::uint64_t, Error>
finish_archive(SafeOutputFile &out, Index &index,
               const std::function<std::expected<void, Error>(const Index &)> &before_commit,
               ProgressReporter &progress, std::stop_token stop, const ReadAt &old = {});
// The directories among `candidates` with nothing below them among `files` and `candidates`, in
// byte order, each once.
[[nodiscard]] std::vector<std::string>
empty_directories(std::vector<std::string> candidates, const std::vector<std::string_view> &files);

// Helpers shared by pack_tree, append_tree and remove_from_archive (ADR-0021):
[[nodiscard]] Grouping grouping_of(const Recipe &recipe,
                                   const std::vector<internal::InputEntry> &files,
                                   std::span<const std::uint8_t> is_store = {});
[[nodiscard]] std::expected<std::vector<std::uint8_t>, Error>
probe_if_needed(TreeFiles &source, const Recipe &recipe, const PackOptions &options,
                std::stop_token stop);
[[nodiscard]] std::expected<JobsReport, Error>
write_generation(SafeOutputFile &out, Index &index, const FileSource &source,
                 const PackOptions &options, ProgressReporter &progress, std::stop_token stop,
                 const PackHooks *research = nullptr);
} // namespace seedarc::experimental::solid
