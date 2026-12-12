// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: libseedarc's solid recipe archive reader (port plan P3; docs/core-port-plan.md §7).
// The archive bytes go through the same index checks as describe / verify / extract, then every
// frame is decoded and every file checked against its CRC32C, all in memory.
#include "solid/decode.hpp"
#include "solid/inspect.hpp"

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
        require(e.frames >= 1 && e.frame < m.frames.size() && e.frames <= m.frames.size() - e.frame);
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
    if (const auto listed = solid::listing_of(m)) {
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
    const solid::VisitStored stored = [&](std::size_t f, std::span<const std::byte> frame)
        -> std::expected<void, seedarc::Error> {
        require(f == next_stored++ && frame.size() == m.frames[f].stored &&
                std::ranges::equal(frame, bytes.subspan(static_cast<std::size_t>(m.frames[f].offset),
                                                        frame.size())));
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
