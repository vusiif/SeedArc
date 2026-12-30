// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: libseedarc's solid recipe archive reader (port plan P3; docs/core-port-plan.md §7).
// The archive bytes go through the same index checks as describe / verify / extract, then every
// frame is decoded and every file checked against its CRC32C, all in memory.
#include "solid/decode.hpp"
#include "solid/inspect.hpp"
#include "solid/remove.hpp"
#include "solid/splice.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <span>
#include <string>
#include <vector>

using namespace seedarc::experimental;

namespace {
void require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

// Frames may declare up to 1 GiB (the reader's limit, allocated before decoding); the fuzzer
// skips decoding such inputs so its memory limit measures leaks, not that design limit.
constexpr std::uint64_t fuzz_frame_limit = std::uint64_t{64} << 20;

// ADR-0020: split, in memory. Generations chosen by the input's bytes (the first one when none
// is) are moved into a new archive the way split_archive writes it: header, each GEN record and
// its frames' stored bytes as they are, then the trailer. The reader must accept it with exactly
// the index planned; the frames are not decoded again (the caller has decoded them all).
void split_property(std::span<const std::byte> bytes, const solid::Index &m) {
    std::vector<solid::GenerationRef> parts;
    for (std::uint32_t g = 0; g < m.generations.size(); ++g) {
        if ((std::to_integer<unsigned>(bytes[(g * 13 + 5) % bytes.size()]) & 1U) != 0) {
            parts.push_back({&m, g});
        }
    }
    if (parts.empty()) {
        parts.push_back({&m, 0});
    }
    auto moved = solid::moved_index(parts);
    require(moved.has_value()); // within every limit the source met
    moved->directories = parts.size() == m.generations.size()
                             ? m.directories
                             : solid::split_directories(*moved, m.directories);
    if (moved->entries.empty() && moved->directories.empty()) {
        return; // split_archive refuses this (invalid_argument)
    }
    const auto head = solid::header(moved->trailer_level);
    std::vector<std::byte> out(head.begin(), head.end());
    for (std::size_t n = 0; n < parts.size(); ++n) {
        const auto &old = m.generations[parts[n].generation];
        const auto record = solid::gen_record(moved->generations[n].body);
        require(out.size() == moved->generations[n].record_offset);
        out.insert(out.end(), record.begin(), record.end());
        // The old generation's frames, back to back from its data start to the next record.
        const auto end = old.end_frame > old.first_frame ? m.frames[old.end_frame - 1].offset +
                                                               m.frames[old.end_frame - 1].stored
                                                         : old.data_start();
        const auto frames = bytes.subspan(static_cast<std::size_t>(old.data_start()),
                                          static_cast<std::size_t>(end - old.data_start()));
        out.insert(out.end(), frames.begin(), frames.end());
    }
    require(out.size() == moved->trailer_offset);
    const auto tail = solid::tail(*moved);
    require(tail.has_value());
    out.insert(out.end(), tail->begin(), tail->end());
    const auto reread = solid::open_archive_bytes(out);
    require(reread.has_value() && reread->index.generations == moved->generations &&
            reread->index.entries == moved->entries && reread->index.frames == moved->frames &&
            reread->index.directories == moved->directories);
}

// ADR-0020: two-archive splice in memory. When an archive has at least two generations, split it
// into two independent archives and splice their generations back together via moved_index.
void splice_two_property(std::span<const std::byte> bytes, const solid::Index &m) {
    if (m.generations.size() < 2) {
        return;
    }
    const auto mid = static_cast<std::uint32_t>(m.generations.size() / 2);
    auto build_slice = [&](std::uint32_t first, std::uint32_t last) -> std::vector<std::byte> {
        std::vector<solid::GenerationRef> parts;
        for (std::uint32_t g = first; g < last; ++g) {
            parts.push_back({&m, g});
        }
        auto moved = solid::moved_index(parts);
        require(moved.has_value());
        moved->directories = solid::split_directories(*moved, m.directories);
        if (moved->entries.empty() && moved->directories.empty()) {
            return {};
        }
        const auto head = solid::header(moved->trailer_level);
        std::vector<std::byte> out(head.begin(), head.end());
        for (std::size_t n = 0; n < parts.size(); ++n) {
            const auto &old = m.generations[parts[n].generation];
            const auto record = solid::gen_record(moved->generations[n].body);
            out.insert(out.end(), record.begin(), record.end());
            const auto end =
                old.end_frame > old.first_frame
                    ? m.frames[old.end_frame - 1].offset + m.frames[old.end_frame - 1].stored
                    : old.data_start();
            const auto frames = bytes.subspan(static_cast<std::size_t>(old.data_start()),
                                              static_cast<std::size_t>(end - old.data_start()));
            out.insert(out.end(), frames.begin(), frames.end());
        }
        const auto tail = solid::tail(*moved);
        require(tail.has_value());
        out.insert(out.end(), tail->begin(), tail->end());
        return out;
    };
    const auto left_bytes = build_slice(0, mid);
    const auto right_bytes = build_slice(mid, static_cast<std::uint32_t>(m.generations.size()));
    if (left_bytes.empty() || right_bytes.empty()) {
        return;
    }
    const auto left = solid::open_archive_bytes(left_bytes);
    const auto right = solid::open_archive_bytes(right_bytes);
    require(left.has_value() && right.has_value());

    std::vector<solid::GenerationRef> parts;
    for (std::uint32_t g = 0; g < left->index.generations.size(); ++g) {
        parts.push_back({&left->index, g});
    }
    for (std::uint32_t g = 0; g < right->index.generations.size(); ++g) {
        parts.push_back({&right->index, g});
    }
    auto spliced = solid::moved_index(parts);
    require(spliced.has_value());
    spliced->directories = m.directories;
    const auto head = solid::header(spliced->trailer_level);
    std::vector<std::byte> out(head.begin(), head.end());
    for (std::size_t n = 0; n < parts.size(); ++n) {
        const auto &src_idx = *parts[n].index;
        const std::span<const std::byte> src_bytes = parts[n].index == &left->index
                                                         ? std::span<const std::byte>{left_bytes}
                                                         : std::span<const std::byte>{right_bytes};
        const auto &old = src_idx.generations[parts[n].generation];
        const auto record = solid::gen_record(spliced->generations[n].body);
        require(out.size() == spliced->generations[n].record_offset);
        out.insert(out.end(), record.begin(), record.end());
        const auto end = old.end_frame > old.first_frame
                             ? src_idx.frames[old.end_frame - 1].offset +
                                   src_idx.frames[old.end_frame - 1].stored
                             : old.data_start();
        const auto frames = src_bytes.subspan(static_cast<std::size_t>(old.data_start()),
                                              static_cast<std::size_t>(end - old.data_start()));
        out.insert(out.end(), frames.begin(), frames.end());
    }
    require(out.size() == spliced->trailer_offset);
    const auto tail = solid::tail(*spliced);
    require(tail.has_value());
    out.insert(out.end(), tail->begin(), tail->end());
    const auto reread = solid::open_archive_bytes(out);
    require(reread.has_value() && reread->index.generations == spliced->generations &&
            reread->index.entries == spliced->entries && reread->index.frames == spliced->frames &&
            reread->index.directories == spliced->directories);
}

// ADR-0021: pure removal planning invariants on any accepted index.
void remove_plan_property(const solid::Index &m, std::span<const std::string> paths) {
    const auto sel = solid::plan_removal(m, paths);
    require(sel.removed_files.size() == m.entries.size() &&
            sel.removed_dirs.size() == m.directories.size());
    if (sel.issues.empty()) {
        require(sel.removed_file_count + sel.kept_files == m.entries.size());
        require(sel.kept_files > 0 || !sel.new_directories.empty());
        require(sel.new_directories.size() <= max_archive_files);
        require(sel.generations.size() == m.generations.size());
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    const std::span<const std::byte> bytes{reinterpret_cast<const std::byte *>(data), size};
    auto archive = solid::open_archive_bytes(bytes);
    if (!archive) {
        return 0;
    }
    // Properties of an accepted index: every frame lies inside its generation's data area and
    // every entry inside the archive's frames.
    const auto &m = archive->index;
    require(!m.generations.empty() && m.generations.size() <= solid::max_generations);
    std::uint64_t raw_total = 0;
    for (std::size_t i = 0; i < m.frames.size(); ++i) {
        const auto &f = m.frames[i];
        require(f.generation < m.generations.size());
        const auto &g = m.generation_of(f);
        require(i >= g.first_frame && i < g.end_frame);
        require(f.offset >= g.data_start() && f.offset <= m.trailer_offset &&
                f.stored <= m.trailer_offset - f.offset);
        if (f.raw > fuzz_frame_limit) {
            return 0;
        }
        raw_total += f.raw;
    }
    for (const auto &e : m.entries) {
        require(e.frames >= 1 && e.frame < m.frames.size() &&
                e.frames <= m.frames.size() - e.frame);
        if (e.frames == 1) {
            const auto raw = m.frames[e.frame].raw;
            require(e.frame_offset <= raw && e.size <= raw - e.frame_offset);
        } else {
            // A split file fills its frames exactly (P6).
            std::uint64_t sum = 0;
            for (std::uint32_t k = 0; k < e.frames; ++k) {
                sum += m.frames[e.frame + k].raw;
            }
            require(e.frame_offset == 0 && sum == e.size);
        }
    }
    if (raw_total > 4 * fuzz_frame_limit) {
        return 0;
    }
    std::uint64_t seen = 0, bytes_seen = 0, expected_bytes = 0;
    for (const auto &e : m.entries) {
        expected_bytes += e.size;
    }
    // Aliases may point many entries at one large frame, and each is checked against its CRC32C:
    // a small input could ask for far more hashing than the frames hold and time out (REV-002).
    // Bound the bytes visited like the bytes decoded. (Sizes are bounded by their frames, which
    // are bounded above, so the sum cannot wrap before this check.)
    if (expected_bytes > 4 * fuzz_frame_limit) {
        return 0;
    }
    // list (REV-002 3.3 item 9): one line per entry, frame ranges as the index gives them.
    // Review 2026-12-14 R29: an accepted index always lists (sizes are bounded above).
    const auto listed = solid::listing_of(m);
    require(listed.has_value());
    {
        require(listed->files.size() == m.entries.size() &&
                listed->empty_directories.size() == m.directories.size());
        for (std::size_t i = 0; i < m.entries.size(); ++i) {
            const auto &f = listed->files[i];
            require(f.first_frame == m.entries[i].frame && f.frames == m.entries[i].frames &&
                    f.decode_bytes >= f.size);
        }
    }

    // Odd-sized inputs take the parallel decoder (DES-003: one reader, decoding threads, delivery
    // in frame order), even-sized ones the sequential path, so both stay under the fuzzer and a
    // given input always takes the same one.
    solid::DecodeOptions options;
    options.jobs = (size & 1U) != 0 ? 2 : 1;
    // The stored bytes handed to on_stored are the frame's bytes in the archive, frame by frame
    // in order: what append copies into a new archive (P7).
    std::size_t next_stored = 0;
    const solid::VisitStored stored =
        [&](std::size_t f,
            std::span<const std::byte> frame) -> std::expected<void, seedarc::Error> {
        require(
            f == next_stored++ && frame.size() == m.frames[f].stored &&
            std::ranges::equal(
                frame, bytes.subspan(static_cast<std::size_t>(m.frames[f].offset), frame.size())));
        return {};
    };
    const auto visited = solid::visit_files(
        *archive,
        [&](const solid::Entry &, std::span<const std::byte> piece,
            const solid::Piece &where) -> std::expected<void, seedarc::Error> {
            seen += where.last ? 1 : 0;
            bytes_seen += piece.size();
            return {};
        },
        {}, stored, {}, options);
    require(!visited || (seen == m.entries.size() && bytes_seen == expected_bytes &&
                         next_stored == m.frames.size()));
    // Review 2026-12-14 R29: the other decoder on the same input, as a differential check. Both
    // must succeed or fail alike (code and message), and deliver the same pieces.
    {
        solid::DecodeOptions other;
        other.jobs = options.jobs == 1 ? 2 : 1;
        std::uint64_t other_seen = 0, other_bytes = 0;
        const auto again = solid::visit_files(
            *archive,
            [&](const solid::Entry &, std::span<const std::byte> piece,
                const solid::Piece &where) -> std::expected<void, seedarc::Error> {
                other_seen += where.last ? 1 : 0;
                other_bytes += piece.size();
                return {};
            },
            {}, {}, {}, other);
        require(again.has_value() == visited.has_value());
        require(visited ? (other_seen == seen && other_bytes == bytes_seen)
                        : (again.error().code == visited.error().code &&
                           again.error().message == visited.error().message));
    }
    if (visited) {
        split_property(bytes, m);
        splice_two_property(bytes, m);
    }

    // A selection, as extract builds it: input bytes choose which paths to name, whole or cut to
    // a directory above. Every picked file arrives whole; only picked frames are decoded.
    if (m.entries.empty() || size < 2) {
        return 0;
    }
    std::vector<std::string> paths;
    for (std::size_t i = 0; i < m.entries.size() && paths.size() < 8; ++i) {
        const auto choice = data[(i * 7) % size];
        if ((choice & 3U) == 0) {
            const auto &path = m.entries[i].path;
            const auto slash = path.find('/');
            paths.push_back((choice & 4U) != 0 && slash != std::string::npos
                                ? path.substr(0, slash) + "/"
                                : path);
        }
    }
    if (paths.empty()) {
        paths.push_back(m.entries[data[size - 1] % m.entries.size()].path);
    }
    const auto picked = solid::pick(m, paths);
    require(picked.has_value()); // every name was taken from the archive
    remove_plan_property(m, paths);
    std::uint64_t picked_files = 0;
    for (std::size_t i = 0; i < m.entries.size(); ++i) {
        if (picked->files[i] != 0) {
            ++picked_files;
            const auto &e = m.entries[i];
            for (std::uint32_t k = 0; k < e.frames; ++k) {
                require(picked->frames[e.frame + k] != 0);
            }
        }
    }
    std::uint64_t picked_seen = 0;
    const auto selected = solid::visit_files(
        *archive,
        [&](const solid::Entry &e, std::span<const std::byte>,
            const solid::Piece &where) -> std::expected<void, seedarc::Error> {
            const auto i = static_cast<std::size_t>(&e - m.entries.data());
            require(i < m.entries.size() && picked->frames[e.frame] != 0);
            picked_seen += where.last && picked->files[i] != 0 ? 1 : 0;
            return {};
        },
        {}, {}, picked->frames, options);
    // A selection decodes a subset of what the whole archive decodes, so it cannot fail where
    // the whole visit succeeded.
    require(!visited || (selected && picked_seen == picked_files));
    return 0;
}
