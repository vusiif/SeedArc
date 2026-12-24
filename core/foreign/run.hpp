// SPDX-License-Identifier: GPL-3.0-or-later
// What the foreign-archive readers share (ADR-0023, ADR-0024): one list or extract run, the name
// rules for archive paths and the file being written. Nothing here includes 7-Zip or unrarun,
// so each reader keeps its own library's headers to itself.
#pragma once

#include "foreign/output_tree.hpp"
#include "seedarc/error.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/progress.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace seedarc::experimental::foreign {
[[nodiscard]] Error cancelled();
[[nodiscard]] Error malformed(std::string message);
[[nodiscard]] std::string utf8(const std::filesystem::path &p);

// a + b, or the largest value where that does not fit.
[[nodiscard]] constexpr std::uint64_t add_sizes(std::uint64_t a, std::uint64_t b) noexcept {
    return b > UINT64_MAX - a ? UINT64_MAX : a + b;
}

// The entries to extract (ForeignExtractOptions::paths).
class Selection {
  public:
    [[nodiscard]] static std::expected<Selection, Error> of(std::span<const std::string> paths);

    // Nothing was selected: everything is wanted.
    [[nodiscard]] bool everything() const noexcept { return wanted_.empty(); }
    // Whether the entry `path` or a directory above it is selected; remembers which was met.
    [[nodiscard]] bool wants(const std::string &path);
    // An error naming a selected path that no entry seen so far belongs to, if there is one.
    [[nodiscard]] std::expected<void, Error> all_met() const;

  private:
    std::map<std::string, bool, std::less<>> wanted_; // path -> met
};

// What one run collects; shared by the callbacks of this thread.
struct Run {
    enum class Mode { list, extract };
    Run(Mode m, const ForeignLimits &l, std::stop_token s)
        : mode(m), limits(l), stop(std::move(s)) {}

    Mode mode = Mode::extract;
    const ForeignLimits &limits;
    std::stop_token stop;
    const std::optional<std::string> *password = nullptr;
    // A handler asked for the password and got it: an open that then fails means a wrong one.
    bool password_given = false;
    OutputTree *tree = nullptr;                   // extract
    Selection selection;                          // extract
    ForeignExtractSummary summary;                // extract
    std::vector<ForeignEntry> *listing = nullptr; // list
    std::uint64_t entries = 0;
    std::uint64_t written = 0;
    std::optional<Error> error;
    bool stripped_root = false;
    // Bytes in front of the archive in its file (embedded.hpp).
    std::uint64_t archive_offset = 0;
    // Names a zip, tar or old RAR does not mark as Unicode: how to read them, then what was used
    // (if any was not ASCII) and, by item index, the paths decoded from their bytes.
    ForeignNameEncoding name_encoding = ForeignNameEncoding::automatic;
    std::optional<ForeignNameEncoding> legacy_names;
    std::vector<std::optional<std::string>> legacy_paths;
    // A tar read as a stream shows its names one by one. Listing with a guess collects them (the
    // index in `listing` and the bytes) and decodes them at the end; extraction stops at the first
    // one that is not UTF-8 and sets names_needed: the caller finds the encoding and starts over.
    bool streamed_tar = false;
    std::vector<std::pair<std::size_t, std::string>> streamed_names;
    bool names_needed = false;
    // extract: the progress reports; while counting_output, each byte written counts (else the
    // reader counts the archive's bytes it reads).
    solid::ProgressReporter *progress = nullptr;
    bool counting_output = true;
    void fail(Error e) {
        if (!error) {
            error = std::move(e);
        }
    }
    bool stopped() {
        if (stop.stop_requested()) {
            fail(cancelled());
            return true;
        }
        return false;
    }
    [[nodiscard]] std::expected<void, Error> count_entry();
    [[nodiscard]] std::expected<void, Error> count_bytes(std::uint64_t n);
};

// An entry's path as output components: the name conversions of foreign_archive.hpp, then the
// archive path profile. Empty: the entry names the top directory itself.
[[nodiscard]] std::expected<std::vector<std::string>, Error> components_for(const std::string &path,
                                                                            Run &run);

// A file being written: shared by an extract callback and the stream a library writes into.
struct Writing {
    SafeOutputFile session;
    std::size_t node = 0;
    std::optional<std::int64_t> modified;
    // The size the archive records for the entry, if any: writing past it is an error (ADR-0023
    // D5), whatever the library itself checks.
    std::optional<std::uint64_t> declared;
    // The recorded Unix mode gives the owner the execute bit (restored on Linux).
    bool executable = false;
    std::string path; // for the progress reports
};

// Whether an entry's recorded Unix mode lets its owner run it.
[[nodiscard]] inline bool owner_executable(const ForeignEntry &e) noexcept {
    return e.posix_mode && (*e.posix_mode & 0100U) != 0;
}

// Bytes for `w`: the declared-size check, the output limit, then the file itself.
[[nodiscard]] std::expected<void, Error> append(Run &run, Writing &w,
                                                std::span<const std::byte> data);

// Sets the modification time, the execute bit and the tree's zone identifier, commits the file
// and records it in the tree and the summary.
[[nodiscard]] std::expected<void, Error> finish_file(Run &run, Writing &w);
} // namespace seedarc::experimental::foreign
