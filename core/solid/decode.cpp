// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/decode.hpp"

#include "codec/solid.hpp"
#include "seedarc/archive.hpp"

#include <ios>
#include <new>

namespace seedarc::experimental::solid {
namespace {
std::expected<std::vector<std::byte>, Error> read_at(std::ifstream &in, std::uint64_t offset,
                                                     std::uint64_t size) {
    try {
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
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
    if (a.size < header_bytes + footer_bytes) {
        return std::unexpected(malformed("not a SeedArc solid archive (too short)"));
    }
    auto head = read_at(a.stream, 0, header_bytes);
    if (!head) {
        return std::unexpected(head.error());
    }
    if (auto h = check_header(*head); !h) {
        return std::unexpected(h.error());
    }
    auto foot = read_at(a.stream, a.size - footer_bytes, footer_bytes);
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
    auto stored = read_at(a.stream, footer->trailer_offset, footer->trailer_size);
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
    const auto body = gen_body_length(*raw);
    if (!body) {
        return std::unexpected(body.error());
    }
    const auto record_size = record_overhead + *body;
    if (footer->trailer_offset - header_bytes < record_size) {
        return std::unexpected(malformed("generation record outside the archive"));
    }
    auto record = read_at(a.stream, header_bytes, record_size);
    if (!record) {
        return std::unexpected(record.error());
    }
    auto index = parse_index(*head, *record, *raw, *footer);
    if (!index) {
        return std::unexpected(index.error());
    }
    a.index = std::move(*index);
    return a;
}

std::expected<void, Error> visit_files(ArchiveFile &archive, const VisitFile &each,
                                       std::stop_token stop) {
    const auto &m = archive.index;
    std::vector<std::vector<const Entry *>> members(m.frames.size());
    for (const auto &e : m.entries) {
        members[e.frame].push_back(&e); // parse_index checked every frame index
    }
    for (std::size_t f = 0; f < m.frames.size(); ++f) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "reading cancelled"});
        }
        const auto &frame = m.frames[f];
        auto stored = read_at(archive.stream, frame.offset, frame.stored);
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
        if (auto d = codec::decompress_solid_codec(m.recipe.fields.codec, *stored, raw); !d) {
            return std::unexpected(Error{ErrorCode::integrity_error,
                                         "solid archive: frame " + std::to_string(f) +
                                             " does not decode: " + d.error().message});
        }
        stored->clear();
        stored->shrink_to_fit();
        for (const auto *e : members[f]) {
            const auto view = std::span<const std::byte>{raw}.subspan(
                static_cast<std::size_t>(e->frame_offset), static_cast<std::size_t>(e->size));
            if (crc32c(view) != e->crc) {
                return std::unexpected(Error{ErrorCode::integrity_error,
                                             "solid archive: file checksum mismatch: " + e->path});
            }
            if (auto r = each(*e, view); !r) {
                return r;
            }
        }
    }
    return {};
}
} // namespace seedarc::experimental::solid
