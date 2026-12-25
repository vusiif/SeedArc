// SPDX-License-Identifier: GPL-3.0-or-later
// slice_archive and join_archive (ADR-0031 section 8): an archive's bytes from one file into
// volumes and back. Nothing is decoded or compressed; every hash on the way is checked. An
// encrypted archive is copied as it is, without its password, so what checks it are its volumes and
// its recovery data, if it has any.
#include "seedarc/solid_archive.hpp"
#include "solid/copy_archive.hpp"
#include "solid/decode.hpp"
#include "solid/encryption.hpp"
#include "solid/progress.hpp"
#include "solid/volumes.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace seedarc::experimental {
namespace {
std::expected<VolumesSummary, Error> copy_archive(solid::ArchiveFile &from,
                                                  const std::filesystem::path &output,
                                                  std::optional<std::uint64_t> volume_size,
                                                  const ProgressCallback &on_progress,
                                                  std::stop_token stop) {
    auto out = solid::ArchiveOutput::begin(output, volume_size, from.index.format);
    if (!out) {
        return std::unexpected(out.error());
    }
    solid::ProgressReporter progress{on_progress};
    progress.begin(ProgressPhase::decoding, from.size);
    if (auto r = solid::copy_archive_bytes(
            from, [&out](std::span<const std::byte> bytes) { return out->append(bytes); }, progress,
            stop);
        !r) {
        return std::unexpected(r.error());
    }
    progress.end();
    progress.begin(ProgressPhase::checking, from.size);
    if (auto r = out->commit(from.index, solid::reader_of(from), stop); !r) {
        return std::unexpected(r.error());
    }
    progress.end();
    return VolumesSummary{from.size, out->volumes()};
}

std::expected<VolumesSummary, Error> copy_sealed(solid::OpenedArchive::Locked &from,
                                                 const std::filesystem::path &output,
                                                 std::optional<std::uint64_t> volume_size,
                                                 const ProgressCallback &on_progress,
                                                 const std::stop_token &stop) {
    if (auto r = from.archive.check_recovery(stop); !r) {
        return std::unexpected(r.error());
    }
    auto out = solid::ArchiveOutput::begin(output, volume_size, solid::format_version_2);
    if (!out) {
        return std::unexpected(out.error());
    }
    solid::ProgressReporter progress{on_progress};
    progress.begin(ProgressPhase::decoding, from.size);
    const auto read = solid::reader_of(from.outer);
    for (std::uint64_t at = 0; at < from.size;) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "copying cancelled"});
        }
        const auto bytes = read(at, std::min(from.size - at, std::uint64_t{1} << 20));
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (auto r = out->append(*bytes); !r) {
            return std::unexpected(r.error());
        }
        at += bytes->size();
        progress.add(bytes->size(), 0);
    }
    progress.end();
    progress.begin(ProgressPhase::checking, from.size);
    if (auto r = out->commit(from.archive.outline(), stop); !r) {
        return std::unexpected(r.error());
    }
    progress.end();
    return VolumesSummary{from.size, out->volumes()};
}

std::expected<VolumesSummary, Error> copy_any(solid::AnyArchive &from,
                                              const std::filesystem::path &output,
                                              std::optional<std::uint64_t> volume_size,
                                              const ProgressCallback &on_progress,
                                              const std::stop_token &stop) {
    return from.locked ? copy_sealed(*from.locked, output, volume_size, on_progress, stop)
                       : copy_archive(*from.plain, output, volume_size, on_progress, stop);
}
} // namespace

std::expected<VolumesSummary, Error> slice_archive(const std::filesystem::path &archive,
                                                   const std::filesystem::path &output,
                                                   std::uint64_t volume_size,
                                                   const ProgressCallback &on_progress,
                                                   std::stop_token stop) {
    auto a = solid::open_any(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    auto s = copy_any(*a, output, volume_size, on_progress, stop);
    if (s) {
        const auto too_small = [&](const auto &x) {
            return x.recovery.kind == Recovery::Kind::volumes &&
                   x.recovery.volume_bytes < volume_size;
        };
        s->recovery_too_small = a->locked
                                    ? std::ranges::any_of(a->locked->archive.segments(), too_small)
                                    : std::ranges::any_of(a->plain->index.additions, too_small);
    }
    return s;
}

std::expected<VolumesSummary, Error> join_archive(const std::filesystem::path &archive,
                                                  const std::filesystem::path &output,
                                                  const ProgressCallback &on_progress,
                                                  std::stop_token stop) {
    auto a = solid::open_any(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    auto &volumes = a->locked ? a->locked->outer.volumes : a->plain->volumes;
    if (!volumes) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "the archive is in one file already"});
    }
    if (auto r = volumes->check_contents(stop); !r) {
        return std::unexpected(r.error());
    }
    return copy_any(*a, output, std::nullopt, on_progress, stop);
}
} // namespace seedarc::experimental
