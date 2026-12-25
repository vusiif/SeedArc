// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/copy_archive.hpp"

#include "codec/sha256.hpp"

#include <algorithm>
#include <string>

namespace seedarc::experimental::solid {
namespace {
constexpr std::uint64_t chunk = std::uint64_t{1} << 20;
}

std::expected<void, Error> copy_archive_bytes(
    ArchiveFile &from,
    const std::function<std::expected<void, Error>(std::span<const std::byte>)> &append,
    ProgressReporter &progress, const std::stop_token &stop) {
    const auto read = reader_of(from);
    std::uint64_t at = 0;
    const auto copy = [&](std::uint64_t end,
                          codec::Sha256Stream *hash) -> std::expected<void, Error> {
        while (at < end) {
            if (stop.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "copying cancelled"});
            }
            const auto bytes = read(at, std::min(end - at, chunk));
            if (!bytes) {
                return std::unexpected(bytes.error());
            }
            if (hash != nullptr) {
                hash->update(*bytes);
            }
            if (auto r = append(*bytes); !r) {
                return r;
            }
            at += bytes->size();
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
} // namespace seedarc::experimental::solid
