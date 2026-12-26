// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: encrypted archives (ADR-0034), in memory, with the password "fuzz". Three kinds of
// inputs:
//   an encrypted archive   opened, unlocked, repaired and salvaged, whatever is wrong with it;
//   volumes                one after another, as in the solid target;
//   'P', a plan, any bytes the bytes are sealed properly as if they were a plain archive, so that
//                          what is wrong inside is reached; then damaged as the plan says.
//   plan (15 bytes)        flags (bit 0: padded, bit 1: recovery data) | its percentage | how many
//                          of three damages | each: kind and length (1), place (3, big-endian)
#include "archive_properties.hpp"
#include "codec/sha256.hpp"
#include "solid/encrypted_salvage.hpp"
#include "solid/encryption.hpp"
#include "solid/encryption_format.hpp"
#include "solid/pack.hpp"
#include "solid/recovery.hpp"

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>

using namespace seedarc::experimental;

namespace {
using fuzz::Bytes;
using fuzz::require;
using fuzz::View;
const std::string password = "fuzz";
constexpr solid::KeyCost cheap{solid::min_key_memory_kib, 1};
constexpr std::size_t plan_bytes = 16;

unsigned at(View bytes, std::size_t i) { return std::to_integer<unsigned>(bytes[i]); }

// Whether any key parameters in it ask for more than the least cost: allowed, but up to 1 GiB and
// ten passes would only test Argon2id.
bool expensive(View bytes) {
    const auto text = std::string_view{reinterpret_cast<const char *>(bytes.data()), bytes.size()};
    for (auto p = text.find("SARCENC2"); p != std::string_view::npos;
         p = text.find("SARCENC2", p + 1)) {
        if (bytes.size() - p < solid::key_parameters_bytes) {
            return false;
        }
        const auto cost =
            solid::sealed::read_parameters(bytes.subspan(p, solid::key_parameters_bytes));
        if (cost && (cost->memory_kib > cheap.memory_kib || cost->passes > cheap.passes)) {
            return true;
        }
    }
    return false;
}

solid::ReadAt reader(View bytes) {
    return [bytes](std::uint64_t offset,
                   std::uint64_t size) -> std::expected<Bytes, seedarc::Error> {
        require(offset <= bytes.size() && size <= bytes.size() - offset); // checked by the reader
        const auto part =
            bytes.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(size));
        return Bytes(part.begin(), part.end());
    };
}

// The plain archive is whole: every frame, file and front table.
bool whole(solid::ArchiveFile &a) {
    std::uint64_t raw = 0, files = 0;
    for (const auto &f : a.index.frames) {
        if (f.raw > fuzz::salvage_frame_limit) {
            return false;
        }
        raw += f.raw;
    }
    for (const auto &e : a.index.entries) {
        files += e.size;
    }
    constexpr std::uint64_t most = std::uint64_t{64} << 20;
    return raw <= most && files <= most &&
           solid::visit_archive(a,
                                [](const solid::Entry &, View, const solid::Piece &)
                                    -> std::expected<void, seedarc::Error> { return {}; },
                                {})
               .has_value();
}

struct Salvaged {
    solid::Index index;
    bool complete = false;
};
std::optional<Salvaged> salvage(solid::ArchiveFile outer) {
    const auto was = solid::was_encrypted(outer, {});
    require(was.has_value());
    if (*was == solid::Encrypted::no) {
        return std::nullopt;
    }
    auto remains = solid::open_remains(std::move(outer), password, {});
    if (!remains) {
        return std::nullopt;
    }
    const auto plan = fuzz::salvaged(remains->plain);
    if (!plan) {
        return std::nullopt;
    }
    return Salvaged{std::move(remains->plain.index),
                    plan->lost.empty() && plan->unexplained_bytes == 0 &&
                        plan->possibly_stale.empty() && plan->undetermined_records.empty() &&
                        !plan->tail_uncertain && remains->lost_bytes == 0};
}

// An archive in the format, whoever made it.
void outer_property(View bytes) {
    bool recoverable = false;
    auto archive = solid::EncryptedArchive::open(reader(bytes), bytes.size());
    if (archive) {
        std::uint64_t end = solid::sealed::first_segment;
        bool all_protected = true;
        for (const auto &s : archive->segments()) {
            require(s.head_at == end && s.end() > end && s.end() <= bytes.size());
            end = s.end();
            all_protected = all_protected && s.recovery_bytes != 0;
        }
        require(end == bytes.size() && archive->outline().ends.back() == end);
        recoverable = archive->check_recovery({}).has_value();
        if (archive->unlock(password)) {
            const auto &m = *archive;
            require(m.segments().back().start + m.segments().back().length == m.size());
            if (archive->size() <= std::uint64_t{16} << 20) {
                (void)archive->read(0, archive->size());
            }
            (void)archive->check_padding({});
        }
        if (all_protected && recoverable) {
            fuzz::repair_property(bytes);
        }
    } else {
        (void)fuzz::mended(bytes);
    }
    if (auto opened = solid::open_sealed(reader(bytes), bytes.size(), password)) {
        // Recovery data that was changed may hold heads that belong nowhere.
        if (recoverable && whole(opened->file) && opened->locked->archive.check_padding({})) {
            const auto saved = salvage(solid::bytes_without_index(bytes));
            const auto &m = opened->file.index;
            std::size_t expected_entries = m.entries.size();
            if (m.history) {
                const auto snap = solid::resolve_snapshot(
                    m, static_cast<std::uint32_t>(m.generations.size() - 1));
                require(snap.has_value());
                expected_entries = snap->files.size();
            }
            require(expected_entries == 0 ||
                    (saved && saved->complete && saved->index.entries.size() == expected_entries));
            return;
        }
    }
    (void)salvage(solid::bytes_without_index(bytes));
}

void volumes_property(View bytes) {
    const auto in = fuzz::volumes_in(bytes);
    if (auto a = solid::volume_bytes_without_index(in.volumes)) {
        (void)salvage(std::move(*a));
    }
    if (auto a = solid::volume_bytes_without_index(in.volumes)) {
        (void)fuzz::mended(std::move(*a));
    }
}

// `plain` in additions that end at `ends`.
std::optional<Bytes> seal(View plain, const std::vector<std::uint64_t> &ends, bool padded,
                          const solid::RecoverySetting &recovery) {
    Bytes out;
    const auto append = [&out](View more) -> std::expected<void, seedarc::Error> {
        out.insert(out.end(), more.begin(), more.end());
        return {};
    };
    std::uint32_t next = 0;
    auto e = solid::Encryptor::make(
        append, password, cheap,
        [&next](std::span<std::byte> to) -> std::expected<void, seedarc::Error> {
            Bytes seed;
            solid::put(seed, next++, 4);
            const auto digest = codec::sha256({seed});
            std::ranges::copy(std::span{digest}.first(to.size()), to.begin());
            return {};
        });
    require(e.has_value());
    std::uint64_t start = 0;
    for (const auto end : ends) {
        const auto part =
            plain.subspan(static_cast<std::size_t>(start), static_cast<std::size_t>(end - start));
        start = end;
        require(e->begin_addition(padded, recovery).has_value() && e->append(part).has_value());
        const auto done = e->end_addition(
            [&](const solid::Encryptor::OuterEnd &mark) -> std::expected<void, seedarc::Error> {
                if (!mark.recovery) {
                    return {};
                }
                const solid::ArchiveSink sink{
                    [&out] { return static_cast<std::uint64_t>(out.size()); },
                    append,
                    [&out](std::uint64_t from, std::uint64_t size) {
                        return reader(out)(from, size);
                    },
                    {}};
                return solid::write_recovery(sink, *mark.recovery, mark.mark, {});
            });
        if (!done) {
            return std::nullopt;
        }
    }
    return out;
}

// Damage number `n` of the plan. False: bytes moved, so that what is left may be a whole archive.
bool damage(Bytes &bytes, View plan, std::size_t n) {
    const auto what = at(plan, 4 + 4 * n);
    const auto place =
        std::size_t{at(plan, 5 + 4 * n)} << 16 | at(plan, 6 + 4 * n) << 8 | at(plan, 7 + 4 * n);
    if (bytes.empty()) {
        return false;
    }
    const auto from = place % bytes.size();
    const auto size = std::min(std::size_t{1} << (what >> 3U) % 17, bytes.size() - from);
    const auto begin = bytes.begin() + static_cast<std::ptrdiff_t>(from);
    const auto end = begin + static_cast<std::ptrdiff_t>(size);
    switch (what & 7U) {
    case 0:
        *begin ^= std::byte{1};
        return true;
    case 1:
        std::ranges::transform(begin, end, begin, [i = 0U](std::byte b) mutable {
            return b ^ static_cast<std::byte>(i++ * 41U + 7U);
        });
        return true;
    case 2:
        std::fill(begin, end, std::byte{0});
        return true;
    case 3:
        bytes.erase(begin, bytes.end());
        return false;
    case 4:
        bytes.erase(begin, end);
        return false;
    case 5: {
        const Bytes part(begin, end); // a piece of it once more, at the end
        bytes.insert(bytes.end(), part.begin(), part.end());
        return true;
    }
    default: { // or in another place
        const Bytes part(begin, end);
        std::ranges::copy(part, bytes.begin() + static_cast<std::ptrdiff_t>(
                                                    (from * 7 + 13) % (bytes.size() - size + 1)));
        return false;
    }
    }
}

void sealed_property(View input) {
    const auto plan = input.first(plan_bytes);
    const auto plain = input.subspan(plan_bytes);
    if (plain.empty()) {
        return;
    }
    // Where its additions end when it opens; else the plan's last place is one such end.
    auto alone = solid::open_archive_bytes(plain);
    std::vector<std::uint64_t> ends;
    if (alone && alone->index.format == solid::format_version_2) {
        for (const auto &a : alone->index.additions) {
            ends.push_back(solid::addition_end(a));
        }
        require(ends.back() == plain.size());
    } else {
        const auto cut = (at(plan, 14) << 8 | at(plan, 15)) % plain.size();
        if (cut != 0) {
            ends.push_back(cut);
        }
        ends.push_back(plain.size());
    }
    const bool padded = (at(plan, 1) & 1U) != 0;
    solid::RecoverySetting recovery;
    if ((at(plan, 1) & 2U) != 0) {
        recovery = {Recovery::Kind::percent, static_cast<std::uint16_t>(at(plan, 2) % 100 + 1), 0};
    }
    const auto made = seal(plain, ends, padded, recovery);
    if (!made) {
        return;
    }
    // Sealed or not, the reader says the same of the archive, but for recovery data inside.
    const bool inner_recovery =
        alone && std::ranges::any_of(alone->index.additions, [](const solid::Addition &a) {
            return a.recovery.kind != Recovery::Kind::none;
        });
    auto opened = solid::open_sealed(reader(*made), made->size(), password);
    const bool right = alone && alone->index.format == solid::format_version_2;
    require(inner_recovery || opened.has_value() == right);
    bool good = false;
    if (opened && right && !inner_recovery) {
        require(opened->file.index.entries == alone->index.entries &&
                opened->file.index.frames == alone->index.frames &&
                opened->locked->archive.check_padding({}).has_value() &&
                opened->locked->archive.check_recovery({}).has_value());
        good = whole(opened->file);
    }
    auto bytes = *made;
    bool in_place = true;
    const auto count = at(plan, 3) % 4;
    for (std::size_t n = 0; n < count; ++n) {
        in_place = damage(bytes, plan, n) && in_place;
    }
    if (recovery.kind != Recovery::Kind::none) {
        const auto back = fuzz::mended(bytes);
        // One byte is always brought back.
        require(count > 1 || (count == 1 && (at(plan, 4) & 7U) != 0) || back == made);
    }
    const auto saved = salvage(solid::bytes_without_index(bytes));
    if (!good) {
        return;
    }
    // Only files as they are in the archive are saved, and all of them if it says so.
    const auto &m = alone->index;
    if (m.history) {
        const auto snap =
            solid::resolve_snapshot(m, static_cast<std::uint32_t>(m.generations.size() - 1));
        require(snap.has_value());
        if (saved) {
            std::set<std::tuple<std::string_view, std::uint64_t, std::uint32_t>> allowed;
            for (const auto &e : m.entries) {
                allowed.emplace(e.path, e.size, e.crc);
            }
            for (const auto &a : m.additions) {
                for (const auto &ref : a.refs) {
                    const auto &src =
                        m.entries[m.generations[ref.target_gen].first_file + ref.target_entry];
                    allowed.emplace(ref.path, src.size, src.crc);
                }
            }
            for (const auto &e : saved->index.entries) {
                require(allowed.contains({e.path, e.size, e.crc}));
            }
            require(!in_place || !saved->complete ||
                    saved->index.entries.size() == snap->files.size());
        }
        require(count != 0 || snap->files.empty() || (saved && saved->complete));
    } else {
        const auto &entries = m.entries;
        if (saved) {
            std::map<std::string_view, const solid::Entry *> by_path;
            for (const auto &e : entries) {
                by_path.emplace(e.path, &e);
            }
            for (const auto &e : saved->index.entries) {
                const auto it = by_path.find(e.path);
                require(it != by_path.end() && it->second->size == e.size &&
                        it->second->crc == e.crc);
            }
            require(!in_place || !saved->complete || saved->index.entries.size() == entries.size());
        }
        require(count != 0 || entries.empty() || (saved && saved->complete));
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    const View bytes{reinterpret_cast<const std::byte *>(data), size};
    if (size > plan_bytes && data[0] == 'P') {
        if (!expensive(bytes.subspan(plan_bytes))) {
            sealed_property(bytes);
        }
        return 0;
    }
    if (expensive(bytes)) {
        return 0;
    }
    if (size >= solid::header_bytes && solid::is_volume(bytes.first(solid::header_bytes))) {
        volumes_property(bytes);
    } else {
        outer_property(bytes);
    }
    return 0;
}
