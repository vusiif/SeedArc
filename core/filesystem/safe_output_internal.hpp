// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Internal to libseedarc and its tests; not installed and not part of the public API.

#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace seedarc::experimental::internal {
// Cumulative budget check for adding one component of `component_units` UTF-16 units below a
// directory at `depth` whose equivalent DOS path has `path_units` units (see safe_output.hpp).
[[nodiscard]] std::expected<void, Error> admit_output_component(std::size_t depth,
                                                                std::size_t path_units,
                                                                std::size_t component_units,
                                                                bool directory) noexcept;

// True only for a canonical volume GUID root such as "\\?\Volume{...}\". A drive letter created by
// SUBST or a redirected device resolves to a longer path and is rejected as an output root.
[[nodiscard]] bool is_volume_guid_root(std::wstring_view final_path) noexcept;

// How often one output may ask for another name before it gives up.
inline constexpr int max_next_names = 100;
[[nodiscard]] Error name_taken();
// What `next` answers; nullopt also when it is not set or throws.
[[nodiscard]] std::optional<std::string> ask_next_name(const NextName &next) noexcept;

// Test seam for write_new_file failure paths. Production code never installs faults; the hook is
// thread-local and consulted only by the thread that installed it.
struct WriteFaults {
    // Report at most this many bytes written per WriteFile call (0 = no cap): a short write.
    std::size_t max_bytes_per_write = 0;
    // Report a WriteFile failure (ERROR_DISK_FULL) once this many bytes have been written.
    std::uint64_t fail_write_at = std::numeric_limits<std::uint64_t>::max();
    // The per-file flush. On Linux 5.8 or later, files below a staging directory skip it and are
    // flushed together by commit_staged() instead (see fail_tree_sync).
    bool fail_flush = false;
    // Linux only: make the single flush of a staging tree in commit_staged() fail.
    bool fail_tree_sync = false;
    bool corrupt_read_back = false;
    // verify_owned_file reports every file as changed (the check before publication).
    bool corrupt_verify = false;
    bool fail_commit = false;
    // Make the explicit cleanup in the failure path report an error; close-time cleanup still runs.
    bool fail_explicit_cleanup = false;
    // Called after each successful write call with the total bytes written so far.
    std::function<void(std::uint64_t)> after_write;
    // Linux only: publish O_TMPFILE files through /proc/self/fd instead of AT_EMPTY_PATH, so that
    // the fallback used before Linux 6.10 (without CAP_DAC_READ_SEARCH) is tested too.
    bool force_proc_link = false;
    // AppendFile (append_file.hpp), which also follows max_bytes_per_write and fail_write_at
    // (counted from the size at open): after each write, with the file's new size; the n-th
    // flush() fails (0: none); cutting back fails; what was appended reads back changed.
    std::function<void(std::uint64_t)> after_append;
    std::size_t fail_append_flush = 0;
    bool fail_append_truncate = false;
    bool corrupt_append_read_back = false;
};

class ScopedWriteFaults {
  public:
    explicit ScopedWriteFaults(const WriteFaults &faults) noexcept;
    ~ScopedWriteFaults();
    ScopedWriteFaults(const ScopedWriteFaults &) = delete;
    ScopedWriteFaults &operator=(const ScopedWriteFaults &) = delete;

  private:
    const WriteFaults *previous_;
};

[[nodiscard]] const WriteFaults *active_write_faults() noexcept;
} // namespace seedarc::experimental::internal
