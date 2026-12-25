// SPDX-License-Identifier: GPL-3.0-or-later
// slice_archive and join_archive (ADR-0031 section 8): an archive's bytes from one file into
// volumes and back. Nothing is decoded or compressed; every hash on the way is checked.
#include "codec/sha256.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/decode.hpp"
#include "solid/progress.hpp"
#include "solid/volumes.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace seedarc::experimental {
namespace {
constexpr std::uint64_t chunk = std::uint64_t{1} << 20;

// The whole archive, each frame against the SHA-256 the index has for it.
std::expected<void, Error> copy_all(solid::ArchiveFile &from, solid::ArchiveOutput &to,
                                    solid::ProgressReporter &progress,
                                    const std::stop_token &stop) {
    const auto read = solid::reader_of(from);
    const auto copy = [&](std::uint64_t end,
                          codec::Sha256Stream *hash) -> std::expected<void, Error> {
        while (to.bytes_written() < end) {
            if (stop.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "copying cancelled"});
            }
            const auto at = to.bytes_written();
            const auto bytes = read(at, std::min(end - at, chunk));
            if (!bytes) {
                return std::unexpected(bytes.error());
            }
            if (hash != nullptr) {
                hash->update(*bytes);
            }
            if (auto r = to.append(*bytes); !r) {
                return r;
            }
            progress.add(bytes->size(), 0);
        }
        return {};
    };
    const auto &m = from.index;
    codec::Sha256Stream hash;
    for (std::size_t f = 0; f < m.frames.size(); ++f) { // by offset
        if (auto r = copy(m.frames[f].offset, nullptr); !r) {
            return r;
        }
        if (auto r = copy(m.frames[f].offset + m.frames[f].stored, &hash); !r) {
            return r;
        }
        if (hash.finish() != m.facts[f].sha256) {
            return std::unexpected(
                Error{ErrorCode::integrity_error,
                      "frame " + std::to_string(f) + " of the archive is damaged"});
        }
    }
    return copy(from.size, nullptr);
}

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
    if (auto r = copy_all(from, *out, progress, stop); !r) {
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
} // namespace

std::expected<VolumesSummary, Error> slice_archive(const std::filesystem::path &archive,
                                                   const std::filesystem::path &output,
                                                   std::uint64_t volume_size,
                                                   const ProgressCallback &on_progress,
                                                   std::stop_token stop) {
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    auto s = copy_archive(*a, output, volume_size, on_progress, std::move(stop));
    if (s) {
        s->recovery_too_small =
            std::ranges::any_of(a->index.additions, [&](const solid::Addition &x) {
                return x.recovery.kind == Recovery::Kind::volumes &&
                       x.recovery.volume_bytes < volume_size;
            });
    }
    return s;
}

std::expected<VolumesSummary, Error> join_archive(const std::filesystem::path &archive,
                                                  const std::filesystem::path &output,
                                                  const ProgressCallback &on_progress,
                                                  std::stop_token stop) {
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    if (!a->volumes) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "the archive is in one file already"});
    }
    if (auto r = a->volumes->check_contents(stop); !r) {
        return std::unexpected(r.error());
    }
    return copy_archive(*a, output, std::nullopt, on_progress, std::move(stop));
}
} // namespace seedarc::experimental
