// SPDX-License-Identifier: GPL-3.0-or-later
// snapshot_tree (ADR-0035): create generation 0 of a history archive or append an incremental
// snapshot in place (single-file or volumes, plain or encrypted, with optional recovery data).
// Implements H1 (mtime+size with 3 s FAT/exFAT racy window, 100 ns comparison normalization,
// clock-rollback / missing-T_prev full-content fallback, read-error-never-deletes, self-exclusion),
// H2 (net-deletion mass-delete guard), H3 (batched single-decode byte-for-byte cross-generation
// whole-file references with TOCTOU re-verification), H4 (900/1000/1024-gen warnings & limit),
// and H5 (large-file re-storage warning).

#include "codec/crypto.hpp"
#include "filesystem/append_file.hpp"
#include "filesystem/input_tree.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/append_marker.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/encryption.hpp"
#include "solid/history.hpp"
#include "solid/input_source.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/recipe.hpp"
#include "solid/recovery.hpp"
#include "solid/snapshot_internal.hpp"
#include "solid/volumes.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace seedarc::experimental {
namespace {
using internal::AppendFile;
using internal::DirectoryCache;
using internal::InputEntry;
using internal::InputTree;
using solid::AppendMarker;
using solid::CrossRef;
using solid::Index;

constexpr std::int64_t racy_window_ns = 3'000'000'000LL; // 3 s (covers FAT/exFAT 2 s granularity)
constexpr std::uint64_t large_replace_warn_bytes = std::uint64_t{4} << 20; // 4 MiB
constexpr std::uint64_t large_accum_warn_bytes = std::uint64_t{16} << 20;  // 16 MiB
constexpr std::uint32_t gen_soft_warn = 900;
constexpr std::uint32_t gen_strong_warn = 1000;

std::int64_t system_now_ns() noexcept {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
}

// Rounds `t` down towards -infinity to a multiple of `step` (same semantics as solid_archive.cpp).
std::int64_t floor_time(std::int64_t t, std::uint32_t step) noexcept {
    const std::int64_t s = step;
    const auto below = ((t % s) + s) % s;
    if (t < std::numeric_limits<std::int64_t>::min() + below) {
        return t + (s - below);
    }
    return t - below;
}

std::int64_t floor_100ns(std::int64_t t) noexcept { return floor_time(t, 100); }

std::expected<std::filesystem::path, Error> absolute_path(const std::filesystem::path &p) {
    std::error_code ec;
    auto abs = std::filesystem::absolute(p, ec);
    if (ec || !abs.has_filename() || !abs.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid archive path"});
    }
    return abs;
}

bool path_exists(const std::filesystem::path &p) noexcept {
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(p, ec);
    return !ec && st.type() != std::filesystem::file_type::not_found;
}

bool path_inside_dir(const std::filesystem::path &candidate, const std::filesystem::path &dir) {
    std::error_code ec1, ec2;
    const auto c = std::filesystem::weakly_canonical(candidate, ec1);
    const auto d = std::filesystem::weakly_canonical(dir, ec2);
    if (ec1 || ec2) {
        return false;
    }
    auto ci = c.begin();
    for (auto di = d.begin(); di != d.end(); ++di, ++ci) {
        if (ci == c.end() || *ci != *di) {
            return false;
        }
    }
    return ci != c.end();
}

std::expected<std::optional<std::int64_t>, Error> resolve_added_time(const SnapshotOptions &options,
                                                                     std::int64_t t_now) {
    switch (options.added_time_mode) {
    case SnapshotAddedTimeMode::now:
        return t_now;
    case SnapshotAddedTimeMode::off:
        return std::nullopt;
    case SnapshotAddedTimeMode::explicit_utc:
        if (!options.explicit_added_time) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "--added-time requires a UTC timestamp"});
        }
        if (*options.explicit_added_time > t_now) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument,
                      "--added-time cannot be later than the current system time"});
        }
        return *options.explicit_added_time;
    }
    return std::unexpected(Error{ErrorCode::invalid_argument, "invalid added_time_mode"});
}

// Physical content identity of a stored entry in an earlier generation: entries sharing the same
// PhysKey hold identical bytes (ADR-0008 intra-gen dedup aliases share frame & frame_offset).
struct PhysKey {
    std::uint32_t gen = 0;
    std::uint32_t frame = 0;
    std::uint64_t frame_offset = 0;
    std::uint64_t size = 0;
    bool operator==(const PhysKey &) const = default;
    auto operator<=>(const PhysKey &) const = default;
};

struct Candidate {
    std::uint32_t gen = 0;
    std::uint32_t entry_idx = 0;    // 0-based within gen
    std::uint32_t global_entry = 0; // index into Index::entries
    std::uint32_t crc = 0;
    PhysKey phys;
};

// Re-checks that `entry` still has the exact same ObjectId, size, and last_write on disk.
std::expected<void, Error> verify_entry_unchanged(const InputTree &tree, const InputEntry &entry,
                                                  DirectoryCache &cache) {
    auto opened = tree.open_file(entry, &cache);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    if (auto ok = opened->confirm_same_metadata(); !ok) {
        return std::unexpected(
            Error{ErrorCode::io_error, "source file changed during snapshot: " + entry.path});
    }
    return {};
}

// Computes CRC32C of `entry` by streaming in 1 MiB chunks and confirms unchanged metadata.
std::expected<std::uint32_t, Error> hash_disk_file(const InputTree &tree, const InputEntry &entry,
                                                   DirectoryCache &cache,
                                                   std::vector<std::byte> &buf,
                                                   const std::stop_token &stop) {
    if (entry.size == 0) {
        if (auto ok = verify_entry_unchanged(tree, entry, cache); !ok) {
            return std::unexpected(ok.error());
        }
        return 0U;
    }
    auto file = tree.open_file(entry, &cache);
    if (!file) {
        return std::unexpected(file.error());
    }
    Crc32c c;
    std::uint64_t left = entry.size;
    while (left > 0) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "snapshot cancelled"});
        }
        const auto take = static_cast<std::size_t>(std::min<std::uint64_t>(left, buf.size()));
        const auto got = file->read(std::span{buf}.first(take));
        if (!got) {
            return std::unexpected(got.error());
        }
        if (*got == 0) {
            return std::unexpected(
                Error{ErrorCode::io_error, "source file shrank during snapshot: " + entry.path});
        }
        c.update(std::span{buf}.first(*got));
        left -= *got;
    }
    if (auto ok = file->confirm_unchanged(); !ok) {
        return std::unexpected(
            Error{ErrorCode::io_error, "source file changed during snapshot: " + entry.path});
    }
    return c.value();
}

// Compares a disk file slice [offset, offset + expected.size()) byte-for-byte with `expected`.
std::expected<bool, Error> compare_disk_slice(const InputTree &tree, const InputEntry &entry,
                                              std::uint64_t offset,
                                              std::span<const std::byte> expected, bool is_last,
                                              DirectoryCache &cache, std::vector<std::byte> &buf,
                                              const std::stop_token &stop) {
    if (offset > entry.size || expected.size() > entry.size - offset) {
        return false;
    }
    auto file = tree.open_file(entry, &cache);
    if (!file) {
        return std::unexpected(file.error());
    }
    if (offset != 0) {
        if (auto s = file->seek(offset); !s) {
            return std::unexpected(s.error());
        }
    }
    std::size_t pos = 0;
    while (pos < expected.size()) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "snapshot cancelled"});
        }
        const auto take = std::min(buf.size(), expected.size() - pos);
        const auto got = file->read(std::span{buf}.first(take));
        if (!got) {
            return std::unexpected(got.error());
        }
        if (*got == 0) {
            return std::unexpected(
                Error{ErrorCode::io_error, "source file shrank during snapshot: " + entry.path});
        }
        if (!std::ranges::equal(std::span{buf}.first(*got), expected.subspan(pos, *got))) {
            return false;
        }
        pos += *got;
    }
    if (auto ok = is_last ? file->confirm_unchanged() : file->confirm_same_metadata(); !ok) {
        return std::unexpected(
            Error{ErrorCode::io_error, "source file changed during snapshot: " + entry.path});
    }
    return true;
}

// ---- single-file in-place helpers (mirroring append_in_place.cpp) ----------------------------
std::expected<bool, Error> require_version_2(const AppendFile &file) {
    if (file.size() >= solid::header_bytes) {
        const auto head = file.read(0, solid::header_bytes);
        if (!head) {
            return std::unexpected(head.error());
        }
        if (solid::is_encrypted(*head)) {
            return true;
        }
        if (solid::is_version_2(*head)) {
            return false;
        }
    }
    return std::unexpected(Error{ErrorCode::unsupported_feature,
                                 "snapshot requires an archive of format version 2 with history"});
}

solid::ReadAt reader_of_append(const AppendFile &file) {
    return [&file](std::uint64_t offset, std::uint64_t bytes) { return file.read(offset, bytes); };
}

struct FileContents {
    std::vector<solid::AdditionEnd> ends;
    std::optional<Index> index;
    std::optional<solid::EncryptedArchive> encrypted;
};

std::expected<FileContents, Error> contents_at(const AppendFile &file, std::uint64_t size,
                                               bool encrypted) {
    if (size > file.size()) {
        return std::unexpected(
            Error{ErrorCode::malformed_archive, "the archive is shorter than before"});
    }
    try {
        FileContents c;
        if (encrypted) {
            auto e = solid::EncryptedArchive::open(reader_of_append(file), size);
            if (!e) {
                return std::unexpected(e.error());
            }
            c.ends = solid::ends_of(*e);
            c.encrypted = std::move(*e);
            return c;
        }
        auto index = solid::read_index_v2(reader_of_append(file), size);
        if (!index) {
            return std::unexpected(index.error());
        }
        c.ends = solid::ends_of(*index);
        c.index = std::move(*index);
        return c;
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory reading the index"});
    }
}

class SnapshotTransaction {
  public:
    SnapshotTransaction(AppendFile &file, const std::filesystem::path &archive,
                        const AppendMarker &marker)
        : file_(file), archive_(archive), marker_(marker) {}
    SnapshotTransaction(const SnapshotTransaction &) = delete;
    SnapshotTransaction &operator=(const SnapshotTransaction &) = delete;
    ~SnapshotTransaction() {
        try {
            (void)roll_back();
        } catch (...) {
        }
    }

    std::expected<void, Error> begin() {
        if (auto r = solid::write_marker(solid::marker_path(archive_), marker_); !r) {
            return r;
        }
        active_ = true;
        return {};
    }

    std::unexpected<Error> undo(Error why) {
        if (auto r = roll_back(); !r) {
            why.message += "; and undoing it failed (" + r.error().message +
                           "): the archive still reads as before, and recovering it (seedarc "
                           "recover) removes the rest";
        }
        return std::unexpected(std::move(why));
    }

    std::string finish() {
        active_ = false;
        const auto r = solid::remove_marker(solid::marker_path(archive_));
        return r ? std::string{} : "the append marker could not be removed: " + r.error().message;
    }

  private:
    std::expected<void, Error> roll_back() {
        if (!active_) {
            return {};
        }
        active_ = false;
        if (auto r = file_.truncate(marker_.size); !r) {
            return r;
        }
        return solid::remove_marker(solid::marker_path(archive_));
    }

    AppendFile &file_;
    const std::filesystem::path &archive_;
    AppendMarker marker_;
    bool active_ = false;
};

solid::ArchiveSink plain_sink(AppendFile &file, const std::filesystem::path &path) {
    return {[&file] { return file.size(); },
            [&file](std::span<const std::byte> bytes) { return file.append(bytes); },
            reader_of_append(file),
            [&path]() -> std::expected<SafeOutputFile, Error> {
                const auto directory = SafeOutputDirectory::open_existing(path.parent_path());
                return directory ? directory->begin_file(solid::scratch_name)
                                 : std::unexpected(directory.error());
            }};
}

class SealedSnapshotSink {
  public:
    static std::expected<SealedSnapshotSink, Error> make(AppendFile &file,
                                                         const solid::EncryptedArchive &before,
                                                         bool padded,
                                                         const solid::RecoverySetting &recovery) {
        auto e = before.continue_with(
            [&file](std::span<const std::byte> bytes) { return file.append(bytes); },
            codec::random_bytes);
        if (!e) {
            return std::unexpected(e.error());
        }
        if (auto r = e->begin_addition(padded, recovery); !r) {
            return std::unexpected(r.error());
        }
        return SealedSnapshotSink{std::move(*e), before.size()};
    }

    solid::ArchiveSink sink(AppendFile &file, const std::filesystem::path &path) {
        solid::ArchiveSink s;
        s.bytes_written = [this] { return at_; };
        s.append = [this](std::span<const std::byte> bytes) {
            auto r = encryptor_.append(bytes);
            at_ += r ? bytes.size() : 0;
            return r;
        };
        s.end_addition = [this, &file, &path](const std::stop_token &stop) {
            return encryptor_.end_addition(
                [&](const solid::Encryptor::OuterEnd &end) -> std::expected<void, Error> {
                    if (end.recovery) {
                        recovery_bytes_ = end.recovery->segment_bytes();
                        if (auto r = solid::write_recovery(plain_sink(file, path), *end.recovery,
                                                           end.mark, stop);
                            !r) {
                            return r;
                        }
                    }
                    return file.flush();
                });
        };
        s.sealed = true;
        return s;
    }

    [[nodiscard]] std::uint64_t recovery_bytes() const noexcept { return recovery_bytes_; }

  private:
    SealedSnapshotSink(solid::Encryptor encryptor, std::uint64_t at)
        : encryptor_(std::move(encryptor)), at_(at) {}
    solid::Encryptor encryptor_;
    std::uint64_t at_;
    std::uint64_t recovery_bytes_ = 0;
};

struct VolumeContents {
    solid::AnyArchive archive;
    std::uint64_t size = 0;
    std::vector<solid::AdditionEnd> ends;
    [[nodiscard]] const solid::VolumeSet &volumes() const {
        return archive.locked ? *archive.locked->outer.volumes : *archive.plain->volumes;
    }
};

std::expected<VolumeContents, Error> volume_contents(const std::filesystem::path &archive) {
    auto a = solid::open_any_volumes(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    const auto size = a->locked ? a->locked->size : a->plain->size;
    auto ends = a->locked ? solid::ends_of(a->locked->archive) : solid::ends_of(a->plain->index);
    return VolumeContents{std::move(*a), size, std::move(ends)};
}

// Validates common options for incremental snapshot (everything except check_append's history
// block).
std::expected<solid::Recipe, Error>
check_snapshot_options(const Index &before, const PackOptions &options, bool encrypted) {
    if (!before.history || before.format != solid::format_version_2) {
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "snapshot requires a format version 2 history archive (use "
                                     "seedarc append for non-history archives)"});
    }
    if (before.generations.size() >= solid::max_generations) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "the archive has reached the " +
                                         std::to_string(solid::max_generations) +
                                         "-snapshot limit; consolidate with --keep-latest or "
                                         "--keep-last N"});
    }
    if (!options.into.empty()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "snapshot does not support --into"});
    }
    if (options.max_files == 0 || options.max_files > max_archive_files) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument,
                  "max_files must be between 1 and " + std::to_string(max_archive_files)});
    }
    if (options.time_resolution_ns != default_time_resolution_ns &&
        options.time_resolution_ns != exact_time_resolution_ns) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "time_resolution_ns must be 100 (the default) or 1"});
    }
    if (!solid::valid_note(options.note)) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "the note must be UTF-8 of at most " +
                                         std::to_string(solid::max_note_bytes) + " bytes"});
    }
    if (auto ok = solid::check_encryption_options(encrypted, options.password, options.padding);
        !ok) {
        return std::unexpected(ok.error());
    }
    const auto chosen = options.recipe.empty() ? std::optional{before.generations.back().recipe}
                                               : solid::parse_recipe(options.recipe, before.format);
    if (!chosen) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a solid recipe (canonical text or 0x Seed value)"});
    }
    return solid::with_small_blocks(*chosen, options, before.format);
}

// Core incremental planning + writing driver shared by single-file and volume history archives.
struct PlannedDelta {
    bool unchanged = false;
    bool clock_fallback = false;
    std::string fallback_reason;
    std::uint64_t skipped_self = 0;
    std::uint64_t net_deleted_files = 0;
    std::vector<std::string> warnings;

    solid::Listing full_listing;          // keeps InputTree alive for TOCTOU + encoding
    std::vector<InputEntry> stored_files; // subset to compress & store in this generation
    std::vector<std::uint32_t> stored_owner;
    std::vector<std::size_t> ref_disk_indices; // indices into full_listing.files for TOCTOU check
    std::vector<CrossRef> refs;
    std::vector<std::string> added_dirs;
    std::vector<std::string> deleted_files;
    std::vector<std::string> deleted_dirs;
    std::uint64_t stored_input_bytes = 0;
};

std::expected<PlannedDelta, Error>
plan_incremental(solid::ArchiveFile &archive_file, const std::filesystem::path &folder,
                 const SnapshotOptions &options, std::int64_t t_now,
                 std::span<const ObjectId> skip_ids,
                 std::span<const std::filesystem::path> skip_paths, std::stop_token stop) {
    const auto &before = archive_file.index;
    const auto prev_gen = static_cast<std::uint32_t>(before.generations.size() - 1);
    auto prev_snap = solid::resolve_snapshot(before, prev_gen);
    if (!prev_snap) {
        return std::unexpected(prev_snap.error());
    }

    PlannedDelta plan;

    // Step 1: Enumerate `folder`. Any scan / open / stat / symlink / permission error immediately
    // fails the whole snapshot without touching the archive (ADR-0035 §5.1 #1).
    auto listing =
        solid::list_input(std::span{&folder, 1}, skip_ids.empty() ? nullptr : &skip_ids[0],
                          options.pack.max_files, stop);
    if (!listing) {
        return std::unexpected(listing.error());
    }
    if (listing->trees.empty() || !listing->trees[0].is_directory()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "snapshot requires a folder (directory)"});
    }

    // Count & filter self-excluded items (archive file(s), volumes, and append marker).
    std::set<std::string> skip_rel_paths;
    {
        std::error_code ec_f;
        const auto canon_folder = std::filesystem::weakly_canonical(folder, ec_f);
        for (const auto &sp : skip_paths) {
            if (path_exists(sp) && path_inside_dir(sp, folder)) {
                ++plan.skipped_self;
                std::error_code ec_r;
                const auto rel = std::filesystem::relative(
                    std::filesystem::weakly_canonical(sp, ec_r), canon_folder, ec_r);
                if (!ec_r && !rel.empty()) {
                    const auto u = rel.generic_u8string();
                    skip_rel_paths.emplace(reinterpret_cast<const char *>(u.data()), u.size());
                }
            }
        }
    }
    // Filter remaining skip_ids[1..] (extra volumes) and skip_rel_paths (e.g., marker file).
    {
        std::size_t kept = 0;
        for (std::size_t i = 0; i < listing->files.size(); ++i) {
            const bool skip_by_id =
                skip_ids.size() > 1 && std::ranges::contains(skip_ids, listing->files[i].id);
            const bool skip_by_path = skip_rel_paths.contains(listing->files[i].path);
            if (skip_by_id || skip_by_path) {
                continue;
            }
            if (kept != i) {
                listing->files[kept] = std::move(listing->files[i]);
                listing->owner[kept] = listing->owner[i];
            }
            ++kept;
        }
        listing->files.resize(kept);
        listing->owner.resize(kept);
    }

    // Build maps of previous snapshot state.
    std::unordered_map<std::string_view, const solid::LiveFile *> prev_files;
    prev_files.reserve(prev_snap->files.size());
    for (const auto &lf : prev_snap->files) {
        prev_files.emplace(lf.path, &lf);
    }
    std::unordered_set<std::string_view> prev_dirs;
    prev_dirs.reserve(prev_snap->empty_directories.size());
    for (const auto &d : prev_snap->empty_directories) {
        prev_dirs.insert(d);
    }

    // Step 2: Check T_prev & clock rollback / missing fallback (ADR-0035 §5.1 #3).
    bool force_check_content = options.check_content;
    const auto t_prev = before.additions.back().added_time;
    if (options.check_content) {
        // Everything is compared anyway.
    } else if (!t_prev.has_value()) {
        force_check_content = true;
        plan.clock_fallback = true;
        plan.fallback_reason = "previous snapshot has no added_time; checking all file contents";
    } else if (*t_prev > t_now) {
        force_check_content = true;
        plan.clock_fallback = true;
        plan.fallback_reason = "previous snapshot added_time is later than current system clock "
                               "(clock moved backwards); checking all file contents";
    }
    const std::int64_t racy_cutoff =
        t_prev.has_value() ? (*t_prev > std::numeric_limits<std::int64_t>::min() + racy_window_ns
                                  ? *t_prev - racy_window_ns
                                  : std::numeric_limits<std::int64_t>::min())
                           : std::numeric_limits<std::int64_t>::min();

    // Build H3 candidate lookup by size over all earlier stored entries (earliest gen, smallest
    // entry_idx first; deduplicated per physical (gen, frame, frame_offset, size)).
    std::unordered_map<std::uint64_t, std::vector<Candidate>> by_size;
    {
        std::set<PhysKey> seen_phys;
        for (std::uint32_t g = 0; g < before.generations.size(); ++g) {
            const auto &gen = before.generations[g];
            const auto count = gen.end_file - gen.first_file;
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto global = gen.first_file + i;
                const auto &e = before.entries[global];
                const PhysKey pk{g, e.frame, e.frame_offset, e.size};
                if (!seen_phys.insert(pk).second) {
                    continue;
                }
                by_size[e.size].push_back(Candidate{g, i, global, e.crc, pk});
            }
        }
    }

    // Step 3: Fast-skip vs needs-check classification + (size, CRC32C) filtering.
    enum class Decision : std::uint8_t { unchanged, store_new, compare, ref_zero };
    const std::size_t n_disk = listing->files.size();
    std::vector<Decision> decisions(n_disk, Decision::unchanged);
    std::vector<std::uint32_t> disk_crcs(n_disk, 0);
    std::vector<std::int64_t> disk_mt_raw(n_disk, 0);
    std::vector<std::int64_t> disk_mt_rec(n_disk, 0);
    std::vector<std::vector<const Candidate *>> file_candidates(n_disk);

    DirectoryCache dir_cache;
    std::vector<std::byte> io_buf(solid::read_chunk);

    struct CompareJob {
        std::size_t disk_idx = 0;
        const Candidate *cand = nullptr;
        bool ok = true;
        bool matched = false;
        std::uint64_t next_offset = 0;
    };
    std::vector<CompareJob> jobs;
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> jobs_by_global_entry;
    std::vector<char> wanted_frames(before.frames.size(), 0);
    bool need_decode = false;

    for (std::size_t i = 0; i < n_disk; ++i) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "snapshot cancelled"});
        }
        const auto &f = listing->files[i];
        const auto mt_raw = internal::unix_nanoseconds(f);
        const auto mt_rec = floor_time(mt_raw, options.pack.time_resolution_ns);
        const auto mt100 = floor_100ns(mt_raw);
        disk_mt_raw[i] = mt_raw;
        disk_mt_rec[i] = mt_rec;

        const auto pit = prev_files.find(f.path);
        if (!force_check_content && pit != prev_files.end() && f.size == pit->second->size &&
            mt100 == floor_100ns(pit->second->modified) && mt_raw < racy_cutoff) {
            decisions[i] = Decision::unchanged;
            continue;
        }

        // Needs check: filter by size first.
        const auto sit = by_size.find(f.size);
        if (sit == by_size.end()) {
            decisions[i] = Decision::store_new;
            continue;
        }
        // Compute streaming CRC32C on disk.
        const auto crc = hash_disk_file(listing->trees[0], f, dir_cache, io_buf, stop);
        if (!crc) {
            return std::unexpected(crc.error());
        }
        disk_crcs[i] = *crc;
        for (const auto &cand : sit->second) {
            if (cand.crc == *crc) {
                file_candidates[i].push_back(&cand);
            }
        }
        if (file_candidates[i].empty()) {
            decisions[i] = Decision::store_new;
            continue;
        }
        if (f.size == 0) {
            // 0-byte content matches trivially without decoding any frame.
            decisions[i] = Decision::ref_zero;
            continue;
        }
        decisions[i] = Decision::compare;
        for (const auto *cand : file_candidates[i]) {
            const auto jid = jobs.size();
            jobs.push_back(CompareJob{i, cand, true, false, 0});
            jobs_by_global_entry[cand->global_entry].push_back(jid);
            const auto &ae = before.entries[cand->global_entry];
            std::fill_n(wanted_frames.begin() + ae.frame, ae.frames, char{1});
            need_decode = true;
        }
    }

    // Step 4: Batched single-decode-per-frame literal byte-for-byte comparison (ADR-0035 §5.2).
    if (need_decode) {
        const auto decode_threads =
            std::clamp<std::size_t>(options.pack.jobs.value_or(std::min<unsigned>(
                                        std::max(1U, std::thread::hardware_concurrency()), 8U)),
                                    1, solid::max_decode_jobs);
        const auto decode_opts = solid::decode_options(decode_threads, options.pack.memory_budget);
        const auto *first_entry = before.entries.data();
        auto visited = solid::visit_files(
            archive_file,
            [&](const solid::Entry &ae, std::span<const std::byte> piece_bytes,
                solid::Piece piece) -> std::expected<void, Error> {
                const auto ge = static_cast<std::uint32_t>(&ae - first_entry);
                const auto it = jobs_by_global_entry.find(ge);
                if (it == jobs_by_global_entry.end()) {
                    return {};
                }
                for (const auto jid : it->second) {
                    auto &job = jobs[jid];
                    if (!job.ok) {
                        continue;
                    }
                    if (piece.offset != job.next_offset) {
                        job.ok = false;
                        continue;
                    }
                    const auto &df = listing->files[job.disk_idx];
                    const auto eq =
                        compare_disk_slice(listing->trees[0], df, piece.offset, piece_bytes,
                                           piece.last, dir_cache, io_buf, stop);
                    if (!eq) {
                        return std::unexpected(eq.error());
                    }
                    if (!*eq) {
                        job.ok = false;
                        continue;
                    }
                    job.next_offset += piece_bytes.size();
                    if (piece.last && job.next_offset == df.size) {
                        job.matched = true;
                    }
                }
                return {};
            },
            stop, {}, wanted_frames, decode_opts);
        if (!visited) {
            return std::unexpected(visited.error());
        }
    }

    // Collect matched candidates per disk file.
    std::vector<std::vector<const Candidate *>> matched(n_disk);
    for (const auto &job : jobs) {
        if (job.matched) {
            matched[job.disk_idx].push_back(job.cand);
        }
    }

    // Step 5: Finalize per-file disposition (unchanged / H3 ref / store_new) & collect content
    // identities for mass-deletion net_deleted check.
    std::set<PhysKey> put_phys_keys;
    bool put_has_zero_byte = false;

    for (std::size_t i = 0; i < n_disk; ++i) {
        if (decisions[i] == Decision::unchanged) {
            continue;
        }
        const auto &f = listing->files[i];
        const auto pit = prev_files.find(f.path);
        const auto mt100 = floor_100ns(disk_mt_raw[i]);
        const auto mt_rec = disk_mt_rec[i];

        if (decisions[i] == Decision::ref_zero ||
            (decisions[i] == Decision::compare && !matched[i].empty())) {
            const auto &matches =
                decisions[i] == Decision::ref_zero ? file_candidates[i] : matched[i];
            // Pick earliest generation, smallest entry_idx (ADR-0035 §5.2 #1).
            const Candidate *best = matches[0];
            for (const auto *c : matches) {
                if (c->gen < best->gen || (c->gen == best->gen && c->entry_idx < best->entry_idx)) {
                    best = c;
                }
            }
            // Check if disk content is identical to prev_files[f.path].
            bool same_as_prev = false;
            if (pit != prev_files.end()) {
                const auto &pe = before.entries[pit->second->global_entry];
                const PhysKey prev_pk{pit->second->source_gen, pe.frame, pe.frame_offset, pe.size};
                for (const auto *c : matches) {
                    if (c->phys == prev_pk) {
                        same_as_prev = true;
                        break;
                    }
                }
            }
            if (same_as_prev) {
                if (mt100 == floor_100ns(pit->second->modified)) {
                    // Content and 100ns-rounded mtime both match: unchanged.
                    continue;
                }
                if (mt_rec == pit->second->modified && best->gen == pit->second->source_gen &&
                    best->entry_idx == pit->second->source_entry) {
                    // Would produce a forbidden no-op H3 ref: treat as unchanged.
                    continue;
                }
            }
            CrossRef ref;
            ref.path = f.path;
            ref.modified = mt_rec;
            ref.target_gen = best->gen;
            ref.target_entry = best->entry_idx;
            ref.size = f.size;
            ref.crc = disk_crcs[i];
            plan.refs.push_back(std::move(ref));
            plan.ref_disk_indices.push_back(i);
            for (const auto *c : matches) {
                put_phys_keys.insert(c->phys);
            }
            if (f.size == 0) {
                put_has_zero_byte = true;
            }
            continue;
        }

        // STORE_NEW
        plan.stored_files.push_back(f);
        plan.stored_owner.push_back(listing->owner[i]);
        if (f.size == 0) {
            put_has_zero_byte = true;
        }
        if (f.size > std::numeric_limits<std::uint64_t>::max() - plan.stored_input_bytes) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "input sizes overflow 64 bits"});
        }
        plan.stored_input_bytes += f.size;
    }

    // Step 6: Compute deleted_files, added_dirs (D_g), and deleted_dirs (DelD_g).
    std::vector<std::string_view> disk_file_paths;
    disk_file_paths.reserve(n_disk);
    std::unordered_set<std::string_view> disk_file_set;
    disk_file_set.reserve(n_disk);
    for (const auto &f : listing->files) {
        disk_file_paths.emplace_back(f.path);
        disk_file_set.insert(f.path);
    }
    for (const auto &lf : prev_snap->files) {
        if (!disk_file_set.contains(lf.path)) {
            plan.deleted_files.emplace_back(lf.path);
        }
    }
    std::ranges::sort(plan.deleted_files);

    const auto disk_empty_dirs = solid::empty_directories(listing->directories, disk_file_paths);
    std::unordered_set<std::string_view> disk_empty_set(disk_empty_dirs.begin(),
                                                        disk_empty_dirs.end());
    for (const auto &d : disk_empty_dirs) {
        if (!prev_dirs.contains(d)) {
            plan.added_dirs.push_back(d);
        }
    }
    std::ranges::sort(plan.added_dirs);

    // An old empty dir that disappeared is listed in deleted_dirs ONLY if no new file/ref/dir in
    // this generation lies below `d/`.
    const auto has_child_in_delta = [&](const std::string &d) {
        const std::string prefix = d + "/";
        const auto check_entries = [&]() {
            const auto it =
                std::ranges::lower_bound(plan.stored_files, prefix, {}, &InputEntry::path);
            return it != plan.stored_files.end() && it->path.starts_with(prefix);
        };
        const auto check_refs = [&]() {
            const auto it = std::ranges::lower_bound(plan.refs, prefix, {}, &CrossRef::path);
            return it != plan.refs.end() && it->path.starts_with(prefix);
        };
        const auto check_dirs = [&]() {
            const auto it = std::ranges::lower_bound(plan.added_dirs, prefix);
            return it != plan.added_dirs.end() && it->starts_with(prefix);
        };
        return check_entries() || check_refs() || check_dirs();
    };
    for (const auto &d : prev_snap->empty_directories) {
        if (!disk_empty_set.contains(d) && !has_child_in_delta(d)) {
            plan.deleted_dirs.push_back(d);
        }
    }
    std::ranges::sort(plan.deleted_dirs);

    // Step 7: No-op check (A3).
    if (plan.stored_files.empty() && plan.refs.empty() && plan.added_dirs.empty() &&
        plan.deleted_files.empty() && plan.deleted_dirs.empty()) {
        plan.unchanged = true;
        plan.full_listing = std::move(*listing);
        return plan;
    }

    // Step 8: Mass-deletion protection (H2 / A5 / Mandatory Fix #4: compare by content identity).
    for (const auto &del_path : plan.deleted_files) {
        const auto *prev_lf = prev_files[del_path];
        if (prev_lf->size == 0 && put_has_zero_byte) {
            continue;
        }
        const auto &pe = before.entries[prev_lf->global_entry];
        const PhysKey prev_pk{prev_lf->source_gen, pe.frame, pe.frame_offset, pe.size};
        if (put_phys_keys.contains(prev_pk)) {
            continue; // content still present under a new name (rename / move, incl. dedup aliases)
        }
        ++plan.net_deleted_files;
    }
    if (!options.allow_mass_delete && prev_files.size() >= 10 &&
        plan.net_deleted_files * 2 > prev_files.size()) {
        const auto pct = (plan.net_deleted_files * 100) / prev_files.size();
        return std::unexpected(
            Error{ErrorCode::invalid_argument,
                  "mass deletion refused: " + std::to_string(plan.net_deleted_files) + " of " +
                      std::to_string(prev_files.size()) + " live files (" + std::to_string(pct) +
                      "%) would be deleted; verify the folder is mounted and intact, or retry with "
                      "--allow-mass-delete"});
    }

    // Step 9: Check 1024-gen warnings (H4 / A5) and large-file re-storage notices (H5 / A5).
    const auto new_gen_count = static_cast<std::uint32_t>(before.generations.size() + 1);
    if (new_gen_count >= gen_strong_warn) {
        plan.warnings.push_back(
            "archive now has " + std::to_string(new_gen_count) + " of " +
            std::to_string(solid::max_generations) +
            " snapshots (strong warning); consolidate soon with --keep-latest or --keep-last N");
    } else if (new_gen_count >= gen_soft_warn) {
        plan.warnings.push_back(
            "archive now has " + std::to_string(new_gen_count) + " of " +
            std::to_string(solid::max_generations) +
            " snapshots; consider consolidating with --keep-latest or --keep-last N");
    }

    // Large-file re-storage notices (H5 / A5).
    std::unordered_map<std::string_view, std::uint64_t> old_stored_by_path;
    for (const auto &e : before.entries) {
        auto &acc = old_stored_by_path[e.path];
        acc = e.size > std::numeric_limits<std::uint64_t>::max() - acc
                  ? std::numeric_limits<std::uint64_t>::max()
                  : acc + e.size;
    }
    for (const auto &f : plan.stored_files) {
        if (!prev_files.contains(f.path)) {
            continue;
        }
        const auto old_acc = old_stored_by_path[f.path];
        const bool big_single = f.size >= large_replace_warn_bytes;
        const bool big_accum =
            old_acc >= large_accum_warn_bytes && f.size > 0 && old_acc / 3 >= f.size;
        if (big_single || big_accum) {
            plan.warnings.push_back(
                "file '" + f.path +
                "' is stored as a full copy (whole-file history); repeated edits to large files "
                "grow the archive — use seedarc consolidate to reclaim space");
        }
    }

    plan.full_listing = std::move(*listing);
    return plan;
}

// Re-verifies every H3 ref source file and every stored source file right before committing
// SARCIDX2/footer (ADR-0035 §5.2 #3 TOCTOU defense).
std::expected<void, Error> recheck_sources_toctou(const PlannedDelta &plan,
                                                  const solid::SnapshotHooks &hooks) {
    if (hooks.before_toctou_recheck) {
        hooks.before_toctou_recheck();
    }
    DirectoryCache cache;
    const auto &tree = plan.full_listing.trees[0];
    for (const auto idx : plan.ref_disk_indices) {
        if (auto ok = verify_entry_unchanged(tree, plan.full_listing.files[idx], cache); !ok) {
            return ok;
        }
    }
    for (const auto &f : plan.stored_files) {
        if (auto ok = verify_entry_unchanged(tree, f, cache); !ok) {
            return ok;
        }
    }
    return {};
}

// Prepares `index` with the new generation's entries, grouping, recovery setting, and history
// deltas (`directories`, `deleted_files`, `deleted_dirs`, `refs`).
std::expected<solid::Index, Error>
prepare_next_index(const Index &before, const solid::Recipe &recipe, bool from_last,
                   const PlannedDelta &plan, const PackOptions &pack_opts, solid::TreeFiles &source,
                   std::stop_token stop) {
    const auto recovery = solid::choose_recovery(
        pack_opts.recovery, before.additions.back().recovery, pack_opts.volume_size);
    if (!recovery) {
        return std::unexpected(recovery.error());
    }

    Index index = before;
    solid::Addition addition;
    addition.directories = plan.added_dirs;
    addition.deleted_files = plan.deleted_files;
    addition.deleted_dirs = plan.deleted_dirs;
    addition.refs = plan.refs;
    addition.added_time = pack_opts.added_time;
    addition.note = pack_opts.note;
    addition.recovery = *recovery;
    index.additions.push_back(std::move(addition));

    solid::Generation gen;
    gen.recipe = recipe;
    gen.first_file = static_cast<std::uint32_t>(before.entries.size());
    gen.end_file = gen.first_file + static_cast<std::uint32_t>(plan.stored_files.size());
    index.generations.push_back(gen);
    index.trailer_level = solid::trailer_level(recipe);

    for (const auto &f : plan.stored_files) {
        solid::Entry e;
        e.path = f.path;
        e.size = f.size;
        e.modified = floor_time(internal::unix_nanoseconds(f), pack_opts.time_resolution_ns);
        index.entries.push_back(std::move(e));
    }

    // Validate the whole history index (limits, state machine, refs, incremental paths) before
    // writing a single byte!
    if (auto ok = solid::check_content_size(index, 0); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = solid::check_history_index(index); !ok) {
        return std::unexpected(ok.error());
    }

    auto store_flags = solid::probe_if_needed(source, recipe, pack_opts, stop);
    if (!store_flags) {
        return std::unexpected(store_flags.error());
    }
    auto &active_gen = index.generations.back();
    const auto &last_gen = before.generations.back();
    const bool keep_grouping =
        from_last && last_gen.first_file != last_gen.end_file && !plan.stored_files.empty();
    active_gen.grouping = keep_grouping
                              ? last_gen.grouping
                              : solid::grouping_of(recipe, plan.stored_files, *store_flags);
    for (std::size_t i = 0; i < plan.stored_files.size(); ++i) {
        index.entries[active_gen.first_file + i].group =
            (!store_flags->empty() && (*store_flags)[i] != 0)
                ? solid::store_group
                : active_gen.grouping.of(active_gen.recipe.plan.rule, plan.stored_files[i].path,
                                         plan.stored_files[i].size);
    }
    return index;
}

PackSummary make_gen_summary(const Index &index, const solid::Generation &gen,
                             std::string_view given_recipe, std::uint64_t input_bytes,
                             std::uint64_t archive_bytes, JobsReport jobs,
                             std::optional<std::uint64_t> encrypted_recovery_bytes) {
    PackSummary s;
    s.recipe = solid::recipe_text(gen.recipe);
    s.recipe_seed = solid::encode_seed(gen.recipe);
    s.given_seed = solid::parse_seed_text(given_recipe);
    s.files = gen.end_file - gen.first_file;
    s.empty_directories = index.directories.size();
    for (auto i = gen.first_file; i < gen.end_file; ++i) {
        s.split_files += index.entries[i].frames > 1 ? 1 : 0;
    }
    s.input_bytes = input_bytes;
    s.archive_bytes = archive_bytes;
    s.frames = gen.end_frame - gen.first_frame;
    for (auto f = gen.first_frame; f < gen.end_frame; ++f) {
        s.max_frame_raw_bytes = std::max(s.max_frame_raw_bytes, index.frames[f].raw);
    }
    const auto &add = index.additions.back();
    for (const auto tb : add.table_bytes) {
        s.front_table_bytes += tb;
    }
    s.recovery_bytes = encrypted_recovery_bytes.value_or(add.recovery_bytes);
    s.jobs = std::move(jobs);
    return s;
}

// Incremental snapshot on a volume history archive (appends new volumes only; old volumes
// untouched).
std::expected<SnapshotSummary, Error>
snapshot_volumes_impl(const std::filesystem::path &archive, const std::filesystem::path &folder,
                      const SnapshotOptions &options, const solid::SnapshotHooks &hooks,
                      std::int64_t t_now, std::optional<std::int64_t> added_time,
                      std::stop_token stop) {
    solid::ProgressReporter progress{options.pack.on_progress};
    progress.begin(ProgressPhase::preparing, 0);

    const auto locked = AppendFile::open(volume_path(archive, 1));
    if (!locked) {
        return std::unexpected(locked.error());
    }
    const auto marker_file = solid::volume_marker_path(archive);
    const auto marker = solid::read_volume_marker(archive);
    if (!marker) {
        return std::unexpected(marker.error());
    }
    auto now_contents = volume_contents(archive);
    if (*marker && ((*marker)->archive != locked->identity() ||
                    (now_contents && !solid::marker_fits(**marker, now_contents->ends)))) {
        return std::unexpected(
            Error{ErrorCode::output_conflict,
                  "the append marker beside the volumes belongs to another archive"});
    }
    if (!now_contents) {
        return std::unexpected(
            *marker ? Error{ErrorCode::integrity_error,
                            "an earlier append/snapshot to this archive was interrupted; run "
                            "seedarc recover first"}
                    : now_contents.error());
    }
    const auto old_end = now_contents->ends.back();
    auto opened = solid::open_any_with(std::move(now_contents->archive), options.pack.password);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    if (*marker) {
        if (auto r = solid::remove_marker(marker_file); !r) {
            return std::unexpected(r.error());
        }
    }

    const auto &before = opened->file.index;
    const auto &volumes = *opened->volumes();
    PackOptions pack_opts = options.pack;
    const codec::WipeAtEnd wipe{pack_opts.password};
    pack_opts.format = solid::format_version_2;
    pack_opts.added_time = added_time;
    pack_opts.volume_size = volumes.volume_bytes();
    if (options.pack.volume_size && options.pack.volume_size != pack_opts.volume_size) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "snapshot keeps the existing archive's volume size"});
    }
    const auto recipe = check_snapshot_options(before, pack_opts, opened->locked != nullptr);
    if (!recipe) {
        return std::unexpected(recipe.error());
    }

    std::vector<ObjectId> skip_ids;
    std::vector<std::filesystem::path> skip_paths;
    for (const auto &v : volumes.volumes()) {
        const auto id = AppendFile::identity_of(v.path);
        if (!id) {
            return std::unexpected(id.error());
        }
        skip_ids.push_back(*id);
        skip_paths.push_back(v.path);
    }
    skip_paths.push_back(marker_file);

    auto plan = plan_incremental(opened->file, folder, options, t_now, skip_ids, skip_paths, stop);
    if (!plan) {
        return std::unexpected(plan.error());
    }
    if (plan->unchanged) {
        SnapshotSummary s;
        s.unchanged = true;
        s.generation = static_cast<std::uint32_t>(before.generations.size() - 1);
        s.clock_fallback = plan->clock_fallback;
        s.fallback_reason = std::move(plan->fallback_reason);
        s.skipped_self = plan->skipped_self;
        s.old_archive_bytes = opened->file_bytes;
        return s;
    }

    solid::TreeFiles source{plan->full_listing.trees, plan->stored_files, plan->stored_owner};
    const bool from_last = options.pack.recipe.empty();
    auto index = prepare_next_index(before, *recipe, from_last, *plan, pack_opts, source, stop);
    if (!index) {
        return std::unexpected(index.error());
    }

    AppendUndo undo;
    undo.archive = locked->identity();
    undo.old_bytes = opened->file_bytes;
    undo.old_fingerprint = old_end.fingerprint;
    undo.old_volumes = static_cast<std::uint32_t>(volumes.volumes().size());
    const AppendMarker new_marker{undo.archive, undo.old_bytes, undo.old_fingerprint,
                                  undo.old_volumes};
    if (auto r = solid::write_marker(marker_file, new_marker); !r) {
        return std::unexpected(r.error());
    }

    std::optional<solid::ArchiveOutput> out;
    auto write_vol = [&]() -> std::expected<solid::Appended, Error> {
        auto begun = solid::ArchiveOutput::continue_after(volumes);
        if (!begun) {
            return std::unexpected(begun.error());
        }
        out = std::move(*begun);
        if (opened->locked) {
            const auto padded =
                pack_opts.padding.value_or(opened->padded(before.additions.size() - 1));
            if (auto r = out->encrypt_more(opened->locked->archive, *pack_opts.password, padded,
                                           index->additions.back().recovery);
                !r) {
                return std::unexpected(r.error());
            }
        }
        auto jobs = solid::write_generation(*out, *index, source, pack_opts, progress, stop);
        if (!jobs) {
            return std::unexpected(jobs.error());
        }
        if (auto ok = recheck_sources_toctou(*plan, hooks); !ok) {
            return std::unexpected(ok.error());
        }
        const auto bytes = solid::finish_archive(
            *out, *index, {}, progress, stop,
            solid::reader_of(opened->locked ? opened->locked->outer : opened->file));
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        const auto reread = volume_contents(archive);
        if (!reread) {
            return std::unexpected(reread.error());
        }
        if (reread->size != *bytes || reread->ends.size() != index->additions.size() ||
            (reread->archive.plain &&
             !solid::same_contents(reread->archive.plain->index, *index))) {
            return std::unexpected(Error{ErrorCode::integrity_error, "written index differs"});
        }
        undo.new_fingerprint = reread->ends.back().fingerprint;
        return solid::Appended{std::move(*jobs), *bytes,
                               opened->locked ? std::optional{out->recovery_bytes()}
                                              : std::nullopt};
    };

    auto written = write_vol();
    const auto undone = written || !out ? std::expected<void, Error>{} : out->remove_published();
    if (!undone) {
        written.error().message += "; and undoing it failed (" + undone.error().message +
                                   "): the archive still reads as before, and seedarc recover "
                                   "removes the rest";
        return std::unexpected(written.error());
    }
    const auto cleared = solid::remove_marker(marker_file);
    std::string leftover;
    if (!cleared) {
        const auto why = "the append marker could not be removed: " + cleared.error().message;
        if (written) {
            leftover = why;
        } else {
            written.error().message += "; " + why;
        }
    }
    if (!written) {
        return std::unexpected(written.error());
    }

    undo.new_bytes = written->archive_bytes;
    SnapshotSummary s;
    s.generation = static_cast<std::uint32_t>(index->generations.size() - 1);
    s.recipe_from_last = from_last && *recipe == before.generations.back().recipe;
    s.clock_fallback = plan->clock_fallback;
    s.fallback_reason = std::move(plan->fallback_reason);
    s.stored_files = plan->stored_files.size();
    s.ref_files = plan->refs.size();
    s.deleted_files = plan->deleted_files.size();
    s.net_deleted_files = plan->net_deleted_files;
    s.added_empty_dirs = plan->added_dirs.size();
    s.deleted_empty_dirs = plan->deleted_dirs.size();
    s.skipped_self = plan->skipped_self;
    s.added = make_gen_summary(*index, index->generations.back(), options.pack.recipe,
                               plan->stored_input_bytes, written->archive_bytes,
                               std::move(written->jobs), written->recovery_bytes);
    s.added.volumes = out->volumes();
    s.added.max_frame_volumes = out->most_volumes(*index);
    s.old_archive_bytes = opened->file_bytes;
    s.undo = undo;
    s.leftover = std::move(leftover);
    s.warnings = std::move(plan->warnings);
    return s;
}

// Incremental snapshot on a single-file history archive (appends in place).
std::expected<SnapshotSummary, Error>
snapshot_single_file(const std::filesystem::path &path, const std::filesystem::path &folder,
                     const SnapshotOptions &options, const solid::SnapshotHooks &hooks,
                     std::int64_t t_now, std::optional<std::int64_t> added_time,
                     std::stop_token stop) {
    solid::ProgressReporter progress{options.pack.on_progress};
    progress.begin(ProgressPhase::preparing, 0);

    auto file = AppendFile::open(path);
    if (!file) {
        return std::unexpected(file.error());
    }
    const auto encrypted = require_version_2(*file);
    if (!encrypted) {
        return std::unexpected(encrypted.error());
    }
    const auto marker = solid::read_marker(path);
    if (!marker) {
        return std::unexpected(marker.error());
    }
    const auto contents = contents_at(*file, file->size(), *encrypted);
    std::optional<solid::OpenedArchive> opened;
    if (contents && *encrypted) {
        if (!options.pack.password) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, std::string{password_needed}});
        }
        auto r = solid::open_sealed(reader_of_append(*file), file->size(), *options.pack.password);
        if (!r) {
            return std::unexpected(r.error());
        }
        opened.emplace(std::move(*r));
    }
    if (*marker) {
        if ((*marker)->archive != file->identity() ||
            (contents && !solid::marker_fits(**marker, contents->ends))) {
            return std::unexpected(Error{ErrorCode::output_conflict,
                                         "an append marker belonging to another archive lies "
                                         "beside this one"});
        }
        if (!contents) {
            return std::unexpected(
                Error{ErrorCode::integrity_error,
                      "an earlier append/snapshot to this archive was interrupted; run seedarc "
                      "recover first"});
        }
        if (auto r = solid::remove_marker(solid::marker_path(path)); !r) {
            return std::unexpected(r.error());
        }
    }
    if (!contents) {
        return std::unexpected(contents.error());
    }
    if (options.pack.volume_size) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "snapshot cannot convert an existing single-file archive into "
                                     "volumes (use seedarc slice)"});
    }

    // Build an ArchiveFile wrapper over the open AppendFile (or unlocked EncryptedArchive) so
    // `visit_files` can decode frames for H3 byte-for-byte comparisons.
    solid::ArchiveFile reader_file;
    if (opened) {
        reader_file = std::move(opened->file);
    } else {
        reader_file.other = reader_of_append(*file);
        reader_file.size = file->size();
        reader_file.index = *contents->index;
    }

    const auto &before = reader_file.index;
    PackOptions pack_opts = options.pack;
    const codec::WipeAtEnd wipe{pack_opts.password};
    pack_opts.format = solid::format_version_2;
    pack_opts.added_time = added_time;
    const auto recipe = check_snapshot_options(before, pack_opts, *encrypted);
    if (!recipe) {
        return std::unexpected(recipe.error());
    }

    const ObjectId self_id = file->identity();
    const std::filesystem::path skip_paths[2] = {path, solid::marker_path(path)};
    auto plan = plan_incremental(reader_file, folder, options, t_now, std::span{&self_id, 1},
                                 skip_paths, stop);
    if (!plan) {
        return std::unexpected(plan.error());
    }
    if (plan->unchanged) {
        SnapshotSummary s;
        s.unchanged = true;
        s.generation = static_cast<std::uint32_t>(before.generations.size() - 1);
        s.clock_fallback = plan->clock_fallback;
        s.fallback_reason = std::move(plan->fallback_reason);
        s.skipped_self = plan->skipped_self;
        s.old_archive_bytes = file->size();
        return s;
    }

    solid::TreeFiles source{plan->full_listing.trees, plan->stored_files, plan->stored_owner};
    const bool from_last = options.pack.recipe.empty();
    auto index = prepare_next_index(before, *recipe, from_last, *plan, pack_opts, source, stop);
    if (!index) {
        return std::unexpected(index.error());
    }

    AppendUndo undo;
    undo.archive = self_id;
    undo.old_bytes = file->size();
    undo.old_fingerprint = contents->ends.back().fingerprint;

    SnapshotTransaction tx{*file, path, {undo.archive, undo.old_bytes, undo.old_fingerprint, 0}};
    if (auto r = tx.begin(); !r) {
        return std::unexpected(r.error());
    }

    std::optional<SealedSnapshotSink> sealed;
    if (opened) {
        const bool padded = pack_opts.padding.value_or(opened->padded(before.additions.size() - 1));
        auto made = SealedSnapshotSink::make(*file, opened->locked->archive, padded,
                                             index->additions.back().recovery);
        if (!made) {
            return tx.undo(made.error());
        }
        sealed.emplace(std::move(*made));
    }
    const auto sink = sealed ? sealed->sink(*file, path) : plain_sink(*file, path);
    auto jobs = solid::write_generation(sink, *index, source, pack_opts, progress, stop);
    if (!jobs) {
        return tx.undo(jobs.error());
    }
    // TOCTOU defense right before committing SARCIDX2 & footer (ADR-0035 §5.2 #3).
    if (auto ok = recheck_sources_toctou(*plan, hooks); !ok) {
        return tx.undo(ok.error());
    }
    if (auto r = file->flush(); !r) {
        return tx.undo(r.error());
    }
    progress.begin(ProgressPhase::checking, file->size());
    if (auto r = solid::write_addition_end(sink, *index, stop); !r) {
        return tx.undo(r.error());
    }
    if (auto r = file->flush(); !r) {
        return tx.undo(r.error());
    }
    if (auto r = file->check_appended(stop); !r) {
        return tx.undo(r.error());
    }
    if (sealed) {
        auto r = solid::open_sealed(reader_of_append(*file), file->size(), *pack_opts.password);
        if (!r) {
            return tx.undo(r.error());
        }
        if (!solid::same_contents(r->file.index, *index)) {
            return tx.undo(Error{ErrorCode::integrity_error, "written index differs"});
        }
        const auto now = contents_at(*file, file->size(), true);
        if (!now) {
            return tx.undo(now.error());
        }
        undo.new_fingerprint = now->ends.back().fingerprint;
    } else {
        auto r = contents_at(*file, file->size(), false);
        if (!r) {
            return tx.undo(r.error());
        }
        if (!solid::same_contents(*r->index, *index)) {
            return tx.undo(Error{ErrorCode::integrity_error, "written index differs"});
        }
        undo.new_fingerprint = index->additions.back().fingerprint;
    }
    progress.end();
    undo.new_bytes = file->size();
    auto leftover = tx.finish();

    SnapshotSummary s;
    s.generation = static_cast<std::uint32_t>(index->generations.size() - 1);
    s.recipe_from_last = from_last && *recipe == before.generations.back().recipe;
    s.clock_fallback = plan->clock_fallback;
    s.fallback_reason = std::move(plan->fallback_reason);
    s.stored_files = plan->stored_files.size();
    s.ref_files = plan->refs.size();
    s.deleted_files = plan->deleted_files.size();
    s.net_deleted_files = plan->net_deleted_files;
    s.added_empty_dirs = plan->added_dirs.size();
    s.deleted_empty_dirs = plan->deleted_dirs.size();
    s.skipped_self = plan->skipped_self;
    s.added = make_gen_summary(*index, index->generations.back(), options.pack.recipe,
                               plan->stored_input_bytes, file->size(), std::move(*jobs),
                               sealed ? std::optional{sealed->recovery_bytes()} : std::nullopt);
    s.old_archive_bytes = undo.old_bytes;
    s.undo = undo;
    s.leftover = std::move(leftover);
    s.warnings = std::move(plan->warnings);
    return s;
}
} // namespace

namespace solid {
std::expected<SnapshotSummary, Error> snapshot_tree_with(const std::filesystem::path &archive,
                                                         const std::filesystem::path &folder,
                                                         const SnapshotOptions &options,
                                                         const SnapshotHooks &hooks,
                                                         std::stop_token stop) {
    try {
        const auto abs_archive = absolute_path(archive);
        if (!abs_archive) {
            return std::unexpected(abs_archive.error());
        }
        // Validate `folder` is a directory before anything else.
        {
            auto tree = InputTree::open(folder);
            if (!tree) {
                return std::unexpected(tree.error());
            }
            if (!tree->is_directory()) {
                return std::unexpected(Error{ErrorCode::invalid_argument,
                                             "snapshot requires a folder (directory), not a file"});
            }
        }
        // Take T_now BEFORE scanning the folder (ADR-0035 §5.1 #3).
        const std::int64_t t_now = hooks.now_ns.value_or(system_now_ns());
        const auto added_time = resolve_added_time(options, t_now);
        if (!added_time) {
            return std::unexpected(added_time.error());
        }

        // Determine whether the archive already exists (single file or volumes).
        const bool direct_exists = path_exists(*abs_archive);
        const auto vol1 = volume_path(*abs_archive, 1);
        const bool vol1_exists = !direct_exists && path_exists(vol1) && solid::is_in_volumes(vol1);

        if (direct_exists || vol1_exists) {
            const auto &target = direct_exists ? *abs_archive : vol1;
            if (solid::is_in_volumes(target)) {
                return snapshot_volumes_impl(target, folder, options, hooks, t_now, *added_time,
                                             std::move(stop));
            }
            return snapshot_single_file(target, folder, options, hooks, t_now, *added_time,
                                        std::move(stop));
        }

        // First creation (generation 0): pack folder into a new format v2 history archive.
        if (!options.pack.into.empty()) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "snapshot does not support --into"});
        }
        PackOptions pack = options.pack;
        const codec::WipeAtEnd wipe{pack.password};
        pack.format = solid::format_version_2;
        pack.added_time = *added_time;
        if (pack.recipe.empty()) {
            const auto tier = find_tier(default_tier);
            if (!tier) {
                return std::unexpected(tier.error());
            }
            pack.recipe = std::string{tier->recipe};
            pack.memory_budget_percent = tier->memory_budget_percent;
        }
        solid::PackHooks pack_hooks;
        pack_hooks.history = true;
        auto packed = solid::pack_tree_with(std::span{&folder, 1}, *abs_archive, pack, pack_hooks,
                                            std::move(stop));
        if (!packed) {
            return std::unexpected(packed.error());
        }
        SnapshotSummary s;
        s.created = true;
        s.generation = 0;
        s.stored_files = packed->files;
        s.added_empty_dirs = packed->empty_directories;
        if (path_inside_dir(*abs_archive, folder)) {
            s.skipped_self = packed->volumes != 0 ? packed->volumes : 1;
        }
        s.added = std::move(*packed);
        return s;
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory creating snapshot"});
    }
}
} // namespace solid

std::expected<SnapshotSummary, Error> snapshot_tree(const std::filesystem::path &archive,
                                                    const std::filesystem::path &folder,
                                                    const SnapshotOptions &options,
                                                    std::stop_token stop) {
    return solid::snapshot_tree_with(archive, folder, options, {}, std::move(stop));
}
} // namespace seedarc::experimental
