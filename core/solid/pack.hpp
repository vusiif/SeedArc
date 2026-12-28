// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// pack_tree with two hooks, for consolidate_archive (port plan P7), and the writing pieces splice
// and split reuse (ADR-0020). Internal to libseedarc.

#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/encryption.hpp"
#include "solid/input_source.hpp"
#include "solid/progress.hpp"
#include "solid/sealed_files.hpp"
#include "solid/volumes.hpp"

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
    // What the archive had before, for PackOptions::recovery left unset.
    RecoverySetting recovery;
    // Research only (block-split-r0, solid/encode.hpp EncodeOptions): the archive's frames do
    // not then match its Seed, so such an archive is a measurement, never a product output.
    std::uint64_t lzma2_block_bytes = 0;
    unsigned lzma2_block_threads = 1;
    EncryptWith encrypt; // for PackOptions::password
    // Instead of the inputs: these files, and the empty directories.
    SealedFiles *files = nullptr;
    std::vector<std::string> directories;
    // ADR-0035: write a format version 2 archive with feature_history set.
    bool history = false;
};

[[nodiscard]] std::expected<PackSummary, Error>
pack_tree_with(std::span<const std::filesystem::path> inputs, const std::filesystem::path &output,
               const PackOptions &options, const PackHooks &hooks, std::stop_token stop);

// The pieces pack_tree and append_tree share with splice and split (ADR-0020):
// One file that is no archive in volumes: an exclusive temporary next to the final name (never
// replacing it; output_conflict when the name exists).
[[nodiscard]] std::expected<SafeOutputFile, Error>
begin_output(const std::filesystem::path &output);
// Trailer and footer after the last frame (index.trailer_offset is set here), the reader's own
// checks over what was written, `before_commit`, then publication. Returns the archive's size.
// Version 2: the last addition's end instead of the trailer; `old` reads the archive it was
// appended to, whose bytes `out` starts with; when that is encrypted, the encrypted one.
[[nodiscard]] std::expected<std::uint64_t, Error>
finish_archive(ArchiveOutput &out, Index &index,
               const std::function<std::expected<void, Error>(const Index &)> &before_commit,
               ProgressReporter &progress, std::stop_token stop, const ReadAt &old = {});
// The directories among `candidates` with nothing below them among `files` and `candidates`, in
// byte order, each once.
[[nodiscard]] std::vector<std::string>
empty_directories(std::vector<std::string> candidates, const std::vector<std::string_view> &files);

// Helpers shared by pack_tree, append_tree and remove_from_archive (ADR-0021):
[[nodiscard]] Grouping grouping_of(const Recipe &recipe,
                                   const std::vector<internal::InputEntry> &files,
                                   std::span<const std::uint8_t> routed = {});
// Per file the group outside the grouping its content sends it to (store_group, ADR-0022;
// jpeg_group, ADR-0038), or 0; empty when the recipe has neither.
[[nodiscard]] std::expected<std::vector<std::uint8_t>, Error>
probe_if_needed(PackSource &source, const Recipe &recipe, const PackOptions &options,
                std::stop_token stop);
// The group of file `i`: where `routed` (probe_if_needed) sends it, else what the grouping says.
[[nodiscard]] std::uint8_t group_for(const Generation &gen, std::span<const std::uint8_t> routed,
                                     std::size_t i, std::string_view path, std::uint64_t size);
// Where a generation's bytes go: a new archive's temporary, or the end of an existing archive.
struct ArchiveSink {
    std::function<std::uint64_t()> bytes_written; // the archive's size so far
    std::function<std::expected<void, Error>(std::span<const std::byte>)> append;
    // For recovery data: bytes of the addition being written, and a file for what does not fit in
    // memory (unset: everything stays in memory).
    ReadAt read;
    std::function<std::expected<SafeOutputFile, Error>()> scratch;
    // For archives that go out encrypted (unset: nothing to do): the addition is complete; and
    // whether the next one is padded and what recovery data it gets, before its first byte.
    std::function<std::expected<void, Error>(const std::stop_token &)> end_addition{};
    std::function<void(bool padded, const RecoverySetting &)> next_addition{};
    bool sealed = false; // the archive goes out encrypted
};
[[nodiscard]] ArchiveSink sink_of(ArchiveOutput &out); // which must outlive it
[[nodiscard]] std::expected<JobsReport, Error>
write_generation(const ArchiveSink &out, Index &index, const FileSource &source,
                 const PackOptions &options, ProgressReporter &progress, std::stop_token stop,
                 const PackHooks *research = nullptr);
[[nodiscard]] std::expected<JobsReport, Error>
write_generation(ArchiveOutput &out, Index &index, const FileSource &source,
                 const PackOptions &options, ProgressReporter &progress, std::stop_token stop,
                 const PackHooks *research = nullptr);

// `recipe` with PackOptions::small_blocks, for an archive of version `format`: only version 2 takes
// small blocks (ADR-0032).
[[nodiscard]] std::expected<Recipe, Error>
with_small_blocks(Recipe recipe, const PackOptions &options, std::uint32_t format);

// Shared by append_tree and append_in_place, so both make the same bytes.
// The checks that need only the archive and the options; the new generation's recipe.
// `encrypted`: the archive appended to is.
[[nodiscard]] std::expected<Recipe, Error> check_append(const Index &before,
                                                        const PackOptions &options, bool encrypted);
struct Appended {
    JobsReport jobs;
    std::uint64_t archive_bytes = 0;
    std::optional<std::uint64_t> recovery_bytes{}; // set when the index does not say: encrypted
};
using WriteAppended =
    std::function<std::expected<Appended, Error>(Index &index, const FileSource &source)>;
// Lists the inputs (leaving out the files `skip`, at least one), adds them to a copy of `before` as
// one more generation, checks everything that can be checked before a byte is written, then calls
// `write`.
[[nodiscard]] std::expected<AppendSummary, Error>
append_with(const Index &before, std::uint64_t old_bytes, const Recipe &recipe,
            std::span<const std::filesystem::path> inputs, const PackOptions &options,
            std::span<const ObjectId> skip, std::stop_token stop, const WriteAppended &write);
// Whether two indexes describe the same generations, files, frames and additions.
[[nodiscard]] bool same_contents(const Index &a, const Index &b);
} // namespace seedarc::experimental::solid
