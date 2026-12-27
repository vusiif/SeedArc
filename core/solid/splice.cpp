// SPDX-License-Identifier: GPL-3.0-or-later
// splice_archives, split_archive, strip_archive and their read-only checks (ADR-0020): whole
// generations moved into a new archive, their frames' stored bytes copied as they are once each
// frame has decoded and its files have checked; the GEN records, trailer and header rewritten for
// the new places.
#include "seedarc/solid_archive.hpp"

#include "seedarc/checked_arithmetic.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/addition_writer.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/encryption.hpp"
#include "solid/history.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/recovery.hpp"
#include "solid/splice.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace seedarc::experimental {
namespace {
// A generation of the new archive: which input and which of its generations.
struct Part {
    std::uint32_t input = 0;
    std::uint32_t generation = 0;
};

// Everything the operation needs, built the same way for the check and for the operation.
struct Plan {
    // The inputs' indexes, their files closed (see open_inputs); `paths` to open them again.
    std::vector<solid::ArchiveFile> archives;
    std::vector<std::filesystem::path> paths;
    // ADR-0034: with one encrypted input the new archive is encrypted, at the highest cost of any.
    // The caller's password, not a copy that would have to be wiped.
    const std::optional<std::string> *password = nullptr;
    bool encrypted = false;
    solid::KeyCost cost{0, 0};
    // reseal_archive: instead encrypted with this, or not at all when it is unset.
    bool reseal = false;
    std::optional<std::string_view> new_password;
    solid::EncryptWith with;
    [[nodiscard]] bool seals() const { return reseal ? new_password.has_value() : encrypted; }
    std::vector<std::vector<char>> padded; // per input, one flag per addition; empty: none
    std::vector<Part> parts;
    solid::Index index; // the new archive's, trailer_offset set: where the trailer will start
    // Per input: one flag per frame, 1 for the frames copied (empty: all of them).
    std::vector<std::vector<char>> wanted;
    std::uint64_t file_bytes = 0;  // sizes of the files copied (saturating), for progress
    std::uint64_t input_bytes = 0; // the inputs' sizes (saturating)
    bool content_only = false;     // strip: no notes, times, front tables, recovery or change logs
    bool only_change_log = false;  // strip --only-log: drop item 4 and item 1, keep the rest
    bool keep_change_log = false;  // protect and reseal (encrypt/decrypt): carry change logs
    GenerationsCheck check;        // issues, conflict count and the numbers reported
};

std::uint64_t saturating_add(std::uint64_t a, std::uint64_t b) {
    return b > std::numeric_limits<std::uint64_t>::max() - a
               ? std::numeric_limits<std::uint64_t>::max()
               : a + b;
}

void issue(Plan &p, ErrorCode code, std::string message,
           std::optional<std::uint32_t> input = std::nullopt) {
    PlanIssue i;
    i.code = code;
    i.message = std::move(message);
    i.input = input;
    p.check.issues.push_back(std::move(i));
}

// The output must not exist (an input given as the output exists, whatever spelling or link
// reaches it) and its folder must. Safe output's exclusive create and no-replace rename stay the
// authority; this only reports the problem before any work.
void check_output(Plan &p, const std::filesystem::path &output) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(output, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        issue(p, ErrorCode::invalid_argument, "invalid output path");
        return;
    }
    const auto status = std::filesystem::symlink_status(target, ec);
    if (!ec && status.type() != std::filesystem::file_type::not_found) {
        issue(p, ErrorCode::output_conflict, "the output already exists");
        return;
    }
    if (!std::filesystem::is_directory(target.parent_path(), ec)) {
        issue(p, ErrorCode::invalid_argument, "the output's folder does not exist");
    }
}

// The new index from p.parts (solid::moved_index); also the sizes of the files copied.
std::expected<void, Error> assemble(Plan &p) {
    std::vector<solid::GenerationRef> refs;
    refs.reserve(p.parts.size());
    for (const auto &part : p.parts) {
        refs.push_back({&p.archives[part.input].index, part.generation});
    }
    auto moved = solid::moved_index(refs);
    if (!moved) {
        return std::unexpected(moved.error());
    }
    p.index = std::move(*moved);
    for (const auto &e : p.index.entries) {
        p.file_bytes = saturating_add(p.file_bytes, e.size);
    }
    return {};
}

// Paths held by more than one input: each a conflict issue (the first max_listed_conflicts of
// them); returns how many there are.
std::uint64_t exact_conflicts(Plan &p) {
    std::vector<std::pair<std::string_view, std::uint32_t>> paths; // views into p.archives
    for (const auto &part : p.parts) {
        const auto &src = p.archives[part.input].index;
        const auto &g = src.generations[part.generation];
        for (auto i = g.first_file; i < g.end_file; ++i) {
            paths.emplace_back(src.entries[i].path, part.input);
        }
    }
    std::ranges::sort(paths);
    std::uint64_t count = 0;
    for (std::size_t i = 1; i < paths.size(); ++i) {
        if (paths[i].first != paths[i - 1].first) {
            continue;
        }
        // A path is unique within one archive, so equal neighbours come from two inputs.
        if (++count <= max_listed_conflicts) {
            issue(p, ErrorCode::output_conflict,
                  "in archives " + std::to_string(paths[i - 1].second + 1) + " and " +
                      std::to_string(paths[i].second + 1) + ": " + std::string{paths[i].first},
                  paths[i].second);
        }
    }
    return count;
}

// Fills the check's numbers once the plan has no issues.
void report(Plan &p) {
    auto &c = p.check;
    for (const auto &part : p.parts) {
        GenerationSource s;
        s.input = part.input;
        s.generation = part.generation;
        c.generations.push_back(s);
    }
    c.files = p.index.entries.size();
    c.empty_directories = p.index.directories.size();
    c.frames = p.index.frames.size();
    c.bytes_before_trailer = p.index.trailer_offset;
}

// Reads every input's index (each error an issue of its own). False when any failed. Each file
// is closed once its index is read: writing opens one input at a time again (reopen), because
// keeping max_generations inputs open would hit the per-process limits first (1024 descriptors
// by default on Linux, 512 C runtime streams on Windows).
bool open_inputs(Plan &p, std::span<const std::filesystem::path> archives, std::stop_token stop) {
    bool all = true;
    p.paths.assign(archives.begin(), archives.end());
    for (std::uint32_t i = 0; i < archives.size(); ++i) {
        if (stop.stop_requested()) {
            issue(p, ErrorCode::cancelled, "cancelled");
            return false;
        }
        auto a = solid::open_with_password(archives[i], *p.password);
        if (!a) {
            const auto name = "archive " + std::to_string(i + 1) + ": ";
            const bool wrong = a.error().message == wrong_password;
            if (a.error().message == password_needed || (wrong && !p.encrypted)) {
                // As from the other commands, so that the caller can ask for it.
                issue(p, a.error().code, a.error().message, i);
                return false;
            }
            issue(p, a.error().code,
                  name + (wrong ? "its password is not that of the encrypted archives before it "
                                  "(seedarc encrypt can change it)"
                                : a.error().message),
                  i);
            all = false;
            p.archives.emplace_back(); // keeps the inputs' numbering
            p.padded.emplace_back();
            continue;
        }
        p.input_bytes = saturating_add(p.input_bytes, a->file_bytes);
        auto &padded = p.padded.emplace_back();
        if (a->locked) {
            const auto &e = a->locked->archive;
            p.encrypted = true;
            p.cost.memory_kib = std::max(p.cost.memory_kib, e.cost().memory_kib);
            p.cost.passes = std::max(p.cost.passes, e.cost().passes);
            for (const auto &s : e.segments()) {
                padded.push_back(s.padded ? 1 : 0);
            }
        }
        a->file.stream.close();
        a->file.other = {}; // the file an encrypted archive is read from
        p.archives.push_back(std::move(a->file));
    }
    if (all && !p.encrypted && *p.password) {
        issue(p, ErrorCode::invalid_argument,
              solid::check_encryption_options(false, *p.password, {}).error().message);
        return false;
    }
    for (std::uint32_t i = 1; all && i < p.archives.size(); ++i) {
        if (p.archives[i].index.format != p.archives[0].index.format) {
            issue(p, ErrorCode::unsupported_feature,
                  "archives of format version 1 and 2 cannot be joined (archive " +
                      std::to_string(i + 1) + " differs from the first)",
                  i);
            return false;
        }
    }
    return all;
}

void plan_splice(Plan &p, std::span<const std::filesystem::path> archives,
                 const std::filesystem::path &output, std::stop_token stop) {
    if (archives.size() < 2) {
        issue(p, ErrorCode::invalid_argument, "splice needs at least two archives");
    }
    if (archives.size() > solid::max_generations) {
        issue(p, ErrorCode::resource_limit, "more archives than generations an archive may hold");
        return;
    }
    check_output(p, output);
    if (!open_inputs(p, archives, stop)) {
        return;
    }
    const bool v2 = p.archives.front().index.format == solid::format_version_2;
    for (std::uint32_t i = 0; i < p.archives.size(); ++i) {
        if (p.archives[i].index.history) {
            const auto err = solid::refuse_history_splice();
            issue(p, err.code, err.message, i);
            return;
        }
    }
    std::uint64_t generations = 0;
    for (std::uint32_t i = 0; i < p.archives.size(); ++i) {
        const auto &m = p.archives[i].index;
        // Version 1: generations after the first add at least one file; only generation 0 may have
        // none. An input's later generations already add some (parse_index), so its generation 0
        // decides.
        if (!v2 && i > 0 && m.generations[0].end_file == m.generations[0].first_file) {
            issue(p, ErrorCode::invalid_argument,
                  "archive " + std::to_string(i + 1) +
                      (m.entries.empty()
                           ? " holds no files (only empty directories)"
                           : "'s first generation holds no files (only empty directories)") +
                      "; it can only come first",
                  i);
        }
        generations += m.generations.size();
        for (std::uint32_t g = 0; g < m.generations.size(); ++g) {
            p.parts.push_back({i, g});
        }
    }
    if (generations > solid::max_generations) {
        issue(p, ErrorCode::resource_limit,
              "the new archive would have " + std::to_string(generations) +
                  " generations, more than " + std::to_string(solid::max_generations));
    }
    if (!p.check.issues.empty()) {
        return;
    }
    p.wanted.resize(p.archives.size());
    if (auto r = assemble(p); !r) {
        issue(p, r.error().code, r.error().message);
        return;
    }
    // Empty directory lists merged; those that now hold something are dropped.
    if (v2) {
        for (const auto n : solid::settle_directories(p.index)) {
            issue(p, ErrorCode::invalid_argument,
                  "generation " + std::to_string(p.parts[n].generation) + " of archive " +
                      std::to_string(p.parts[n].input + 1) +
                      " would add nothing: it holds no files, and its empty directories are in "
                      "the archives before it",
                  p.parts[n].input);
        }
    } else {
        std::vector<std::string> candidates;
        std::vector<std::string_view> files;
        files.reserve(p.index.entries.size());
        for (const auto &e : p.index.entries) {
            files.emplace_back(e.path);
        }
        for (const auto &a : p.archives) {
            candidates.insert(candidates.end(), a.index.directories.begin(),
                              a.index.directories.end());
        }
        p.index.directories = solid::empty_directories(std::move(candidates), files);
    }
    if (p.index.entries.size() + p.index.directories.size() > max_archive_files) {
        issue(p, ErrorCode::resource_limit,
              "the new archive would have more than " + std::to_string(max_archive_files) +
                  " files and empty directories");
        return;
    }
    if (auto ok = solid::check_index_limits(p.index); !ok) {
        issue(p, ok.error().code, ok.error().message);
        return;
    }
    p.check.path_conflicts = exact_conflicts(p);
    if (p.check.path_conflicts > max_listed_conflicts) {
        issue(p, ErrorCode::output_conflict,
              std::to_string(p.check.path_conflicts - max_listed_conflicts) +
                  " more paths held by two archives");
    }
    if (p.check.path_conflicts == 0) {
        // Clashes an equal-path test cannot see: case, a file where another has a directory.
        if (auto ok = solid::check_paths(p.index); !ok) {
            issue(p, ErrorCode::output_conflict,
                  "the archives' paths clash: " + ok.error().message);
        }
    }
}

void plan_split(Plan &p, const std::filesystem::path &archive,
                std::span<const std::uint32_t> generations, const std::filesystem::path &output,
                std::stop_token stop) {
    if (generations.empty()) {
        issue(p, ErrorCode::invalid_argument, "no generation chosen");
    }
    check_output(p, output);
    if (!open_inputs(p, std::span{&archive, 1}, stop)) {
        return;
    }
    const auto &src = p.archives.front().index;
    const auto count = src.generations.size();
    std::vector<char> chosen(count, 0);
    for (const auto g : generations) {
        if (g >= count) {
            issue(p, ErrorCode::invalid_argument,
                  "generation " + std::to_string(g) + " does not exist (the archive has " +
                      std::to_string(count) + ")");
        } else if (chosen[g] != 0) {
            issue(p, ErrorCode::invalid_argument,
                  "generation " + std::to_string(g) + " given twice");
        } else {
            chosen[g] = 1;
        }
    }
    if (!p.check.issues.empty()) {
        return;
    }
    if (src.history) {
        // ADR-0035 §6.4: split of a history archive allows only a strict prefix 0,1,...,N-1.
        bool prefix = true;
        for (std::size_t i = 0; i < generations.size(); ++i) {
            if (generations[i] != i) {
                prefix = false;
                break;
            }
        }
        if (!prefix) {
            const auto err = solid::refuse_history_split_non_prefix();
            issue(p, err.code, err.message);
            return;
        }
    }
    for (std::uint32_t g = 0; g < count; ++g) {
        if (chosen[g] != 0) {
            p.parts.push_back({0, g});
        }
    }
    auto &wanted = p.wanted.emplace_back(src.frames.size(), 0);
    for (const auto &part : p.parts) {
        const auto &g = src.generations[part.generation];
        std::fill(wanted.begin() + static_cast<std::ptrdiff_t>(g.first_frame),
                  wanted.begin() + static_cast<std::ptrdiff_t>(g.end_frame), char{1});
    }
    if (auto r = assemble(p); !r) {
        issue(p, r.error().code, r.error().message);
        return;
    }
    // Version 2 says which addition brought which empty directory, so each takes its own along.
    const bool v2 = src.format == solid::format_version_2;
    if (!v2) {
        p.index.directories = p.parts.size() == count
                                  ? src.directories
                                  : solid::split_directories(p.index, src.directories);
    }
    if (!v2 && p.index.entries.empty() && p.index.directories.empty()) {
        issue(p, ErrorCode::invalid_argument,
              "the generations chosen hold no files and no empty directory would be kept");
    }
    // A part of a valid archive is within its limits; checked anyway, as for splice.
    if (auto ok = solid::check_index_limits(p.index); !ok) {
        issue(p, ok.error().code, ok.error().message);
    }
}

// Every generation of a version 2 archive as it is, only its content, or without its change log.
void plan_whole(Plan &p, const std::filesystem::path &archive, const std::filesystem::path &output,
                bool content_only, bool only_change_log, std::stop_token stop) {
    p.content_only = content_only;
    p.only_change_log = only_change_log;
    p.keep_change_log = !content_only && !only_change_log;
    check_output(p, output);
    if (!open_inputs(p, std::span{&archive, 1}, stop)) {
        return;
    }
    const auto &src = p.archives.front().index;
    if (src.format != solid::format_version_2) {
        if (only_change_log) {
            issue(p, ErrorCode::unsupported_feature,
                  "clearing the change log requires an archive of format version 2");
        } else {
            issue(p, ErrorCode::invalid_argument,
                  content_only
                      ? "an archive of format version 1 has nothing to strip: it is all content"
                      : "recovery data needs an archive of format version 2");
        }
        return;
    }
    if (only_change_log && src.history) {
        issue(p, ErrorCode::unsupported_feature,
              "a history archive has no change log to clear (use seedarc erase to remove files "
              "from history)");
        return;
    }
    for (std::uint32_t g = 0; g < src.generations.size(); ++g) {
        p.parts.push_back({0, g});
    }
    if (auto r = assemble(p); !r) {
        issue(p, r.error().code, r.error().message);
    }
}

GenerationsCheck checked(Plan &p) {
    if (p.check.issues.empty()) {
        report(p);
    }
    return std::move(p.check);
}

// The input again, alone; it must still be the archive that was planned. A change in a frame's
// bytes that leaves the index alone fails the CRC checks while decoding.
std::expected<solid::OpenedArchive, Error> reopen(const Plan &p, std::uint32_t input) {
    auto reopened = solid::open_with_password(p.paths[input], *p.password);
    const auto name = "archive " + std::to_string(input + 1);
    if (!reopened) {
        return std::unexpected(
            Error{reopened.error().code, name + ": " + reopened.error().message});
    }
    if (reopened->file.size != p.archives[input].size ||
        reopened->file.index != p.archives[input].index) {
        return std::unexpected(Error{ErrorCode::io_error, name + " changed after it was checked"});
    }
    return reopened;
}

// Version 2: every addition with its front tables and its own end, in order.
std::expected<std::uint64_t, Error>
write_additions(const Plan &p, solid::ArchiveOutput &out, std::optional<bool> padding,
                const solid::VisitFile &count, const solid::DecodeOptions &decode,
                solid::ProgressReporter &progress, const std::stop_token &stop) {
    const auto padded = [&](const Part &part) {
        const auto &before = p.padded[part.input];
        return padding.value_or(!before.empty() && before[part.generation] != 0);
    };
    if (p.seals()) {
        if (auto r = out.encrypt(p.reseal ? *p.new_password : std::string_view{**p.password},
                                 padded(p.parts.front()), p.index.additions.front().recovery,
                                 p.reseal ? p.with : solid::EncryptWith{p.cost});
            !r) {
            return std::unexpected(r.error());
        }
    }
    if (auto r = out.append(solid::header_v2()); !r) {
        return std::unexpected(r.error());
    }
    solid::Index m;
    m.format = solid::format_version_2;
    m.history = p.index.history;
    solid::AdditionWriter writer{solid::sink_of(out), m};
    std::size_t part = 0;
    for (std::uint32_t input = 0; input < p.archives.size(); ++input) {
        auto a = reopen(p, input);
        if (!a) {
            return std::unexpected(a.error());
        }
        std::vector<solid::AdditionCopy> parts;
        for (; part < p.parts.size() && p.parts[part].input == input; ++part) {
            solid::AdditionCopy copy_part;
            copy_part.generation = p.parts[part].generation;
            copy_part.directories = p.index.additions[part].directories;
            copy_part.content_only = p.content_only;
            copy_part.recovery = p.index.additions[part].recovery;
            copy_part.padded = padded(p.parts[part]);
            copy_part.keep_change_log = p.keep_change_log;
            copy_part.drop_added_time = p.only_change_log;
            parts.push_back(std::move(copy_part));
        }
        if (auto r = writer.copy(a->file, std::move(parts), count, stop, decode); !r) {
            return std::unexpected(r.error());
        }
    }
    progress.end();
    m.directories = p.index.directories;
    const auto as_planned = [&](const solid::Index &reread) -> std::expected<void, Error> {
        if (reread.history != p.index.history || reread.entries != p.index.entries ||
            reread.facts != p.index.facts) {
            return std::unexpected(
                Error{ErrorCode::integrity_error, "the new archive differs from its inputs"});
        }
        if (p.index.history) {
            if (reread.additions.size() != p.index.additions.size()) {
                return std::unexpected(
                    Error{ErrorCode::integrity_error, "the new archive differs from its inputs"});
            }
            for (std::size_t g = 0; g < reread.additions.size(); ++g) {
                if (reread.additions[g].deleted_files != p.index.additions[g].deleted_files ||
                    reread.additions[g].deleted_dirs != p.index.additions[g].deleted_dirs ||
                    reread.additions[g].refs != p.index.additions[g].refs) {
                    return std::unexpected(Error{ErrorCode::integrity_error,
                                                 "the new archive differs from its inputs"});
                }
            }
        }
        if ((p.content_only || p.only_change_log) &&
            !std::ranges::equal(reread.additions, p.archives.front().index.additions, {},
                                &solid::Addition::fingerprint, &solid::Addition::fingerprint)) {
            return std::unexpected(
                Error{ErrorCode::integrity_error, "the content fingerprint changed"});
        }
        if (!p.keep_change_log &&
            std::ranges::any_of(reread.additions,
                                [](const solid::Addition &a) { return !a.change_log.empty(); })) {
            return std::unexpected(Error{ErrorCode::integrity_error, "change log was not cleared"});
        }
        if (p.only_change_log &&
            std::ranges::any_of(reread.additions, [](const solid::Addition &a) {
                return a.added_time.has_value();
            })) {
            return std::unexpected(Error{ErrorCode::integrity_error, "added time was not cleared"});
        }
        return {};
    };
    return solid::finish_archive(out, m, as_planned, progress, stop);
}

std::expected<GenerationsSummary, Error> write(Plan &p, const std::filesystem::path &output,
                                               const GenerationsOptions &options,
                                               std::stop_token stop) {
    if (!p.check.issues.empty()) {
        const auto &first = p.check.issues.front();
        return std::unexpected(Error{first.code, first.message});
    }
    if (p.index.format != solid::format_version_2 && options.recovery) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "recovery data needs an archive of format version 2"});
    }
    if (!p.reseal) {
        if (auto ok = solid::check_encryption_options(p.encrypted, *p.password, options.padding);
            !ok) {
            return std::unexpected(ok.error());
        }
    }
    for (auto &a : p.index.additions) {
        const auto recovery =
            solid::choose_recovery(options.recovery, a.recovery, options.volume_size);
        if (!recovery) {
            return std::unexpected(recovery.error());
        }
        a.recovery = p.content_only ? solid::RecoverySetting{} : *recovery;
    }
    solid::ProgressReporter progress{options.on_progress};
    auto out = solid::ArchiveOutput::begin(output, options.volume_size, p.index.format);
    if (!out) {
        return std::unexpected(out.error());
    }
    auto &m = p.index;
    const auto done = [&](std::uint64_t archive_bytes) {
        report(p);
        GenerationsSummary s;
        s.generations = std::move(p.check.generations);
        s.files = p.check.files;
        s.empty_directories = p.check.empty_directories;
        s.frames = p.check.frames;
        s.archive_bytes = archive_bytes;
        s.volumes = out->volumes();
        s.input_archive_bytes = p.input_bytes;
        return s;
    };
    progress.begin(ProgressPhase::decoding, p.file_bytes, p.index.entries.size());
    const solid::VisitFile count = [&](const solid::Entry &, std::span<const std::byte> bytes,
                                       solid::Piece piece) -> std::expected<void, Error> {
        progress.add(bytes.size(), piece.last ? 1U : 0U);
        return {};
    };
    auto decode = solid::decode_options(options.jobs, options.memory_budget);
    decode.progress = &progress;
    if (m.format == solid::format_version_2) {
        const auto archive_bytes =
            write_additions(p, *out, options.padding, count, decode, progress, stop);
        if (!archive_bytes) {
            return std::unexpected(archive_bytes.error());
        }
        return done(*archive_bytes);
    }
    if (auto r = out->append(solid::header(m.trailer_level)); !r) {
        return std::unexpected(r.error());
    }
    // GEN records go out in order, each before its first frame (a generation without frames
    // before the next one's record or the trailer).
    std::size_t next_record = 0;
    const auto records_up_to = [&](std::size_t gen) -> std::expected<void, Error> {
        for (; next_record < m.generations.size() && next_record <= gen; ++next_record) {
            const auto &g = m.generations[next_record];
            if (out->bytes_written() != g.record_offset) {
                return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
            }
            if (auto r = out->append(solid::gen_record(g.body)); !r) {
                return r;
            }
        }
        return {};
    };
    std::size_t part = 0;
    for (std::uint32_t input = 0; input < p.archives.size(); ++input) {
        auto reopened = reopen(p, input);
        if (!reopened) {
            return std::unexpected(reopened.error());
        }
        auto &a = reopened->file;
        // new_gen[g]: the new generation of this input's generation g (only chosen ones are read).
        std::vector<std::uint32_t> new_gen(a.index.generations.size(), 0);
        for (; part < p.parts.size() && p.parts[part].input == input; ++part) {
            new_gen[p.parts[part].generation] = static_cast<std::uint32_t>(part);
        }
        const solid::VisitStored copy =
            [&](std::size_t f, std::span<const std::byte> stored) -> std::expected<void, Error> {
            const auto &old = a.index.frames[f];
            const auto n = new_gen[old.generation];
            if (auto r = records_up_to(n); !r) {
                return r;
            }
            const auto &gen = m.generations[n];
            const auto &frame =
                m.frames[gen.first_frame + (f - a.index.generations[old.generation].first_frame)];
            if (out->bytes_written() != frame.offset || stored.size() != frame.stored) {
                return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
            }
            return out->append(stored);
        };
        if (auto r = solid::visit_files(a, count, stop, copy, p.wanted[input], decode); !r) {
            return std::unexpected(r.error());
        }
    }
    if (auto r = records_up_to(std::numeric_limits<std::size_t>::max()); !r) {
        return std::unexpected(r.error());
    }
    if (out->bytes_written() != m.trailer_offset) {
        return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
    }
    progress.end();
    const auto archive_bytes = solid::finish_archive(*out, m, {}, progress, stop);
    if (!archive_bytes) {
        return std::unexpected(archive_bytes.error());
    }
    return done(*archive_bytes);
}

std::filesystem::path first_file(const std::filesystem::path &output,
                                 const GenerationsOptions &options) {
    return options.volume_size ? volume_path(output, 1) : output;
}

Error out_of_memory() {
    return {ErrorCode::resource_limit, "out of memory planning the new archive"};
}

Error limit(std::string what) { return {ErrorCode::resource_limit, std::move(what)}; }

// Version 2: the archive's empty directories, from what its additions list.
std::vector<std::string> all_directories(const solid::Index &m) {
    std::vector<std::string> candidates;
    std::vector<std::string_view> files;
    files.reserve(m.entries.size());
    for (const auto &e : m.entries) {
        files.emplace_back(e.path);
    }
    for (const auto &a : m.additions) {
        candidates.insert(candidates.end(), a.directories.begin(), a.directories.end());
    }
    return solid::empty_directories(std::move(candidates), files);
}
} // namespace

// Overwrites the first 16 bytes of a GEN body: its own offset, generation index, first file.
void solid::patch_body(std::vector<std::byte> &body, std::uint64_t offset, std::uint32_t generation,
                       std::uint32_t first_file) {
    std::vector<std::byte> head;
    solid::put(head, offset, 8);
    solid::put(head, generation, 4);
    solid::put(head, first_file, 4);
    std::ranges::copy(head, body.begin());
}

// The inputs' indexes are checked, so every range below lies within them; the sums across
// inputs are checked here.
std::expected<solid::Index, Error> solid::moved_index(std::span<const GenerationRef> parts) {
    if (parts.empty() || parts.size() > max_generations) {
        return std::unexpected(
            limit("an archive holds 1 to " + std::to_string(max_generations) + " generations"));
    }
    std::uint64_t entries = 0, frames = 0;
    for (const auto &part : parts) {
        const auto &g = part.index->generations[part.generation];
        entries += g.end_file - g.first_file;
        frames += g.end_frame - g.first_frame;
    }
    if (entries > max_archive_files) {
        return std::unexpected(limit("the new archive would have more than " +
                                     std::to_string(max_archive_files) + " files"));
    }
    if (frames > std::numeric_limits<std::uint32_t>::max()) {
        return std::unexpected(limit("too many frames for one archive"));
    }
    Index m;
    m.format = parts[0].index->format;
    m.history = parts[0].index->history;
    const bool v2 = m.format == format_version_2;
    m.generations.reserve(parts.size());
    m.entries.reserve(static_cast<std::size_t>(entries));
    m.frames.reserve(static_cast<std::size_t>(frames));
    std::uint64_t at = header_bytes;
    for (std::uint32_t n = 0; n < parts.size(); ++n) {
        const auto &src = *parts[n].index;
        const auto &old = src.generations[parts[n].generation];
        Generation gen = old; // recipe, grouping and body as they are
        gen.record_offset = at;
        gen.first_file = static_cast<std::uint32_t>(m.entries.size());
        gen.end_file = gen.first_file + (old.end_file - old.first_file);
        gen.first_frame = static_cast<std::uint32_t>(m.frames.size());
        gen.end_frame = gen.first_frame + (old.end_frame - old.first_frame);
        if (!v2) {
            patch_body(gen.body, at, n, gen.first_file);
        }
        auto data = checked_add(at, v2 ? 0 : record_overhead + gen.body.size());
        if (!data) {
            return std::unexpected(data.error());
        }
        // The old generation's frames lie back to back from its data start.
        const auto old_start = old.data_start();
        std::uint64_t span = 0;
        for (auto f = old.first_frame; f < old.end_frame; ++f) {
            auto frame = src.frames[f];
            frame.offset = *data + (v2 ? span : frame.offset - old_start);
            frame.generation = n;
            span += frame.stored; // within the input's size
            if (v2) {
                m.facts.push_back(src.facts[f]);
            }
            m.frames.push_back(frame);
        }
        for (auto i = old.first_file; i < old.end_file; ++i) {
            auto e = src.entries[i];
            e.frame = gen.first_frame + (e.frame - old.first_frame);
            m.entries.push_back(std::move(e));
        }
        auto next = checked_add(*data, span);
        if (!next) {
            return std::unexpected(next.error());
        }
        at = *next;
        m.generations.push_back(std::move(gen));
        if (v2) {
            m.additions.push_back(src.additions[parts[n].generation]);
        }
    }
    m.trailer_offset = at;
    m.trailer_level = trailer_level(m.generations.back().recipe);
    if (v2) {
        if (m.history) {
            auto snap = resolve_snapshot(m, static_cast<std::uint32_t>(m.generations.size() - 1));
            if (!snap) {
                return std::unexpected(snap.error());
            }
            m.directories = std::move(snap->empty_directories);
        } else {
            m.directories = all_directories(m);
        }
    }
    return m;
}

std::expected<GenerationsSummary, Error>
solid::reseal_archive(const std::filesystem::path &archive, const std::filesystem::path &output,
                      const std::optional<std::string> &password, const Resealing &to,
                      const ProgressCallback &on_progress, std::stop_token stop) {
    try {
        experimental::Plan p; // not solid::Plan
        p.password = &password;
        p.reseal = true;
        p.new_password = to.password;
        p.with = to.with;
        GenerationsOptions options;
        options.padding = to.padding;
        options.on_progress = on_progress;
        plan_whole(p, archive, output, false, false, stop);
        return write(p, output, options, std::move(stop));
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}

std::vector<std::uint32_t> solid::settle_directories(Index &moved) {
    std::set<std::string_view> files, directories; // views into `moved`
    const auto below = [](const std::set<std::string_view> &all, const std::string &under) {
        const auto it = all.lower_bound(under);
        return it != all.end() && it->starts_with(under);
    };
    std::vector<std::uint32_t> nothing;
    for (std::uint32_t n = 0; n < moved.generations.size(); ++n) {
        const auto &gen = moved.generations[n];
        for (auto i = gen.first_file; i < gen.end_file; ++i) {
            files.insert(moved.entries[i].path);
        }
        auto &own = moved.additions[n].directories;
        // Its own list has no directory above another. A file of the same name stays a clash.
        std::erase_if(own, [&](const std::string &d) {
            const auto under = d + "/";
            return directories.contains(d) || below(directories, under) || below(files, under);
        });
        directories.insert(own.begin(), own.end());
        if (n > 0 && gen.first_file == gen.end_file && own.empty()) {
            nothing.push_back(n);
        }
    }
    moved.directories = all_directories(moved);
    return nothing;
}

std::vector<std::string> solid::split_directories(const Index &moved,
                                                  std::span<const std::string> recorded) {
    std::set<std::string_view> tops; // views into `moved`
    for (const auto &e : moved.entries) {
        const auto slash = e.path.find('/');
        if (slash != std::string::npos) {
            tops.insert(std::string_view{e.path}.substr(0, slash));
        }
    }
    std::vector<std::string> kept;
    for (const auto &d : recorded) {
        const auto slash = d.find('/');
        if (slash != std::string::npos && tops.contains(std::string_view{d}.substr(0, slash))) {
            kept.push_back(d);
        }
    }
    return kept;
}

GenerationsCheck check_splice(std::span<const std::filesystem::path> archives,
                              const std::filesystem::path &output, std::stop_token stop,
                              const std::optional<std::string> &password) {
    try {
        Plan p;
        p.password = &password;
        plan_splice(p, archives, output, stop);
        return checked(p);
    } catch (const std::bad_alloc &) {
        GenerationsCheck c;
        c.issues.push_back({ErrorCode::resource_limit, out_of_memory().message, std::nullopt});
        return c;
    }
}

GenerationsCheck check_split(const std::filesystem::path &archive,
                             std::span<const std::uint32_t> generations,
                             const std::filesystem::path &output, std::stop_token stop,
                             const std::optional<std::string> &password) {
    try {
        Plan p;
        p.password = &password;
        plan_split(p, archive, generations, output, stop);
        return checked(p);
    } catch (const std::bad_alloc &) {
        GenerationsCheck c;
        c.issues.push_back({ErrorCode::resource_limit, out_of_memory().message, std::nullopt});
        return c;
    }
}

std::expected<SpliceSummary, Error> splice_archives(std::span<const std::filesystem::path> archives,
                                                    const std::filesystem::path &output,
                                                    const SpliceOptions &options,
                                                    std::stop_token stop) {
    try {
        Plan p;
        p.password = &options.password;
        plan_splice(p, archives, first_file(output, options), stop);
        return write(p, output, options, stop);
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}

std::expected<SplitSummary, Error> split_archive(const std::filesystem::path &archive,
                                                 std::span<const std::uint32_t> generations,
                                                 const std::filesystem::path &output,
                                                 const SplitOptions &options,
                                                 std::stop_token stop) {
    try {
        Plan p;
        p.password = &options.password;
        plan_split(p, archive, generations, first_file(output, options), stop);
        return write(p, output, options, stop);
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}

GenerationsCheck check_strip(const std::filesystem::path &archive,
                             const std::filesystem::path &output, std::stop_token stop,
                             const std::optional<std::string> &password) {
    StripOptions options;
    options.password = password;
    return check_strip(archive, output, options, std::move(stop));
}

GenerationsCheck check_strip(const std::filesystem::path &archive,
                             const std::filesystem::path &output, const StripOptions &options,
                             std::stop_token stop) {
    try {
        Plan p;
        p.password = &options.password;
        plan_whole(p, archive, first_file(output, options), !options.only_change_log,
                   options.only_change_log, stop);
        return checked(p);
    } catch (const std::bad_alloc &) {
        GenerationsCheck c;
        c.issues.push_back({ErrorCode::resource_limit, out_of_memory().message, std::nullopt});
        return c;
    }
}

std::expected<StripSummary, Error> strip_archive(const std::filesystem::path &archive,
                                                 const std::filesystem::path &output,
                                                 const StripOptions &options,
                                                 std::stop_token stop) {
    try {
        Plan p;
        p.password = &options.password;
        plan_whole(p, archive, first_file(output, options), !options.only_change_log,
                   options.only_change_log, stop);
        return write(p, output, options, stop);
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}

GenerationsCheck check_protect(const std::filesystem::path &archive,
                               const std::filesystem::path &output, std::stop_token stop,
                               const std::optional<std::string> &password) {
    try {
        Plan p;
        p.password = &password;
        plan_whole(p, archive, output, false, false, stop);
        return checked(p);
    } catch (const std::bad_alloc &) {
        GenerationsCheck c;
        c.issues.push_back({ErrorCode::resource_limit, out_of_memory().message, std::nullopt});
        return c;
    }
}

std::expected<GenerationsSummary, Error> protect_archive(const std::filesystem::path &archive,
                                                         const std::filesystem::path &output,
                                                         const GenerationsOptions &options,
                                                         std::stop_token stop) {
    if (!options.recovery) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "protecting an archive needs a recovery setting"});
    }
    try {
        Plan p;
        p.password = &options.password;
        plan_whole(p, archive, first_file(output, options), false, false, stop);
        return write(p, output, options, stop);
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}
} // namespace seedarc::experimental
