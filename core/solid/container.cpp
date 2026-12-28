// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/container.hpp"

#include "codec/solid.hpp"
#include "seedarc/archive_path.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
using Tag = std::array<char, 8>;
constexpr Tag magic{'S', 'E', 'E', 'D', 'A', 'R', 'C', '1'};
constexpr Tag footer_magic{'S', 'A', 'R', 'C', 'E', 'N', 'D', '1'};
constexpr Tag gen_tag{'S', 'A', 'R', 'C', 'G', 'E', 'N', '1'};
constexpr Tag research_magic{'S', 'A', 'D', 'X', 'R', '0', '0', '4'}; // only to name it
// Header flags (ADR-0017 item 2): a frozen version-1 archive has none. Bit 0 marked the
// experimental archives written before the freeze; they are refused by name, not read.
constexpr std::uint32_t flags_frozen = 0;
constexpr std::uint32_t flag_experimental = 1;
// Smallest trailer records: a file (path of one byte), a frame, an empty directory.
constexpr std::size_t min_file_record = 2 + 1 + 8 + 4 + 8 + 4 + 4 + 8;
constexpr std::size_t min_frame_record = 8 + 8 + 8 + 4 + 1;
constexpr std::size_t min_directory_record = 2 + 1;

std::span<const std::byte> as_bytes(const Tag &t) { return std::as_bytes(std::span{t}); }

Error unsupported(std::string_view what) {
    return {ErrorCode::unsupported_feature, "solid archive: " + std::string{what}};
}
Error corrupt(std::string_view what) {
    return {ErrorCode::integrity_error, "solid archive: " + std::string{what}};
}
Error too_many(std::string_view what) {
    return {ErrorCode::resource_limit, "solid archive: too many " + std::string{what}};
}

void put_text(std::vector<std::byte> &out, std::string_view s) {
    put(out, s.size(), 2);
    for (const auto c : s) {
        out.push_back(static_cast<std::byte>(c));
    }
}
std::optional<std::string> get_text(Reader &r, std::size_t min_len) {
    const auto len = r.get(2);
    if (!len || *len < min_len || *len > max_path_bytes || r.bytes.size() - r.at < *len) {
        return std::nullopt;
    }
    std::string s(reinterpret_cast<const char *>(r.bytes.data() + r.at),
                  static_cast<std::size_t>(*len));
    r.at += static_cast<std::size_t>(*len);
    return s;
}

struct Gen {
    Recipe recipe;
    Grouping grouping;
};
} // namespace

void put_grouping(std::vector<std::byte> &out, const Grouping &grouping) {
    put(out, grouping.keys.size(), 4);
    for (const auto &[key, id] : grouping.keys) {
        put_text(out, key);
        out.push_back(static_cast<std::byte>(id));
    }
    put(out, grouping.groups(), 4);
}

std::expected<Grouping, Error> read_grouping(Reader &r, const Recipe &recipe) {
    Grouping out;
    const auto nkeys = r.get(4);
    if (!nkeys || *nkeys >= max_groups) {
        return std::unexpected(malformed("bad key table"));
    }
    std::set<std::uint8_t> ids;
    for (std::uint64_t i = 0; i < *nkeys; ++i) {
        auto key = get_text(r, 0);
        const auto id = r.get(1);
        if (!key || !id || !ids.insert(static_cast<std::uint8_t>(*id)).second ||
            !out.keys.emplace(std::move(*key), static_cast<std::uint8_t>(*id)).second) {
            return std::unexpected(malformed("bad key"));
        }
    }
    const auto ngroups = r.get(4);
    // Distinct ids with the largest equal to nkeys - 1 cover the range [0, nkeys - 1].
    if (!ngroups || *ngroups == 0 || *ngroups > max_groups || *nkeys != *ngroups - 1 ||
        (!ids.empty() && *ids.rbegin() != *nkeys - 1) || *ngroups > recipe.plan.k) {
        return std::unexpected(malformed("key table does not name every group but the last"));
    }
    out.other = static_cast<std::uint8_t>(*ngroups - 1);
    return out;
}

namespace {

// The GEN body of a Seed recipe generation (research parse_gen_body, revision-5 Seed branch):
// its own offset, index and first file must be the ones the trailer gives.
std::expected<Gen, Error> parse_gen_body(std::span<const std::byte> body, std::uint64_t offset,
                                         std::uint32_t generation, std::uint32_t first_file) {
    Reader r{body, 0};
    const auto self = r.get(8), index = r.get(4), first = r.get(4), rev = r.get(2), len = r.get(2);
    if (!len || *self != offset || *index != generation || *first != first_file) {
        return std::unexpected(malformed("bad generation record"));
    }
    if ((*rev != mapping_revision_4 && *rev != mapping_revision_5 && *rev != mapping_revision_6) ||
        *len != 4) {
        return std::unexpected(
            unsupported("the generation is not a seed mapping revision 4, 5 or 6 recipe"));
    }
    // Writers store only canonical Seeds (ADR-0015 decision 8), and a recipe's record carries the
    // one revision mapping_revision gives (ADR-0019), so one recipe has one archive.
    const auto value = r.get(4);
    if (!value ||
        !canonical_record(static_cast<std::uint16_t>(*rev), static_cast<std::uint32_t>(*value))) {
        return std::unexpected(malformed("bad solid recipe record"));
    }
    Gen g{decode_seed(static_cast<std::uint32_t>(*value)), {}};
    auto grouping = read_grouping(r, g.recipe);
    if (!grouping) {
        return std::unexpected(grouping.error());
    }
    g.grouping = std::move(*grouping);
    for (std::size_t i = 0; i < g.grouping.groups(); ++i) {
        const auto off = r.get(8), size = r.get(4), crc = r.get(4);
        if (!crc || *off != 0 || *size != 0 || *crc != 0) {
            return std::unexpected(malformed("bad group table"));
        }
    }
    if (r.at != body.size()) {
        return std::unexpected(malformed("trailing bytes in a generation record"));
    }
    return g;
}

// ADR-0006 2.4 / ADR-0008 / ADR-0014: the frames must be exactly what the writer's greedy rule
// gives for the recipe. Per group, files in archive order; a frame closes before a file that does
// not fit the frame limit; an all-empty frame holds one zero byte. A file larger than the limit
// closes the open frame and takes limit-sized frames of its own (the last one the rest).
// Duplicates may only repeat an earlier file of the same group and generation, and only under
// dedup. With small blocks (ADR-0032) the shared limit stands for the frame limit, except that a
// larger file is split at the frame limit. One generation at a time: its entries against its
// frames, with its recipe.
std::expected<void, Error> check_recipe_frames(const Index &m, const Generation &gen) {
    const auto limit = frame_limit(gen.recipe.fields);
    const auto shared_by_files = shared_limit(gen.recipe.fields);
    const auto mismatch = [] {
        return std::unexpected(malformed("solid frames do not follow the recipe"));
    };
    const auto files = std::span{m.entries}.subspan(gen.first_file, gen.end_file - gen.first_file);
    std::vector<std::uint8_t> groups_order;
    groups_order.reserve(gen.grouping.groups() + 2);
    for (std::size_t g = 0; g < gen.grouping.groups(); ++g) {
        groups_order.push_back(static_cast<std::uint8_t>(g));
    }
    if (gen.recipe.fields.jpeg) {
        groups_order.push_back(jpeg_group);
    }
    if (gen.recipe.fields.store != store_none) {
        groups_order.push_back(store_group);
    }
    std::size_t next = gen.first_frame;
    for (const std::uint8_t grp : groups_order) {
        const auto shared = grp == jpeg_group ? 0 : shared_by_files; // a frame for each photo
        std::uint64_t joined = 0, budget = 0;
        bool any = false;
        std::map<std::pair<std::uint32_t, std::uint64_t>, const Entry *> placed;
        const auto flush = [&] {
            if (!any) {
                return true;
            }
            if (next >= gen.end_frame) {
                return false;
            }
            const auto &f = m.frames[next];
            if (f.group != grp || f.raw != std::max<std::uint64_t>(joined, 1)) {
                return false;
            }
            ++next;
            joined = 0;
            budget = 0;
            any = false;
            return true;
        };
        const auto is_copy = [&](const Entry &e) {
            const auto first = placed.find({e.frame, e.frame_offset});
            return gen.recipe.fields.dedup && e.size > 0 && first != placed.end() &&
                   first->second->size == e.size && first->second->crc == e.crc &&
                   first->second->frames == e.frames;
        };
        for (const auto &e : files) {
            if (e.group != grp) {
                continue;
            }
            if ((grp == store_group && e.size == 0) ||
                (grp == jpeg_group && (e.size == 0 || e.size > limit))) {
                return mismatch();
            }
            if (e.size > shared) {
                if (!flush() || e.frame_offset != 0 || e.frames != frames_for(e.size, limit)) {
                    return mismatch();
                }
                if (e.frame != next) {
                    if (!is_copy(e)) {
                        return mismatch();
                    }
                    continue;
                }
                if (gen.end_frame - next < e.frames) {
                    return mismatch();
                }
                auto left = e.size;
                for (std::uint32_t k = 0; k < e.frames; ++k) {
                    const auto &f = m.frames[next + k];
                    const auto piece = std::min(left, limit);
                    if (f.group != grp || f.raw != piece) {
                        return mismatch();
                    }
                    left -= piece;
                }
                placed.emplace(std::pair{e.frame, e.frame_offset}, &e);
                next += e.frames;
                continue;
            }
            if (e.frames != 1 || (e.size > shared - budget && !flush())) {
                return mismatch();
            }
            if (next >= gen.end_frame) {
                return mismatch();
            }
            any = true;
            budget += e.size;
            if (e.frame == next && e.frame_offset == joined) {
                if (e.size > 0) {
                    placed.emplace(std::pair{e.frame, e.frame_offset}, &e);
                }
                joined += e.size;
                continue;
            }
            if (!is_copy(e)) {
                return mismatch();
            }
        }
        if (!flush()) {
            return mismatch();
        }
    }
    if (next != gen.end_frame) {
        return mismatch();
    }
    return {};
}

// Listed directories are empty: no file or other directory lies below one.
std::expected<void, Error> check_empty_directories(const Index &m) {
    std::set<std::string_view> all; // views into `m`
    for (const auto &e : m.entries) {
        all.insert(e.path);
    }
    all.insert(m.directories.begin(), m.directories.end());
    for (const auto &d : m.directories) {
        const auto below = d + "/";
        const auto it = all.lower_bound(below);
        if (it != all.end() && it->starts_with(below)) {
            return std::unexpected(malformed("a listed empty directory has entries below it"));
        }
    }
    return {};
}

// The production manifest checks (ADR-0005) over the file paths and the empty directories:
// per-path profile, duplicates, case collisions (the directories the paths imply included), a
// file used as a directory. validate_manifest_paths checks each path's depth and length before
// anything else, and never materialises the implied directories.
std::expected<void, Error> check_manifest(const Index &m) {
    std::vector<PathEntry> manifest;
    manifest.reserve(m.entries.size() + m.directories.size());
    for (const auto &e : m.entries) {
        manifest.push_back({e.path, false});
    }
    for (const auto &d : m.directories) {
        manifest.push_back({d, true});
    }
    PathLimits limits;
    limits.max_entries = manifest.size();
    limits.max_metadata_bytes = std::numeric_limits<std::uint64_t>::max(); // the trailer bounds it
    return validate_manifest_paths(manifest, limits);
}
} // namespace

Error malformed(std::string_view what) {
    return {ErrorCode::malformed_archive, "solid archive: " + std::string{what}};
}

std::expected<void, Error> check_entries(Index &m) {
    for (const auto &g : m.generations) {
        for (auto i = g.first_file; i < g.end_file; ++i) {
            auto &e = m.entries[i];
            if (e.frame < g.first_frame || e.frame >= g.end_frame ||
                g.end_frame - e.frame < e.frames ||
                (e.frames == 1 && (e.frame_offset > m.frames[e.frame].raw ||
                                   m.frames[e.frame].raw - e.frame_offset < e.size))) {
                return std::unexpected(malformed("solid entry outside its frame"));
            }
            e.group = m.frames[e.frame].group;
            if (e.group == store_group) {
                if (g.recipe.fields.store == store_none || e.size == 0) {
                    return std::unexpected(malformed("solid strategy and frame group disagree"));
                }
            } else if (e.group == jpeg_group) {
                if (!g.recipe.fields.jpeg || e.size == 0) {
                    return std::unexpected(malformed("solid strategy and frame group disagree"));
                }
            } else if (e.group != g.grouping.of(g.recipe.plan.rule, e.path, e.size)) {
                return std::unexpected(malformed("solid strategy and frame group disagree"));
            }
        }
        if (auto ok = check_recipe_frames(m, g); !ok) {
            return std::unexpected(ok.error());
        }
    }
    return {};
}

std::expected<void, Error> check_paths(const Index &index) {
    if (auto ok = check_empty_directories(index); !ok) {
        return ok;
    }
    return check_manifest(index);
}

std::array<std::byte, header_bytes> header(std::uint32_t trailer_level) {
    std::vector<std::byte> out;
    const auto m = as_bytes(magic);
    out.insert(out.end(), m.begin(), m.end());
    put(out, format_version, 4);
    put(out, flags_frozen, 4);
    put(out, trailer_level, 4);
    put(out, 0, 4); // reserved
    put(out, 0, 4);
    put(out, 0, 4);
    std::array<std::byte, header_bytes> fixed{};
    std::ranges::copy(out, fixed.begin());
    return fixed;
}

std::vector<std::byte> gen_body(const Recipe &recipe, const Grouping &grouping,
                                std::uint64_t record_offset, std::uint32_t generation,
                                std::uint32_t first_file) {
    std::vector<std::byte> b;
    put(b, record_offset, 8); // the record's own offset
    put(b, generation, 4);
    put(b, first_file, 4);
    put(b, mapping_revision(recipe), 2); // 4 base, 5 x86 filter (ADR-0019), 6 store (ADR-0022)
    put(b, 4, 2);
    put(b, encode_seed(recipe), 4);
    put_grouping(b, grouping);
    for (std::size_t i = 0; i < grouping.groups(); ++i) {
        put(b, 0, 8); // no dictionary
        put(b, 0, 4);
        put(b, 0, 4);
    }
    return b;
}

std::vector<std::byte> gen_record(std::span<const std::byte> body) {
    std::vector<std::byte> out;
    const auto tag = as_bytes(gen_tag);
    out.insert(out.end(), tag.begin(), tag.end());
    put(out, body.size(), 4);
    out.insert(out.end(), body.begin(), body.end());
    put(out, crc32c(body), 4);
    return out;
}

std::uint64_t trailer_raw_bytes(const Index &index) noexcept {
    // As tail() writes it: counts, then per generation offset 8, file end 4, body length 4 and
    // the body; per file a 2-byte length, the path and 36 bytes; the frame count and 29 bytes
    // per frame; the directory count and per directory a 2-byte length and the path.
    std::uint64_t n = 12;
    for (const auto &g : index.generations) {
        n += 16 + g.body.size();
    }
    for (const auto &e : index.entries) {
        n += 2 + e.path.size() + 36;
    }
    n += 4 + 29 * std::uint64_t{index.frames.size()};
    n += 4;
    for (const auto &d : index.directories) {
        n += 2 + d.size();
    }
    return n;
}

std::expected<void, Error> check_index_limits(const Index &index) {
    std::uint64_t total = 0;
    for (const auto &e : index.entries) {
        if (e.size > std::numeric_limits<std::uint64_t>::max() - total) {
            return std::unexpected(Error{ErrorCode::resource_limit,
                                         "the files' sizes would add up to more than 2^64 bytes"});
        }
        total += e.size;
    }
    if (trailer_raw_bytes(index) > max_trailer_raw) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "the index would be larger than " +
                                                 std::to_string(max_trailer_raw >> 20) + " MiB"});
    }
    return {};
}

std::expected<std::vector<std::byte>, Error> tail(const Index &index) {
    if (index.entries.size() > max_archive_files || index.directories.size() > max_archive_files) {
        return std::unexpected(Error{ErrorCode::resource_limit, "too many files for one archive"});
    }
    if (index.generations.empty() || index.generations.size() > max_generations) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "too many generations for one archive"});
    }
    std::vector<std::byte> t;
    put(t, crc32c(header(index.trailer_level)), 4); // the header has no CRC of its own
    put(t, index.entries.size(), 4);
    put(t, index.generations.size(), 4);
    for (const auto &g : index.generations) {
        put(t, g.record_offset, 8);
        put(t, g.end_file, 4);
        put(t, g.body.size(), 4);
        t.insert(t.end(), g.body.begin(), g.body.end());
    }
    for (const auto &e : index.entries) {
        put_text(t, e.path);
        put(t, e.size, 8);
        put(t, e.frame, 4);
        put(t, e.frame_offset, 8);
        put(t, e.frames, 4);
        put(t, e.crc, 4);
        put(t, static_cast<std::uint64_t>(e.modified), 8);
    }
    put(t, index.frames.size(), 4);
    for (const auto &f : index.frames) {
        put(t, f.offset, 8);
        put(t, f.stored, 8);
        put(t, f.raw, 8);
        put(t, f.generation, 4);
        t.push_back(static_cast<std::byte>(f.group));
    }
    put(t, index.directories.size(), 4);
    for (const auto &d : index.directories) {
        put_text(t, d);
    }
    if (t.empty() || t.size() > max_trailer_raw) {
        return std::unexpected(Error{ErrorCode::resource_limit, "trailer too large to compress"});
    }
    auto frame = codec::compress_solid(t, index.trailer_level);
    if (!frame) {
        return std::unexpected(frame.error());
    }
    // Sized up front and filled in place: GCC 14 -O2 warned (-Wfree-nonheap-object, a false
    // positive) on the first push_back into the empty reserved vector here.
    std::vector<std::byte> out(8 + frame->size());
    for (std::size_t i = 0; i < 8; ++i) {
        out[i] = static_cast<std::byte>((std::uint64_t{t.size()} >> (8 * i)) & 0xff);
    }
    std::ranges::copy(*frame, out.begin() + 8);
    out.reserve(out.size() + footer_bytes);
    const auto stored = out.size();
    if (stored > std::numeric_limits<std::uint32_t>::max()) {
        return std::unexpected(Error{ErrorCode::resource_limit, "trailer too large"});
    }
    const auto crc = crc32c(out);
    put(out, index.trailer_offset, 8);
    put(out, stored, 4);
    put(out, crc, 4);
    const auto f = as_bytes(footer_magic);
    out.insert(out.end(), f.begin(), f.end());
    return out;
}

std::expected<std::uint32_t, Error> check_header(std::span<const std::byte> bytes) {
    if (bytes.size() >= header_bytes &&
        std::memcmp(bytes.data(), research_magic.data(), research_magic.size()) == 0) {
        return std::unexpected(unsupported("this is a research-tool archive (.sadx container v4); "
                                           "read it with the research tool"));
    }
    if (bytes.size() < header_bytes || std::memcmp(bytes.data(), magic.data(), magic.size()) != 0) {
        return std::unexpected(malformed("not a SeedArc solid archive (bad magic)"));
    }
    Reader r{bytes, magic.size()};
    const auto version = r.get(4), flags = r.get(4), level = r.get(4), a = r.get(4), b = r.get(4),
               c = r.get(4);
    if (*version != format_version) {
        return std::unexpected(
            unsupported("unsupported format version " + std::to_string(*version)));
    }
    if (*flags == flag_experimental) {
        return std::unexpected(unsupported(
            "an experimental archive from before format version 1 was frozen; this version no "
            "longer reads it"));
    }
    if (*flags != flags_frozen) {
        return std::unexpected(unsupported("unsupported header flags"));
    }
    if (*level == 0 || *level > max_trailer_level || *a != 0 || *b != 0 || *c != 0) {
        return std::unexpected(malformed("bad header"));
    }
    return static_cast<std::uint32_t>(*level);
}

std::expected<Footer, Error> parse_footer(std::span<const std::byte> footer,
                                          std::uint64_t archive_size) {
    if (footer.size() != footer_bytes || archive_size < header_bytes + footer_bytes ||
        std::memcmp(footer.data() + footer_bytes - footer_magic.size(), footer_magic.data(),
                    footer_magic.size()) != 0) {
        return std::unexpected(malformed("bad footer magic"));
    }
    Reader f{footer, 0};
    const auto toff = f.get(8), tsize = f.get(4), tcrc = f.get(4);
    const auto footer_at = archive_size - footer_bytes;
    if (*toff < header_bytes || *toff > footer_at || footer_at - *toff != *tsize) {
        return std::unexpected(malformed("bad footer"));
    }
    return Footer{*toff, *tsize, static_cast<std::uint32_t>(*tcrc)};
}

std::expected<std::vector<std::byte>, Error> decode_trailer(std::span<const std::byte> stored) {
    Reader r{stored, 0};
    const auto raw = r.get(8);
    if (!raw || *raw == 0 || stored.size() == 8) {
        return std::unexpected(malformed("bad compressed trailer"));
    }
    if (*raw > max_trailer_raw) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "solid archive: trailer too large"});
    }
    std::vector<std::byte> out(static_cast<std::size_t>(*raw));
    if (auto d = codec::decompress_solid(stored.subspan(8), out); !d) {
        return std::unexpected(corrupt("bad compressed trailer: " + d.error().message));
    }
    return out;
}

std::expected<std::vector<RecordAt>, Error> gen_records(std::span<const std::byte> raw,
                                                        std::uint64_t trailer_offset) {
    Reader t{raw, 0};
    // header CRC, file count | generation count | per generation: offset, files, body length, body
    const auto skipped = t.get(8), ngens = t.get(4);
    if (!skipped || !ngens || *ngens == 0 || *ngens > max_generations) {
        return std::unexpected(malformed("bad counts"));
    }
    std::vector<RecordAt> out;
    out.reserve(static_cast<std::size_t>(*ngens));
    std::uint64_t earliest = header_bytes;
    for (std::uint64_t g = 0; g < *ngens; ++g) {
        const auto off = t.get(8), after = t.get(4), blen = t.get(4);
        if (!after || !blen || *blen < 8 || *blen > max_record_body || raw.size() - t.at < *blen) {
            return std::unexpected(malformed("bad generation entry"));
        }
        t.at += static_cast<std::size_t>(*blen);
        const auto size = record_overhead + *blen;
        if ((g == 0 ? *off != header_bytes : *off < earliest) || *off > trailer_offset ||
            trailer_offset - *off < size) {
            return std::unexpected(malformed("generation record outside the archive"));
        }
        out.push_back({*off, size});
        earliest = *off + size;
    }
    return out;
}

std::expected<Index, Error> parse_index(std::span<const std::byte> header_read,
                                        std::span<const std::vector<std::byte>> records,
                                        std::span<const std::byte> raw_trailer,
                                        const Footer &footer) {
    const auto level = check_header(header_read);
    if (!level) {
        return std::unexpected(level.error());
    }
    Index m;
    m.trailer_level = *level;
    m.trailer_offset = footer.trailer_offset;
    m.trailer_stored_bytes = footer.trailer_size;
    m.trailer_raw_bytes = raw_trailer.size();
    Reader t{raw_trailer, 0};
    const auto hcrc = t.get(4), count = t.get(4), ngens = t.get(4);
    if (!ngens || *hcrc != crc32c(header_read.first(header_bytes)) || *ngens == 0 ||
        *ngens > max_generations || *ngens != records.size()) {
        return std::unexpected(malformed("bad counts"));
    }
    if (*count > max_archive_files) {
        return std::unexpected(too_many("files"));
    }
    // The generations: each trailer copy must equal the GEN record read where it says.
    std::uint32_t files_before = 0;
    for (std::uint32_t g = 0; g < *ngens; ++g) {
        const auto off = t.get(8), after = t.get(4), blen = t.get(4);
        // Generation 0 follows the header directly (review 2026-12-14 R10: checked here too, not
        // only by the callers that read the records from there).
        if (!blen || *blen > max_record_body || raw_trailer.size() - t.at < *blen ||
            *off > m.trailer_offset || m.trailer_offset - *off < record_overhead + *blen ||
            (g == 0 && *off != header_bytes)) {
            return std::unexpected(malformed("bad generation entry"));
        }
        const auto copy = raw_trailer.subspan(t.at, static_cast<std::size_t>(*blen));
        t.at += static_cast<std::size_t>(*blen);
        const auto &record = records[g];
        {
            Reader r{record, 8};
            const auto len = record.size() >= record_overhead ? r.get(4) : std::nullopt;
            if (!len || *len != *blen || record.size() != record_overhead + *blen ||
                std::memcmp(record.data(), gen_tag.data(), gen_tag.size()) != 0) {
                return std::unexpected(malformed("bad generation record"));
            }
            const auto body =
                std::span<const std::byte>{record}.subspan(12, static_cast<std::size_t>(*blen));
            Reader c{record, 12 + static_cast<std::size_t>(*blen)};
            if (c.get(4) != crc32c(body)) {
                return std::unexpected(corrupt("generation record checksum mismatch"));
            }
            if (!std::ranges::equal(body, copy)) {
                return std::unexpected(
                    malformed("generation record differs from its trailer copy"));
            }
        }
        // Later generations add at least one file; the last one ends at the file count.
        if (*after > *count || *after < files_before || (g > 0 && *after == files_before)) {
            return std::unexpected(malformed("bad generation order"));
        }
        auto gen = parse_gen_body(copy, *off, g, files_before);
        if (!gen) {
            return std::unexpected(gen.error());
        }
        Generation next;
        next.recipe = gen->recipe;
        next.grouping = std::move(gen->grouping);
        next.body.assign(copy.begin(), copy.end());
        next.record_offset = *off;
        next.first_file = files_before;
        next.end_file = static_cast<std::uint32_t>(*after);
        files_before = next.end_file;
        m.generations.push_back(std::move(next));
    }
    if (files_before != *count) {
        return std::unexpected(malformed("bad generation order"));
    }
    // Every count is checked against the bytes left before anything is reserved for it.
    if (*count > (raw_trailer.size() - t.at) / min_file_record) {
        return std::unexpected(malformed("bad file count"));
    }
    std::uint64_t total = 0;
    m.entries.reserve(static_cast<std::size_t>(*count));
    for (std::uint64_t i = 0; i < *count; ++i) {
        Entry e;
        auto path = get_text(t, 1);
        const auto size = path ? t.get(8) : std::nullopt;
        const auto frame = t.get(4), at = t.get(8), frames = t.get(4), crc = t.get(4),
                   modified = t.get(8);
        // Reads fail only at the end of the trailer, so `modified` present means all are.
        if (!size || !modified || *frames == 0 ||
            *size > std::numeric_limits<std::uint64_t>::max() - total) {
            return std::unexpected(malformed("bad solid entry"));
        }
        e.path = std::move(*path);
        e.size = *size;
        e.frame = static_cast<std::uint32_t>(*frame);
        e.frame_offset = *at;
        e.frames = static_cast<std::uint32_t>(*frames);
        e.crc = static_cast<std::uint32_t>(*crc);
        e.modified = static_cast<std::int64_t>(*modified);
        total += e.size;
        m.entries.push_back(std::move(e));
    }
    const auto nframes = t.get(4);
    if (!nframes || *nframes > (raw_trailer.size() - t.at) / min_frame_record) {
        return std::unexpected(malformed("bad frame count"));
    }
    // Generation by generation: its GEN record, then its frames back to back; the next GEN
    // record starts where the last frame ends, and the trailer after the last generation.
    std::uint32_t current = 0;
    auto next_offset = m.generations[0].data_start();
    const auto move_to = [&](std::uint32_t g) {
        while (current < g) {
            const auto here = static_cast<std::uint32_t>(m.frames.size());
            m.generations[current].end_frame = here;
            if (next_offset != m.generations[current + 1].record_offset) {
                return false;
            }
            ++current;
            m.generations[current].first_frame = here;
            next_offset = m.generations[current].data_start();
        }
        return true;
    };
    m.frames.reserve(static_cast<std::size_t>(*nframes));
    for (std::uint64_t i = 0; i < *nframes; ++i) {
        const auto foff = t.get(8), stored = t.get(8), raw = t.get(8), fgen = t.get(4),
                   group = t.get(1);
        if (!group || *fgen < current || *fgen >= *ngens ||
            !move_to(static_cast<std::uint32_t>(*fgen))) {
            return std::unexpected(malformed("bad frame"));
        }
        const auto &cur_gen = m.generations[current];
        const bool is_store = *group == store_group && cur_gen.recipe.fields.store != store_none;
        const bool group_ok = is_store || *group < cur_gen.grouping.groups();
        const bool size_ok = is_store ? (*stored == *raw) : (*stored <= max_frame_stored(*raw));
        if (!group_ok || *stored == 0 || *raw == 0 || *raw > max_frame_raw || !size_ok ||
            *foff != next_offset || next_offset > m.trailer_offset ||
            m.trailer_offset - next_offset < *stored) {
            return std::unexpected(malformed("bad frame"));
        }
        next_offset += *stored;
        m.frames.push_back({*foff, *stored, *raw, static_cast<std::uint8_t>(*group), current});
    }
    if (!move_to(static_cast<std::uint32_t>(*ngens - 1))) {
        return std::unexpected(malformed("generations do not follow one another"));
    }
    m.generations.back().end_frame = static_cast<std::uint32_t>(m.frames.size());
    if (next_offset != m.trailer_offset) {
        return std::unexpected(malformed("frames do not fill the archive up to the trailer"));
    }
    const auto ndirs = t.get(4);
    if (!ndirs || *ndirs > (raw_trailer.size() - t.at) / min_directory_record) {
        return std::unexpected(malformed("bad directory count"));
    }
    if (*ndirs > max_archive_files) {
        return std::unexpected(too_many("directories"));
    }
    m.directories.reserve(static_cast<std::size_t>(*ndirs));
    for (std::uint64_t i = 0; i < *ndirs; ++i) {
        auto path = get_text(t, 1);
        if (!path || (!m.directories.empty() && !(m.directories.back() < *path))) {
            return std::unexpected(malformed("bad directory entry"));
        }
        m.directories.push_back(std::move(*path));
    }
    if (t.at != raw_trailer.size()) {
        return std::unexpected(malformed("trailing bytes in the trailer"));
    }
    if (m.entries.empty() && m.directories.empty()) {
        return std::unexpected(malformed("an archive with neither files nor directories"));
    }
    if (auto ok = check_entries(m); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_empty_directories(m); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = check_manifest(m); !ok) {
        return std::unexpected(ok.error());
    }
    return m;
}
} // namespace seedarc::experimental::solid
