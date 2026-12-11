// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/decode.hpp"

#include "codec/solid.hpp"
#include "seedarc/archive.hpp"

#include <algorithm>
#include <ios>
#include <map>
#include <new>
#include <optional>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
// Callers keep offset + size within a.size (every range comes from checked index fields).
std::expected<std::vector<std::byte>, Error> read_at(ArchiveFile &a, std::uint64_t offset,
                                                     std::uint64_t size) {
    if (offset > a.size || size > a.size - offset) {
        return std::unexpected(malformed("range outside the archive"));
    }
    try {
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
        if (a.in_memory) {
            std::ranges::copy(a.memory.subspan(static_cast<std::size_t>(offset), bytes.size()),
                              bytes.begin());
            return bytes;
        }
        auto &in = a.stream;
        in.clear();
        in.seekg(static_cast<std::streamoff>(offset));
        if (!in || !in.read(reinterpret_cast<char *>(bytes.data()),
                            static_cast<std::streamsize>(bytes.size()))) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot read the archive"});
        }
        return bytes;
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory reading the archive"});
    }
}

std::expected<ArchiveFile, Error> read_index(ArchiveFile a);
} // namespace

std::expected<ArchiveFile, Error> open_archive(const std::filesystem::path &path) {
    ArchiveFile a;
    a.stream.open(path, std::ios::binary);
    if (!a.stream) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot open the archive"});
    }
    a.stream.seekg(0, std::ios::end);
    const auto end = static_cast<std::streamoff>(a.stream.tellg());
    if (!a.stream || end < 0) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot read the archive size"});
    }
    a.size = static_cast<std::uint64_t>(end);
    return read_index(std::move(a));
}

std::expected<ArchiveFile, Error> open_archive_bytes(std::span<const std::byte> bytes) {
    ArchiveFile a;
    a.memory = bytes;
    a.in_memory = true;
    a.size = bytes.size();
    return read_index(std::move(a));
}

namespace {
std::expected<ArchiveFile, Error> read_index(ArchiveFile a) {
    if (a.size < header_bytes + footer_bytes) {
        return std::unexpected(malformed("not a SeedArc solid archive (too short)"));
    }
    auto head = read_at(a, 0, header_bytes);
    if (!head) {
        return std::unexpected(head.error());
    }
    if (const auto h = check_header(*head); !h) {
        return std::unexpected(h.error());
    }
    auto foot = read_at(a, a.size - footer_bytes, footer_bytes);
    if (!foot) {
        return std::unexpected(foot.error());
    }
    const auto footer = parse_footer(*foot, a.size);
    if (!footer) {
        return std::unexpected(footer.error());
    }
    if (footer->trailer_size > max_trailer_stored) {
        return std::unexpected(Error{ErrorCode::resource_limit, "solid archive: trailer too large"});
    }
    auto stored = read_at(a, footer->trailer_offset, footer->trailer_size);
    if (!stored) {
        return std::unexpected(stored.error());
    }
    if (crc32c(*stored) != footer->trailer_crc) {
        return std::unexpected(
            Error{ErrorCode::integrity_error, "solid archive: trailer checksum mismatch"});
    }
    auto raw = decode_trailer(*stored);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    const auto places = gen_records(*raw, footer->trailer_offset);
    if (!places) {
        return std::unexpected(places.error());
    }
    // Each record is at most record_overhead + max_record_body bytes and their bodies are also in
    // the raw trailer, so together they stay below the trailer's own bound.
    std::vector<std::vector<std::byte>> records;
    records.reserve(places->size());
    for (const auto &at : *places) {
        auto record = read_at(a, at.offset, at.size);
        if (!record) {
            return std::unexpected(record.error());
        }
        records.push_back(std::move(*record));
    }
    auto index = parse_index(*head, records, *raw, *footer);
    if (!index) {
        return std::unexpected(index.error());
    }
    a.index = std::move(*index);
    return a;
}
} // namespace

std::expected<void, Error> visit_files(ArchiveFile &archive, const VisitFile &each,
                                       std::stop_token stop, const VisitStored &on_stored,
                                       std::span<const char> wanted) {
    const bool keep_stored = static_cast<bool>(on_stored);
    const auto &m = archive.index;
    if (!wanted.empty() && wanted.size() != m.frames.size()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "frame selection of the wrong size"});
    }
    std::vector<std::vector<const Entry *>> members(m.frames.size());
    for (const auto &e : m.entries) {
        for (std::uint32_t k = 0; k < e.frames; ++k) {
            members[e.frame + k].push_back(&e); // parse_index checked every frame range
        }
    }
    // CRC32C state per split range (first frame, frame count) with pieces still to come. Aliases
    // (ADR-0008) have exactly the range, size and CRC32C of an earlier file (check_recipe_frames),
    // so each range is hashed once however many entries name it (expansion-limits.md D1).
    using SplitRange = std::pair<std::uint32_t, std::uint32_t>;
    std::map<SplitRange, Crc32c> running;
    for (std::size_t f = 0; f < m.frames.size(); ++f) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "reading cancelled"});
        }
        if (!wanted.empty() && wanted[f] == 0) {
            continue;
        }
        const auto &frame = m.frames[f];
        const auto &fields = m.generation_of(frame).recipe.fields;
        auto stored = read_at(archive, frame.offset, frame.stored);
        if (!stored) {
            return std::unexpected(stored.error());
        }
        std::vector<std::byte> raw;
        try {
            raw.resize(static_cast<std::size_t>(frame.raw));
        } catch (const std::bad_alloc &) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "out of memory decoding a frame"});
        }
        if (auto d = codec::decompress_solid_codec(fields.codec, *stored, raw); !d) {
            return std::unexpected(Error{ErrorCode::integrity_error,
                                         "solid archive: frame " + std::to_string(f) +
                                             " does not decode: " + d.error().message});
        }
        if (!keep_stored) {
            stored->clear();
            stored->shrink_to_fit();
        }
        // This frame only: CRC32C per (offset, size) of whole files, and the split ranges fed this
        // frame with their final value when this frame is their last.
        std::map<std::pair<std::uint64_t, std::uint64_t>, std::uint32_t> hashed;
        std::map<SplitRange, std::optional<std::uint32_t>> fed;
        for (const auto *e : members[f]) {
            const auto mismatch = [&] {
                return std::unexpected(Error{ErrorCode::integrity_error,
                                             "solid archive: file checksum mismatch: " + e->path});
            };
            if (e->frames == 1) {
                const auto view = std::span<const std::byte>{raw}.subspan(
                    static_cast<std::size_t>(e->frame_offset), static_cast<std::size_t>(e->size));
                auto it = hashed.find({e->frame_offset, e->size});
                if (it == hashed.end()) {
                    it = hashed.emplace(std::pair{e->frame_offset, e->size}, crc32c(view)).first;
                }
                if (it->second != e->crc) {
                    return mismatch();
                }
                if (auto r = each(*e, view, Piece{0, true}); !r) {
                    return r;
                }
                continue;
            }
            // A piece of a split file: the whole frame (parse_index checked the sizes).
            const auto k = f - e->frame;
            const bool last = k + 1 == e->frames;
            const SplitRange range{e->frame, e->frames};
            auto done = fed.find(range);
            if (done == fed.end()) {
                auto &crc = running[range];
                crc.update(raw);
                std::optional<std::uint32_t> value;
                if (last) {
                    value = crc.value();
                    running.erase(range);
                }
                done = fed.emplace(range, value).first;
            }
            if (last && done->second != e->crc) {
                return mismatch();
            }
            const auto offset = static_cast<std::uint64_t>(k) * frame_limit(fields);
            if (auto r = each(*e, raw, Piece{offset, last}); !r) {
                return r;
            }
        }
        if (keep_stored) {
            if (auto r = on_stored(f, *stored); !r) {
                return r;
            }
        }
    }
    if (!running.empty()) {
        return std::unexpected(Error{ErrorCode::integrity_error, "solid archive: a split file ended early"});
    }
    return {};
}
} // namespace seedarc::experimental::solid
