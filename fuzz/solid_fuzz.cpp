// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: libseedarc's solid recipe archive reader (port plan P3; docs/core-port-plan.md §7).
// The archive bytes go through the same index checks as describe / verify / extract, then every
// frame is decoded and every file checked against its CRC32C, all in memory.
#include "solid/addition_writer.hpp"
#include "solid/decode.hpp"
#include "solid/inspect.hpp"
#include "solid/pack.hpp"
#include "solid/recovery.hpp"
#include "solid/repair.hpp"
#include "solid/salvage.hpp"
#include "solid/splice.hpp"
#include "solid/volumes.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <utility>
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
// The same for version 2: additions chosen by the input's bytes, written out in memory. The caller
// has decoded every frame.
void split_property_2(solid::ArchiveFile &archive, std::span<const std::byte> bytes) {
    const auto &m = archive.index;
    std::vector<solid::AdditionCopy> parts;
    for (std::uint32_t g = 0; g < m.generations.size(); ++g) {
        if ((std::to_integer<unsigned>(bytes[(g * 13 + 5) % bytes.size()]) & 1U) != 0) {
            parts.push_back({g, m.additions[g].directories});
        }
    }
    if (parts.empty()) {
        parts.push_back({0, m.additions[0].directories});
    }
    const bool all = parts.size() == m.generations.size();
    const bool bare = (std::to_integer<unsigned>(bytes[bytes.size() / 2]) & 1U) != 0;
    for (auto &p : parts) {
        p.content_only = bare;
        if (!bare) {
            p.recovery = m.additions[p.generation].recovery;
        }
    }
    const auto head = solid::header_v2();
    std::vector<std::byte> out(head.begin(), head.end());
    solid::Index moved;
    moved.format = solid::format_version_2;
    solid::AdditionWriter writer{
        {[&out] { return static_cast<std::uint64_t>(out.size()); },
         [&out](std::span<const std::byte> more) -> std::expected<void, seedarc::Error> {
             out.insert(out.end(), more.begin(), more.end());
             return {};
         },
         [&out](std::uint64_t at,
                std::uint64_t size) -> std::expected<std::vector<std::byte>, seedarc::Error> {
             const auto part = std::span{out}.subspan(static_cast<std::size_t>(at),
                                                      static_cast<std::size_t>(size));
             return std::vector<std::byte>(part.begin(), part.end());
         },
         {}},
        moved};
    const auto copied =
        writer.copy(archive, std::move(parts),
                    [](const solid::Entry &, std::span<const std::byte>,
                       const solid::Piece &) -> std::expected<void, seedarc::Error> { return {}; },
                    {}, {});
    require(copied.has_value() && writer.next().has_value());
    const auto reread = solid::open_archive_bytes(out);
    require(reread.has_value() && reread->index.entries == moved.entries &&
            reread->index.frames == moved.frames && reread->index.additions == moved.additions);
    require(!all || (reread->index.entries == m.entries && reread->index.facts == m.facts &&
                     reread->index.additions.back().fingerprint == m.additions.back().fingerprint));
    for (const auto &a : reread->index.additions) {
        require(!bare || (a.note.empty() && !a.added_time && a.table_bytes.empty()));
    }
}

// ADR-0030 section 7: salvage on any bytes. What it plans must be readable, every file whole, and
// the paths allowed. When the archive is intact (`good`), it finds the same files and nothing lost.
void salvage_property(solid::ArchiveFile a, const solid::Index *good) {
    constexpr std::uint64_t frame_limit = std::uint64_t{1} << 20;
    const auto plan = solid::plan_salvage(a, {}, frame_limit);
    if (!plan) {
        require(good == nullptr || good->entries.empty());
        return;
    }
    const auto &m = a.index;
    require(solid::check_paths(m).has_value());
    std::vector<char> frames(m.frames.size(), 0);
    std::uint64_t expected = 0, seen = 0;
    for (const auto &e : m.entries) {
        require(e.frames >= 1 && e.frame < m.frames.size() &&
                e.frames <= m.frames.size() - e.frame);
        std::fill_n(frames.begin() + e.frame, e.frames, char{1});
        expected += e.size;
    }
    const auto visited = solid::visit_files(
        a,
        [&](const solid::Entry &, std::span<const std::byte> piece,
            const solid::Piece &) -> std::expected<void, seedarc::Error> {
            seen += piece.size();
            return {};
        },
        {}, {}, frames);
    require(visited.has_value() && seen == expected);
    if (good != nullptr && std::ranges::all_of(good->frames, [](const solid::Frame &f) {
            return f.raw <= frame_limit;
        })) {
        require(plan->lost.empty() && plan->unexplained_bytes == 0 &&
                m.entries.size() == good->entries.size() && m.directories == good->directories);
    }
}

// ADR-0031: the input as volumes one after another, each as long as its head says. If they open,
// their pieces are an archive with the same index; salvage takes them with any of them missing.
void volumes_property(std::span<const std::byte> bytes) {
    std::vector<std::span<const std::byte>> volumes;
    std::vector<std::byte> joined;
    while (!bytes.empty() && volumes.size() < 16) {
        const auto head = solid::read_volume_head(bytes);
        const auto rest = bytes.size() - std::min(bytes.size(), solid::volume_head_bytes);
        const auto size = !head || head->length > rest
                              ? bytes.size()
                              : solid::volume_head_bytes + static_cast<std::size_t>(head->length);
        volumes.push_back(bytes.first(size));
        if (size > solid::volume_head_bytes) {
            const auto piece = bytes.first(size).subspan(solid::volume_head_bytes);
            joined.insert(joined.end(), piece.begin(), piece.end());
        }
        bytes = bytes.subspan(size);
    }
    if (const auto a = solid::open_volume_bytes(volumes)) {
        const auto whole = solid::open_archive_bytes(joined);
        require(whole.has_value() && solid::same_contents(whole->index, a->index));
    }
    if (auto a = solid::volume_bytes_without_index(volumes)) {
        salvage_property(std::move(*a), nullptr);
    }
}
// ADR-0033: whatever a repair of any bytes gives, it can be read from end to end. A whole archive
// (`good`) stays as it is, also after one byte of what its recovery data covers was changed.
void repair_property(std::span<const std::byte> bytes, bool good, const solid::Index *index) {
    constexpr std::uint64_t most = std::uint64_t{16} << 20;
    const auto mend =
        [&](std::span<const std::byte> from) -> std::optional<std::vector<std::byte>> {
        auto in = solid::bytes_without_index(from);
        auto m = solid::Mended::make(in, {}, {}, most);
        if (!m || m->only_counted() || m->size() > most) {
            return std::nullopt;
        }
        auto all = m->read(0, m->size());
        require(all.has_value());
        return std::move(*all);
    };
    const auto same = [&](const std::optional<std::vector<std::byte>> &got) {
        return got && std::ranges::equal(*got, bytes);
    };
    const auto once = mend(bytes);
    if (!good || index == nullptr || bytes.size() > most ||
        std::ranges::any_of(index->additions,
                            [](const solid::Addition &a) { return a.recovery_bytes == 0; })) {
        return;
    }
    require(same(once));
    std::vector<std::byte> damaged(bytes.begin(), bytes.end());
    const auto at =
        (std::to_integer<std::size_t>(bytes[bytes.size() / 3]) * 65'537U + 11U) % damaged.size();
    damaged[at] ^= std::byte{0x10};
    require(same(mend(damaged)));
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    const std::span<const std::byte> bytes{reinterpret_cast<const std::byte *>(data), size};
    if (size >= solid::header_bytes && solid::is_volume(bytes.first(solid::header_bytes))) {
        volumes_property(bytes);
        return 0;
    }
    auto archive = solid::open_archive_bytes(bytes);
    if (!archive) {
        salvage_property(solid::bytes_without_index(bytes), nullptr);
        repair_property(bytes, false, nullptr);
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
    if (visited && m.format == solid::format_version) { // split takes version 1 only
        split_property(bytes, m);
    }

    if (m.format == solid::format_version_2) { // the front tables too, as verify reads them
        const auto whole = solid::visit_archive(
            *archive,
            [](const solid::Entry &, std::span<const std::byte>,
               const solid::Piece &) -> std::expected<void, seedarc::Error> { return {}; },
            {});
        salvage_property(solid::bytes_without_index(bytes), whole ? &m : nullptr);
        const bool recoverable = solid::check_recovery_data(*archive, {}).has_value();
        repair_property(bytes, whole && recoverable, &m);
        if (visited) {
            split_property_2(*archive, bytes);
        }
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
