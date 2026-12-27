// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/addition_writer.hpp"

#include "seedarc/crc32c.hpp"
#include "solid/recovery.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
Error out_of_step() { return {ErrorCode::integrity_error, "copy out of step"}; }
} // namespace

std::expected<void, Error> AdditionWriter::next(const std::stop_token &stop) {
    return index_.generations.empty() ? std::expected<void, Error>{}
                                      : write_addition_end(out_, index_, stop);
}

// The addition in the index, its frames without their offsets.
std::expected<void, Error> AdditionWriter::begin(const Index &from, AdditionCopy part,
                                                 const std::stop_token &stop) {
    if (auto r = next(stop); !r) {
        return r;
    }
    if (out_.next_addition) {
        out_.next_addition(part.padded, part.recovery);
    }
    const auto &old = from.generations[part.generation];
    const auto &old_addition = from.additions[part.generation];
    if (index_.generations.empty()) {
        index_.history = from.history;
    }
    auto gen = old; // recipe and grouping
    gen.record_offset = out_.bytes_written();
    gen.first_file = static_cast<std::uint32_t>(index_.entries.size());
    gen.end_file = gen.first_file + (old.end_file - old.first_file);
    gen.first_frame = static_cast<std::uint32_t>(index_.frames.size());
    gen.end_frame = gen.first_frame + (old.end_frame - old.first_frame);
    const auto generation = static_cast<std::uint32_t>(index_.generations.size());
    for (auto i = old.first_file; i < old.end_file; ++i) {
        auto e = from.entries[i];
        e.frame = gen.first_frame + (e.frame - old.first_frame);
        index_.entries.push_back(std::move(e));
    }
    for (auto f = old.first_frame; f < old.end_frame; ++f) {
        auto frame = from.frames[f];
        frame.offset = 0; // set when it is written
        frame.generation = generation;
        index_.frames.push_back(frame);
        index_.facts.push_back(from.facts[f]);
    }
    Addition addition;
    addition.directories = std::move(part.directories);
    addition.recovery = part.recovery;
    if (from.history) {
        if (part.override_history) {
            addition.deleted_files = std::move(part.deleted_files);
            addition.deleted_dirs = std::move(part.deleted_dirs);
            addition.refs = std::move(part.refs);
        } else {
            addition.deleted_files = old_addition.deleted_files;
            addition.deleted_dirs = old_addition.deleted_dirs;
            addition.refs = old_addition.refs;
        }
    }
    if (!part.content_only) {
        if (!part.drop_added_time) {
            addition.added_time = old_addition.added_time;
        }
        addition.note = old_addition.note;
        addition.table_bytes.resize(old_addition.table_bytes.size());
        if (!from.history) {
            if (part.override_change_log) {
                addition.change_log = std::move(*part.override_change_log);
            } else if (part.keep_change_log) {
                addition.change_log = old_addition.change_log;
            }
        }
    }
    index_.additions.push_back(std::move(addition));
    index_.generations.push_back(std::move(gen));
    return {};
}

std::expected<void, Error> AdditionWriter::copy(ArchiveFile &from, std::vector<AdditionCopy> parts,
                                                const VisitFile &each, const std::stop_token &stop,
                                                const DecodeOptions &options) {
    const auto &m = from.index;
    std::vector<char> wanted(m.frames.size(), 0);
    for (const auto &p : parts) {
        const auto &g = m.generations[p.generation];
        std::fill(wanted.begin() + g.first_frame, wanted.begin() + g.end_frame, char{1});
    }
    // The tables hold the CRC32C of each piece of a split file, which the index does not.
    std::vector<std::uint32_t> piece_crc(m.frames.size(), 0);
    std::vector<char> hashed(m.frames.size(), 0);
    const VisitFile with_pieces = [&](const Entry &e, std::span<const std::byte> bytes,
                                      Piece piece) -> std::expected<void, Error> {
        if (e.frames > 1 && !m.additions[m.frames[e.frame].generation].table_bytes.empty()) {
            const auto f = static_cast<std::size_t>(e.frame + piece.offset / m.frames[e.frame].raw);
            if (hashed[f] == 0) { // once, however many aliases name it
                hashed[f] = 1;
                piece_crc[f] = crc32c(bytes);
            }
        }
        return each(e, bytes, std::move(piece));
    };
    std::size_t started = 0; // parts begun
    std::optional<FrameFiles> files;
    const auto start_next = [&]() -> std::expected<void, Error> {
        files.reset(); // points into the index's entries
        if (auto r = begin(m, std::move(parts[started]), stop); !r) {
            return r;
        }
        ++started;
        const auto &gen = index_.generations.back();
        if (!index_.additions.back().table_bytes.empty()) {
            files.emplace(
                std::span{index_.entries}.subspan(gen.first_file, gen.end_file - gen.first_file),
                gen.first_frame, gen.end_frame - gen.first_frame);
        }
        return {};
    };
    const VisitStored stored = [&](std::size_t f,
                                   std::span<const std::byte> bytes) -> std::expected<void, Error> {
        while (started == 0 || parts[started - 1].generation != m.frames[f].generation) {
            if (started == parts.size()) {
                return std::unexpected(out_of_step());
            }
            if (auto r = start_next(); !r) {
                return r;
            }
        }
        const auto &gen = index_.generations.back();
        const auto n = static_cast<std::uint32_t>(
            f - m.generations[m.frames[f].generation].first_frame); // in its addition
        auto &frame = index_.frames[gen.first_frame + n];
        if (bytes.size() != frame.stored) {
            return std::unexpected(out_of_step());
        }
        if (files) {
            const auto table = front_table_record(
                out_.bytes_written(), frame.generation, gen.recipe, gen.first_frame, n, frame,
                index_.facts[gen.first_frame + n], files->of(n), piece_crc[f]);
            if (!table) {
                return std::unexpected(table.error());
            }
            if (auto r = out_.append(*table); !r) {
                return r;
            }
            index_.additions.back().table_bytes[n] = static_cast<std::uint32_t>(table->size());
        }
        frame.offset = out_.bytes_written();
        return out_.append(bytes);
    };
    if (auto r = visit_files(from, with_pieces, stop, stored, wanted, options); !r) {
        return r;
    }
    while (started < parts.size()) { // without frames
        if (auto r = start_next(); !r) {
            return r;
        }
    }
    return {};
}
} // namespace seedarc::experimental::solid
