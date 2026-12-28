// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/container_v2.hpp"

#include "codec/jpeg.hpp"
#include "codec/solid.hpp"
#include "filesystem/unicode_profile.hpp"
#include "seedarc/archive_path.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/history.hpp"
#include "solid/recovery.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
using Tag = std::array<char, 8>;
using Bytes = std::vector<std::byte>;
using View = std::span<const std::byte>;
constexpr Tag header_magic{'S', 'E', 'E', 'D', 'A', 'R', 'C', '1'};
constexpr Tag footer_magic{'S', 'A', 'R', 'C', 'E', 'N', 'D', '2'};
constexpr Tag table_tag{'S', 'A', 'R', 'C', 'F', 'T', 'B', '2'};
constexpr Tag index_tag{'S', 'A', 'R', 'C', 'I', 'D', 'X', '2'};
constexpr Tag aux_tag{'S', 'A', 'R', 'C', 'A', 'U', 'X', '2'};
constexpr Tag print_tag{'S', 'A', 'R', 'C', 'F', 'P', '0', '2'};
constexpr std::uint32_t flag_experimental = 1;
constexpr std::uint32_t flag_encrypted = 4; // 2: a volume (volumes.cpp)
constexpr std::uint32_t aux_has_tables = 1;
constexpr std::uint16_t item_added_time = 1;
constexpr std::uint16_t item_note = 2;
constexpr std::uint16_t item_recovery = 3;
constexpr std::uint16_t item_change_log = 4;
constexpr std::uint8_t change_log_flag_has_time = 1;
constexpr std::size_t change_log_head_bytes = 10;
constexpr std::size_t change_log_entry_head_bytes = 20;
constexpr std::size_t change_log_target_head_bytes = 7;
constexpr std::uint64_t feature_recovery = 1;
constexpr std::uint64_t feature_history = std::uint64_t{1} << 1;
constexpr std::uint16_t content_flag_history = 1;
constexpr std::size_t record_head = 24;   // tag, offset, raw length, stored length
constexpr std::size_t entry_columns = 40; // bytes per file besides its path's own
constexpr std::size_t frame_columns = 55; // bytes per frame
constexpr std::size_t ref_columns =
    28; // modified (8) + target_gen (4) + target_entry (4) + size (8) + crc (4)
constexpr std::size_t place_bytes = 24; // an earlier addition in an additional record
constexpr std::size_t path_columns = 4; // shared length, rest length

Error corrupt(std::string_view what) {
    return {ErrorCode::integrity_error, "solid archive: " + std::string{what}};
}
Error too_large(std::string_view what) {
    return {ErrorCode::resource_limit, "solid archive: " + std::string{what}};
}
Error unsupported(std::string_view what) {
    return {ErrorCode::unsupported_feature, "solid archive: " + std::string{what}};
}

View as_bytes(const Tag &tag) { return std::as_bytes(std::span{tag}); }
bool has_tag(View bytes, const Tag &tag) {
    return bytes.size() >= tag.size() && std::memcmp(bytes.data(), tag.data(), tag.size()) == 0;
}
void add(Bytes &out, View more) { out.insert(out.end(), more.begin(), more.end()); }

std::array<std::byte, header_bytes> header_with(std::uint32_t flags) {
    Bytes out;
    add(out, as_bytes(header_magic));
    put(out, format_version_2, 4);
    put(out, flags, 4);
    put(out, 0, 8);
    put(out, 0, 4);
    put(out, crc32c(out), 4);
    std::array<std::byte, header_bytes> fixed{};
    std::ranges::copy(out, fixed.begin());
    return fixed;
}

template <class Items, class Get>
void put_column(Bytes &out, const Items &items, int width, Get get) {
    for (const auto &item : items) {
        put(out, static_cast<std::uint64_t>(get(item)), width);
    }
}

// ---- records --------------------------------------------------------------------------------
std::expected<Bytes, Error> make_record(const Tag &tag, std::uint64_t offset, View raw,
                                        std::uint32_t level) {
    if (raw.empty() || raw.size() > max_trailer_raw) {
        return std::unexpected(too_large("an index record would be larger than 256 MiB"));
    }
    const auto packed = codec::compress_solid(raw, level);
    if (!packed) {
        return std::unexpected(packed.error());
    }
    Bytes out;
    out.reserve(packed->size() + record_v2_overhead);
    add(out, as_bytes(tag));
    put(out, offset, 8);
    put(out, raw.size(), 4);
    put(out, packed->size(), 4); // compressed from at most 256 MiB
    add(out, *packed);
    put(out, crc32c(out), 4);
    return out;
}

// The raw bytes of the record `bytes`, read at `offset`. `budget`: raw bytes still allowed.
std::expected<Bytes, Error> open_record(const Tag &tag, std::uint64_t offset, View bytes,
                                        std::uint64_t &budget) {
    if (bytes.size() <= record_v2_overhead || !has_tag(bytes, tag)) {
        return std::unexpected(malformed("an index record is missing"));
    }
    Reader tail{bytes, bytes.size() - 4};
    if (tail.get(4) != crc32c(bytes.first(bytes.size() - 4))) {
        return std::unexpected(corrupt("index record checksum mismatch"));
    }
    Reader r{bytes, tag.size()};
    const auto own = r.get(8), raw = r.get(4), stored = r.get(4);
    if (*own != offset || *stored != bytes.size() - record_v2_overhead || *raw == 0) {
        return std::unexpected(malformed("bad index record"));
    }
    if (*raw > budget) {
        return std::unexpected(too_large("the index is too large"));
    }
    budget -= *raw;
    Bytes out(static_cast<std::size_t>(*raw));
    if (auto d = codec::decompress_solid(
            bytes.subspan(record_head, bytes.size() - record_v2_overhead), out);
        !d) {
        return std::unexpected(corrupt("bad index record: " + d.error().message));
    }
    return out;
}

// ---- lists of paths ------------------------------------------------------------------------
// The lengths each path shares with the one before (as long as possible), the lengths of the
// rests, then the rests: one spelling for one list.
template <class Items, class Get> void put_paths(Bytes &out, const Items &items, Get get) {
    std::string_view last;
    Bytes rests, lengths;
    for (const auto &item : items) {
        const std::string_view path = get(item);
        const auto differ = std::ranges::mismatch(path, last);
        const auto shared = static_cast<std::size_t>(differ.in1 - path.begin());
        put(out, shared, 2);
        put(lengths, path.size() - shared, 2);
        add(rests, std::as_bytes(std::span{path.substr(shared)}));
        last = path;
    }
    add(out, lengths);
    add(out, rests);
}

std::size_t left(const Reader &r) { return r.bytes.size() - r.at; }

// The next `count` x `width` bytes as a reader of their own (the caller checked they are there).
Reader column(Reader &r, std::size_t count, std::size_t width) {
    Reader out{r.bytes.subspan(r.at, count * width), 0};
    r.at += count * width;
    return out;
}

std::expected<std::vector<std::string>, Error> read_paths(Reader &r, std::size_t count,
                                                          std::uint64_t &budget) {
    if (count > left(r) / path_columns) {
        return std::unexpected(malformed("bad path list"));
    }
    auto shared = column(r, count, 2), rest = column(r, count, 2);
    // Prefixes make long paths cheap to store, so their full size is known before any is built.
    std::uint64_t full = 0, stored = 0;
    for (auto s = shared, t = rest; s.at < s.bytes.size();) {
        const auto a = *s.get(2), b = *t.get(2);
        if (a + b == 0 || a + b > max_path_bytes) {
            return std::unexpected(malformed("bad path length"));
        }
        full += a + b;
        stored += b;
    }
    if (full > budget) {
        return std::unexpected(too_large("the paths are too long together"));
    }
    budget -= full;
    if (stored > left(r)) {
        return std::unexpected(malformed("bad path list"));
    }
    std::vector<std::string> out;
    out.reserve(count);
    std::string last;
    for (std::size_t i = 0; i < count; ++i) {
        const auto a = static_cast<std::size_t>(*shared.get(2));
        const auto b = static_cast<std::size_t>(*rest.get(2));
        const std::string_view tail{reinterpret_cast<const char *>(r.bytes.data() + r.at), b};
        r.at += b;
        if (a > last.size() || (a < last.size() && b != 0 && tail.front() == last[a])) {
            return std::unexpected(malformed("bad path prefix"));
        }
        last.resize(a);
        last += tail;
        out.push_back(last);
    }
    return out;
}

// ---- the content index ---------------------------------------------------------------------
void put_strategy(Bytes &out, const Recipe &recipe, std::uint16_t content_flags = 0) {
    put(out, mapping_revision(recipe), 2);
    put(out, content_flags, 2);
    put(out, encode_seed(recipe), 4);
}

Bytes content(const Index &m, std::size_t g) {
    const auto &gen = m.generations[g];
    const auto &addition = m.additions[g];
    const auto &dirs = addition.directories;
    const auto files = std::span{m.entries}.subspan(gen.first_file, gen.end_file - gen.first_file);
    const auto count = gen.end_frame - gen.first_frame;
    const auto frames = std::span{m.frames}.subspan(gen.first_frame, count);
    const auto facts = std::span{m.facts}.subspan(gen.first_frame, count);
    Bytes out;
    put_strategy(out, gen.recipe, m.history ? content_flag_history : 0);
    put_grouping(out, gen.grouping);
    put(out, files.size(), 4);
    put(out, frames.size(), 4);
    put(out, dirs.size(), 4);
    put_paths(out, files, [](const Entry &e) -> std::string_view { return e.path; });
    put_column(out, files, 8, [](const Entry &e) { return e.size; });
    put_column(out, files, 8, [](const Entry &e) { return e.modified; });
    put_column(out, files, 4, [&](const Entry &e) { return e.frame - gen.first_frame; });
    put_column(out, files, 8, [](const Entry &e) { return e.frame_offset; });
    put_column(out, files, 4, [](const Entry &e) { return e.frames; });
    put_column(out, files, 4, [](const Entry &e) { return e.crc; });
    put_column(out, frames, 8, [](const Frame &f) { return f.raw; });
    put_column(out, frames, 8, [](const Frame &f) { return f.stored; });
    put_column(out, frames, 1, [](const Frame &f) { return f.group; });
    put_column(out, facts, 1, [](const FrameFacts &f) { return f.codec; });
    put_column(out, facts, 1, [](const FrameFacts &f) { return f.filter; });
    put_column(out, facts, 4, [](const FrameFacts &f) { return f.dictionary; });
    for (const auto &f : facts) {
        add(out, f.sha256);
    }
    put_paths(out, dirs, [](const std::string &d) -> std::string_view { return d; });
    if (m.history) {
        put(out, addition.deleted_files.size(), 4);
        put(out, addition.deleted_dirs.size(), 4);
        put(out, addition.refs.size(), 4);
        put_paths(out, addition.deleted_files,
                  [](const std::string &p) -> std::string_view { return p; });
        put_paths(out, addition.deleted_dirs,
                  [](const std::string &d) -> std::string_view { return d; });
        put_paths(out, addition.refs, [](const CrossRef &r) -> std::string_view { return r.path; });
        put_column(out, addition.refs, 8, [](const CrossRef &r) { return r.modified; });
        put_column(out, addition.refs, 4, [](const CrossRef &r) { return r.target_gen; });
        put_column(out, addition.refs, 4, [](const CrossRef &r) { return r.target_entry; });
        put_column(out, addition.refs, 8, [](const CrossRef &r) { return r.size; });
        put_column(out, addition.refs, 4, [](const CrossRef &r) { return r.crc; });
    }
    return out;
}

// The bytes content() gives for generation `g` once it has `frames` frames.
std::uint64_t content_bytes(const Index &m, std::size_t g, std::uint64_t frames) {
    const auto &gen = m.generations[g];
    const auto &addition = m.additions[g];
    const auto paths = [](const auto &items, auto get) {
        std::uint64_t bytes = 0;
        std::string_view last;
        for (const auto &item : items) {
            const std::string_view path = get(item);
            const auto differ = std::ranges::mismatch(path, last);
            bytes += path_columns + static_cast<std::uint64_t>(path.end() - differ.in1);
            last = path;
        }
        return bytes;
    };
    Bytes start;
    put_strategy(start, gen.recipe, m.history ? content_flag_history : 0);
    put_grouping(start, gen.grouping);
    const auto files = std::span{m.entries}.subspan(gen.first_file, gen.end_file - gen.first_file);
    std::uint64_t bytes =
        start.size() + 12 + files.size() * (entry_columns - path_columns) + frames * frame_columns +
        paths(files, [](const Entry &e) -> std::string_view { return e.path; }) +
        paths(addition.directories, [](const std::string &d) -> std::string_view { return d; });
    if (m.history) {
        bytes +=
            12 +
            paths(addition.deleted_files,
                  [](const std::string &p) -> std::string_view { return p; }) +
            paths(addition.deleted_dirs,
                  [](const std::string &d) -> std::string_view { return d; }) +
            paths(addition.refs, [](const CrossRef &r) -> std::string_view { return r.path; }) +
            addition.refs.size() * ref_columns;
    }
    return bytes;
}

codec::Sha256Digest fingerprint(const codec::Sha256Digest &before, View raw) {
    return codec::sha256({as_bytes(print_tag), before, raw});
}

// Whether a frame's group and sizes go together, for a generation of `groups` ordinary groups.
bool frame_fits(const RecipeFields &recipe, std::size_t groups, const Frame &f,
                std::uint64_t codec_id, std::uint64_t dictionary) {
    if (f.raw == 0 || f.raw > max_frame_raw || f.stored == 0) {
        return false;
    }
    if (f.group == store_group) {
        return recipe.store != store_none && f.stored == f.raw;
    }
    if (f.group == jpeg_group) {
        if (!recipe.jpeg || codec_id != codec::frame_codec_jpeg) {
            return recipe.jpeg && f.stored == f.raw;
        }
        return f.stored < f.raw && dictionary != 0 &&
               codec::jpeg_decoder_memory(f.raw, f.stored,
                                          static_cast<std::uint32_t>(dictionary)) <=
                   codec::JpegLimits{}.decode_memory;
    }
    return f.group < groups && f.stored <= max_frame_stored(f.raw);
}

// The facts such a frame must have: the recipe's, but whether a photo was recompressed is only
// known from the frame itself.
FrameFacts facts_wanted(const RecipeFields &recipe, const Frame &f, std::uint64_t codec_id,
                        std::uint64_t dictionary) noexcept {
    return frame_facts(recipe, f.group, f.raw,
                       codec_id == codec::frame_codec_jpeg ? static_cast<std::uint32_t>(dictionary)
                                                           : 0);
}

struct Budgets {
    std::uint64_t metadata = max_metadata_raw;
    std::uint64_t paths = max_path_bytes_total;
    std::uint64_t change_log = max_change_log_archive_bytes;
    std::uint64_t file_bytes = std::numeric_limits<std::uint64_t>::max();
};

// One more generation at the end of `m`, from its raw content index. m.additions.back() is its
// addition with everything but the directories. `placed` false (salvage): where the frames lie is
// not known, their offsets stay 0. `expected_history`: when set (normal open), must match
// `content_flags == 1`; when unset (read_lone_addition), sets `m.history` from `content_flags`.
std::expected<void, Error> read_content(View raw, std::uint64_t start, Index &m, Budgets &budgets,
                                        bool placed = true,
                                        std::optional<bool> expected_history = std::nullopt) {
    const auto g = static_cast<std::uint32_t>(m.generations.size());
    auto &addition = m.additions.back();
    Reader r{raw, 0};
    const auto revision = r.get(2), content_flags = r.get(2), seed = r.get(4);
    if (!seed || (*content_flags != 0 && *content_flags != content_flag_history)) {
        return std::unexpected(malformed("bad content index"));
    }
    const bool is_history = *content_flags == content_flag_history;
    if (expected_history.has_value()) {
        if (*expected_history != is_history) {
            return std::unexpected(
                malformed("content index history flag disagrees with the archive footer"));
        }
    } else {
        m.history = is_history;
    }
    if (*revision < mapping_revision_4 || *revision > mapping_revision_9 ||
        *revision == mapping_revision_9 - 1) { // 8 is kept for ADR-0036
        return std::unexpected(unsupported("not a seed mapping revision 4 to 7 or 9 recipe"));
    }
    if (!canonical_record(static_cast<std::uint16_t>(*revision),
                          static_cast<std::uint32_t>(*seed))) {
        return std::unexpected(malformed("not a canonical seed"));
    }
    Generation gen;
    gen.recipe = decode_seed(static_cast<std::uint32_t>(*seed));
    const auto grouping_at = r.at;
    auto grouping = read_grouping(r, gen.recipe);
    if (!grouping) {
        return std::unexpected(grouping.error());
    }
    gen.grouping = std::move(*grouping);
    Bytes again; // one spelling: the keys in order
    put_grouping(again, gen.grouping);
    if (!std::ranges::equal(again, raw.subspan(grouping_at, r.at - grouping_at))) {
        return std::unexpected(malformed("the group keys are not in order"));
    }
    const auto nfiles = r.get(4), nframes = r.get(4), ndirs = r.get(4);
    if (!ndirs || *nfiles > left(r) / entry_columns || *nframes > left(r) / frame_columns ||
        *ndirs > left(r) / path_columns) {
        return std::unexpected(malformed("bad counts"));
    }
    std::uint64_t files_before = m.entries.size();
    std::uint64_t dirs_before = 0;
    for (const auto &a : m.additions) {
        files_before += a.refs.size();
        dirs_before += a.directories.size() + a.deleted_files.size() + a.deleted_dirs.size();
    }
    if (*nfiles > max_archive_files - files_before || *ndirs > max_archive_files - dirs_before) {
        return std::unexpected(too_large("too many files or directories"));
    }
    if (!is_history && g > 0 && *nfiles == 0 && *ndirs == 0) {
        return std::unexpected(malformed("an addition without files or directories"));
    }
    if (addition.table_bytes.size() != (addition.table_bytes.empty() ? 0 : *nframes)) {
        return std::unexpected(malformed("bad front table list"));
    }
    const auto files = static_cast<std::size_t>(*nfiles);
    const auto frames = static_cast<std::size_t>(*nframes);
    auto paths = read_paths(r, files, budgets.paths);
    if (!paths) {
        return std::unexpected(paths.error());
    }
    if (left(r) / (entry_columns - path_columns) < files ||
        (left(r) - files * (entry_columns - path_columns)) / frame_columns < frames) {
        return std::unexpected(malformed("bad counts"));
    }
    gen.record_offset = start;
    gen.first_file = static_cast<std::uint32_t>(m.entries.size());
    gen.end_file = gen.first_file + static_cast<std::uint32_t>(files);
    gen.first_frame =
        static_cast<std::uint32_t>(m.frames.size()); // 55 raw bytes each: far below 2^32
    gen.end_frame = gen.first_frame + static_cast<std::uint32_t>(frames);
    {
        auto size = column(r, files, 8), modified = column(r, files, 8),
             frame = column(r, files, 4), at = column(r, files, 8), count = column(r, files, 4),
             crc = column(r, files, 4);
        for (auto &path : *paths) {
            Entry e;
            e.path = std::move(path);
            e.size = *size.get(8);
            e.modified = static_cast<std::int64_t>(*modified.get(8));
            const auto first = *frame.get(4);
            e.frame_offset = *at.get(8);
            e.frames = static_cast<std::uint32_t>(*count.get(4));
            e.crc = static_cast<std::uint32_t>(*crc.get(4));
            if (first >= frames || e.frames == 0 || e.size > budgets.file_bytes) {
                return std::unexpected(malformed("bad solid entry"));
            }
            budgets.file_bytes -= e.size;
            e.frame = gen.first_frame + static_cast<std::uint32_t>(first);
            m.entries.push_back(std::move(e));
        }
    }
    {
        auto raw_size = column(r, frames, 8), stored = column(r, frames, 8),
             group = column(r, frames, 1), codec_id = column(r, frames, 1),
             filter = column(r, frames, 1), dictionary = column(r, frames, 4),
             digest = column(r, frames, 32);
        auto offset = start; // at most 5 million frames of about 1 GiB each: no wrap
        for (std::size_t i = 0; i < frames; ++i) {
            Frame f;
            f.raw = *raw_size.get(8);
            f.stored = *stored.get(8);
            f.group = static_cast<std::uint8_t>(*group.get(1));
            f.generation = g;
            const auto codec_value = *codec_id.get(1), window = *dictionary.get(4);
            if (!frame_fits(gen.recipe.fields, gen.grouping.groups(), f, codec_value, window)) {
                return std::unexpected(malformed("bad frame"));
            }
            auto facts = facts_wanted(gen.recipe.fields, f, codec_value, window);
            if (codec_value != facts.codec || *filter.get(1) != facts.filter ||
                window != facts.dictionary) {
                return std::unexpected(malformed("a frame does not follow the recipe"));
            }
            const auto hash = digest.bytes.subspan(i * facts.sha256.size(), facts.sha256.size());
            std::ranges::copy(hash, facts.sha256.begin());
            if (placed) {
                f.offset = offset + (addition.table_bytes.empty() ? 0 : addition.table_bytes[i]);
                offset = f.offset + f.stored;
            }
            m.frames.push_back(f);
            m.facts.push_back(facts);
        }
        if (placed && offset != addition.index_offset) {
            return std::unexpected(malformed("the frames do not fill the addition"));
        }
    }
    auto dirs = read_paths(r, static_cast<std::size_t>(*ndirs), budgets.paths);
    if (!dirs) {
        return std::unexpected(dirs.error());
    }
    if (std::ranges::adjacent_find(*dirs, std::ranges::greater_equal{}) != dirs->end()) {
        return std::unexpected(malformed("bad directory entry"));
    }
    if (is_history) {
        const auto ndel_f = r.get(4), ndel_d = r.get(4), nrefs = r.get(4);
        if (!nrefs || *ndel_f > left(r) / path_columns || *ndel_d > left(r) / path_columns ||
            *nrefs > left(r) / (path_columns + ref_columns)) {
            return std::unexpected(malformed("bad history counts"));
        }
        const auto files_so_far = files_before + *nfiles;
        const auto dirs_so_far = dirs_before + *ndirs;
        if (*nrefs > max_archive_files - files_so_far ||
            *ndel_f > max_archive_files - dirs_so_far ||
            *ndel_d > max_archive_files - dirs_so_far - *ndel_f) {
            return std::unexpected(too_large("too many history records"));
        }
        if (expected_history.has_value()) {
            if (g == 0 && (*ndel_f != 0 || *ndel_d != 0 || *nrefs != 0)) {
                return std::unexpected(
                    malformed("generation 0 of a history archive cannot have deletions or refs"));
            }
            if (g > 0 && *nfiles == 0 && *ndirs == 0 && *ndel_f == 0 && *ndel_d == 0 &&
                *nrefs == 0) {
                return std::unexpected(malformed("an empty history snapshot after generation 0"));
            }
        }
        auto del_files = read_paths(r, static_cast<std::size_t>(*ndel_f), budgets.paths);
        if (!del_files) {
            return std::unexpected(del_files.error());
        }
        if (std::ranges::adjacent_find(*del_files, std::ranges::greater_equal{}) !=
            del_files->end()) {
            return std::unexpected(malformed("bad deleted file list"));
        }
        auto del_dirs = read_paths(r, static_cast<std::size_t>(*ndel_d), budgets.paths);
        if (!del_dirs) {
            return std::unexpected(del_dirs.error());
        }
        if (std::ranges::adjacent_find(*del_dirs, std::ranges::greater_equal{}) !=
            del_dirs->end()) {
            return std::unexpected(malformed("bad deleted directory list"));
        }
        const auto ref_count = static_cast<std::size_t>(*nrefs);
        auto ref_paths = read_paths(r, ref_count, budgets.paths);
        if (!ref_paths) {
            return std::unexpected(ref_paths.error());
        }
        if (std::ranges::adjacent_find(*ref_paths, std::ranges::greater_equal{}) !=
            ref_paths->end()) {
            return std::unexpected(malformed("bad reference path list"));
        }
        if (left(r) != ref_count * ref_columns) {
            return std::unexpected(malformed("bad reference table"));
        }
        auto modified = column(r, ref_count, 8), target_gen = column(r, ref_count, 4),
             target_entry = column(r, ref_count, 4), ref_size = column(r, ref_count, 8),
             ref_crc = column(r, ref_count, 4);
        addition.refs.reserve(ref_count);
        for (auto &path : *ref_paths) {
            CrossRef ref;
            ref.path = std::move(path);
            ref.modified = static_cast<std::int64_t>(*modified.get(8));
            ref.target_gen = static_cast<std::uint32_t>(*target_gen.get(4));
            ref.target_entry = static_cast<std::uint32_t>(*target_entry.get(4));
            ref.size = *ref_size.get(8);
            ref.crc = static_cast<std::uint32_t>(*ref_crc.get(4));
            addition.refs.push_back(std::move(ref));
        }
        addition.deleted_files = std::move(*del_files);
        addition.deleted_dirs = std::move(*del_dirs);
    }
    if (r.at != raw.size()) {
        return std::unexpected(malformed("trailing bytes in a content index"));
    }
    addition.directories = std::move(*dirs);
    m.generations.push_back(std::move(gen));
    return {};
}

// The archive's empty directories: every addition's, less those something came into later. An
// addition lists only directories that are new and empty once it is there.
std::expected<void, Error> join_directories(Index &m) {
    std::set<std::string_view> all; // views into `m`
    const auto something_below = [&](std::string_view d) {
        const auto below = std::string{d} + "/";
        const auto it = all.lower_bound(below);
        return it != all.end() && it->starts_with(below);
    };
    for (std::size_t g = 0; g < m.generations.size(); ++g) {
        for (auto i = m.generations[g].first_file; i < m.generations[g].end_file; ++i) {
            all.insert(m.entries[i].path);
        }
        const auto &own = m.additions[g].directories;
        for (const auto &d : own) {
            if (!all.insert(d).second) {
                return std::unexpected(malformed("a listed empty directory is there already"));
            }
        }
        if (std::ranges::any_of(own, something_below)) {
            return std::unexpected(malformed("a listed empty directory has entries below it"));
        }
    }
    for (const auto &a : m.additions) {
        for (const auto &d : a.directories) {
            if (!something_below(d)) {
                m.directories.push_back(d);
            }
        }
    }
    std::ranges::sort(m.directories);
    return {};
}

// ---- the additional record -----------------------------------------------------------------
struct Place {
    std::uint64_t index_offset = 0;
    std::uint32_t index_bytes = 0;
    std::uint64_t aux_offset = 0;
    std::uint32_t aux_bytes = 0;
    bool operator==(const Place &) const = default;
};
struct Aux {
    std::uint32_t number = 0;
    std::uint64_t start = 0;
    std::uint32_t frames = 0;
    std::vector<Place> before;
    Addition addition; // without directories and index_offset
};

void put_item(Bytes &out, std::uint16_t type, View data) {
    put(out, type, 2);
    put(out, data.size(), 4);
    add(out, data);
}

Bytes encode_change_log(const ChangeLog &log) {
    Bytes out;
    out.reserve(static_cast<std::size_t>(change_log_bytes(log)));
    put(out, log.removed_files_from_here, 4);
    put(out, log.omitted_entries, 4);
    put(out, log.entries.size(), 2);
    for (const auto &entry : log.entries) {
        put(out, static_cast<std::uint8_t>(entry.kind), 1);
        put(out, entry.time ? change_log_flag_has_time : 0, 1);
        put(out, entry.time ? static_cast<std::uint64_t>(*entry.time) : 0, 8);
        put(out, entry.file_count, 4);
        put(out, entry.empty_dir_count, 4);
        put(out, entry.targets.size(), 2);
        for (const auto &t : entry.targets) {
            put(out, static_cast<std::uint8_t>(t.kind), 1);
            put(out, t.files, 4);
            put(out, t.path.size(), 2);
            add(out, std::as_bytes(std::span{t.path}));
        }
    }
    return out;
}

std::expected<ChangeLog, Error> read_change_log(View data, std::uint64_t &budget) {
    const auto bad = [](std::string_view what) { return std::unexpected(malformed(what)); };
    if (data.size() > max_change_log_addition_bytes) {
        return std::unexpected(too_large("a change log exceeds 256 KiB"));
    }
    if (data.size() > budget) {
        return std::unexpected(too_large("the archive's change logs exceed 4 MiB"));
    }
    budget -= data.size();
    Reader r{data, 0};
    if (left(r) < change_log_head_bytes) {
        return bad("bad change log");
    }
    const auto removed_here = r.get(4), omitted = r.get(4), count = r.get(2);
    if (!removed_here || !omitted || !count) {
        return bad("bad change log");
    }
    if (*removed_here == 0 && *omitted == 0 && *count == 0) {
        return bad("empty change log item");
    }
    if (*removed_here > max_archive_files) {
        return bad("change log removed file count exceeds archive limit");
    }
    if (*count > max_change_log_entries) {
        return std::unexpected(too_large("too many change log entries in one addition"));
    }
    if (*count > left(r) / change_log_entry_head_bytes) {
        return bad("truncated change log");
    }
    ChangeLog out;
    out.removed_files_from_here = static_cast<std::uint32_t>(*removed_here);
    out.omitted_entries = static_cast<std::uint32_t>(*omitted);
    out.entries.reserve(static_cast<std::size_t>(*count));
    for (std::uint64_t i = 0; i < *count; ++i) {
        if (left(r) < change_log_entry_head_bytes) {
            return bad("truncated change log entry");
        }
        const auto kind = r.get(1), flags = r.get(1), time = r.get(8), files = r.get(4),
                   dirs = r.get(4), names = r.get(2);
        if (!kind || !flags || !time || !files || !dirs || !names) {
            return bad("truncated change log entry");
        }
        if (*kind == 0) {
            return bad("invalid change log entry kind");
        }
        if (*kind > static_cast<std::uint8_t>(ChangeLogKind::replaced)) {
            return std::unexpected(unsupported("unknown change log entry kind"));
        }
        if ((*flags & ~std::uint64_t{change_log_flag_has_time}) != 0) {
            return std::unexpected(unsupported("unknown flags in a change log entry"));
        }
        const bool has_time = (*flags & change_log_flag_has_time) != 0;
        if (!has_time && *time != 0) {
            return bad("change log entry time set without has-time flag");
        }
        if (*files == 0 && *dirs == 0) {
            return bad("change log entry removes nothing");
        }
        if (*files > max_archive_files || *dirs > max_archive_files ||
            *files + *dirs > max_archive_files) {
            return bad("change log entry counts exceed archive limit");
        }
        if (*names == 0) {
            return bad("change log entry lists no names");
        }
        if (*names > max_change_log_targets) {
            return std::unexpected(too_large("too many names in a change log entry"));
        }
        if (*names > left(r) / (change_log_target_head_bytes + 1)) {
            return bad("truncated change log target list");
        }
        ChangeLogEntry entry;
        entry.kind = static_cast<ChangeLogKind>(*kind);
        if (has_time) {
            entry.time = static_cast<std::int64_t>(*time);
        }
        entry.file_count = static_cast<std::uint32_t>(*files);
        entry.empty_dir_count = static_cast<std::uint32_t>(*dirs);
        entry.targets.reserve(static_cast<std::size_t>(*names));
        std::uint64_t listed_path_bytes = 0;
        std::uint64_t listed_files = 0;
        std::uint64_t listed_empty_dirs = 0;
        std::set<std::string_view> seen_paths;
        for (std::uint64_t j = 0; j < *names; ++j) {
            if (left(r) < change_log_target_head_bytes) {
                return bad("truncated change log target");
            }
            const auto t_kind = r.get(1), t_files = r.get(4), t_len = r.get(2);
            if (!t_kind || !t_files || !t_len) {
                return bad("truncated change log target");
            }
            if (*t_kind > static_cast<std::uint8_t>(ChangeLogTargetKind::directory)) {
                return std::unexpected(unsupported("unknown change log target kind"));
            }
            if (*t_len == 0 || *t_len > max_path_bytes || *t_len > left(r)) {
                return bad("bad change log target path length");
            }
            if (*t_len > max_change_log_target_bytes - listed_path_bytes) {
                return std::unexpected(too_large("change log target paths exceed 16 KiB"));
            }
            listed_path_bytes += *t_len;
            const std::string_view path{reinterpret_cast<const char *>(data.data() + r.at),
                                        static_cast<std::size_t>(*t_len)};
            r.at += static_cast<std::size_t>(*t_len);
            if (auto ok = validate_archive_path(path); !ok) {
                return std::unexpected(ok.error());
            }
            if (!entry.targets.empty() && entry.targets.back().path >= path) {
                return bad("change log target names are not strictly increasing");
            }
            // Outermost paths only: no target may lie below an earlier listed target.
            for (std::size_t pos = path.find('/'); pos != std::string_view::npos;
                 pos = path.find('/', pos + 1)) {
                if (seen_paths.contains(path.substr(0, pos))) {
                    return bad("nested target paths in a change log entry");
                }
            }
            const auto kind_enum = static_cast<ChangeLogTargetKind>(*t_kind);
            if (kind_enum == ChangeLogTargetKind::file) {
                if (*t_files != 1) {
                    return bad("change log file target must count exactly one file");
                }
            } else if (*t_files == 0) {
                ++listed_empty_dirs;
            }
            if (*t_files > entry.file_count - listed_files) {
                return bad("change log target file counts exceed entry total");
            }
            listed_files += *t_files;
            ChangeLogTarget target;
            target.kind = kind_enum;
            target.files = static_cast<std::uint32_t>(*t_files);
            target.path.assign(path);
            entry.targets.push_back(std::move(target));
            seen_paths.insert(path);
        }
        if (listed_empty_dirs > entry.empty_dir_count) {
            return bad("change log target empty directory count exceeds entry total");
        }
        out.entries.push_back(std::move(entry));
    }
    if (r.at != data.size()) {
        return bad("trailing bytes in a change log");
    }
    return out;
}

Bytes additional(const Index &m, std::size_t g) {
    const auto &a = m.additions[g];
    const auto &gen = m.generations[g];
    Bytes out;
    put(out, g, 4);
    put(out, a.table_bytes.empty() ? 0 : aux_has_tables, 4);
    put(out, gen.record_offset, 8);
    put(out, a.index_bytes, 4);
    add(out, a.fingerprint);
    put(out, gen.end_frame - gen.first_frame, 4);
    put_column(out, a.table_bytes, 4, [](std::uint32_t n) { return n; });
    for (const auto &b : std::span{m.additions}.first(g)) {
        put(out, b.index_offset, 8);
        put(out, b.index_bytes, 4);
        put(out, b.aux_offset, 8);
        put(out, b.aux_bytes, 4);
    }
    const bool protects = a.recovery.kind != Recovery::Kind::none;
    const bool has_log = !a.change_log.empty();
    put(out,
        (a.added_time ? 1 : 0) + (a.note.empty() ? 0 : 1) + (protects ? 1 : 0) + (has_log ? 1 : 0),
        2);
    if (a.added_time) {
        Bytes time;
        put(time, static_cast<std::uint64_t>(*a.added_time), 8);
        put_item(out, item_added_time, time);
    }
    if (!a.note.empty()) {
        put_item(out, item_note, std::as_bytes(std::span{a.note}));
    }
    if (protects) {
        Bytes setting;
        put(setting, static_cast<std::uint8_t>(a.recovery.kind), 1);
        put(setting, 0, 1);
        put(setting, a.recovery.value, 2);
        put(setting, a.recovery.volume_bytes, 8);
        put_item(out, item_recovery, setting);
    }
    if (has_log) {
        put_item(out, item_change_log, encode_change_log(a.change_log));
    }
    return out;
}

std::expected<Aux, Error> read_additional(View raw, std::uint64_t &change_log_budget) {
    const auto bad = [] { return std::unexpected(malformed("bad additional record")); };
    Aux out;
    auto &a = out.addition;
    Reader r{raw, 0};
    const auto number = r.get(4), flags = r.get(4), start = r.get(8), index_bytes = r.get(4);
    if (!index_bytes || *number >= max_generations || left(r) < a.fingerprint.size() + 4) {
        return bad();
    }
    if ((*flags & ~std::uint64_t{aux_has_tables}) != 0) {
        return std::unexpected(unsupported("unknown flags in an additional record"));
    }
    out.number = static_cast<std::uint32_t>(*number);
    out.start = *start;
    a.index_bytes = static_cast<std::uint32_t>(*index_bytes);
    std::ranges::copy(raw.subspan(r.at, a.fingerprint.size()), a.fingerprint.begin());
    r.at += a.fingerprint.size();
    out.frames = static_cast<std::uint32_t>(*r.get(4));
    if (*flags != 0) {
        // Tables come with frames only, so that nothing has two spellings.
        if (out.frames == 0 || out.frames > left(r) / 4) {
            return bad();
        }
        a.table_bytes.reserve(out.frames);
        for (std::uint32_t i = 0; i < out.frames; ++i) {
            a.table_bytes.push_back(static_cast<std::uint32_t>(*r.get(4)));
            if (a.table_bytes.back() <= record_v2_overhead) {
                return bad();
            }
        }
    }
    if (left(r) / place_bytes < out.number) {
        return bad();
    }
    for (std::uint32_t i = 0; i < out.number; ++i) {
        Place p;
        p.index_offset = *r.get(8);
        p.index_bytes = static_cast<std::uint32_t>(*r.get(4));
        p.aux_offset = *r.get(8);
        p.aux_bytes = static_cast<std::uint32_t>(*r.get(4));
        out.before.push_back(p);
    }
    const auto items = r.get(2);
    if (!items) {
        return bad();
    }
    std::uint64_t last = 0;
    for (std::uint64_t i = 0; i < *items; ++i) {
        const auto type = r.get(2), length = r.get(4);
        if (!length || *length > left(r) || *type <= last) {
            return bad();
        }
        last = *type;
        const auto data = raw.subspan(r.at, static_cast<std::size_t>(*length));
        r.at += data.size();
        if (*type == item_added_time) {
            Reader t{data, 0};
            const auto time = t.get(8);
            if (!time || data.size() != 8) {
                return bad();
            }
            a.added_time = static_cast<std::int64_t>(*time);
        } else if (*type == item_note) {
            a.note.assign(reinterpret_cast<const char *>(data.data()), data.size());
            if (a.note.empty() || !valid_note(a.note)) {
                return bad();
            }
        } else if (*type == item_recovery) {
            Reader s{data, 0};
            const auto kind = s.get(1), zero = s.get(1), value = s.get(2), volume = s.get(8);
            if (!volume || data.size() != 12 || *kind == 0) {
                return bad();
            }
            if (*kind > static_cast<std::uint8_t>(Recovery::Kind::volumes) || *zero != 0) {
                return std::unexpected(unsupported("unknown kind of recovery data"));
            }
            a.recovery = {static_cast<Recovery::Kind>(*kind), static_cast<std::uint16_t>(*value),
                          *volume};
        } else if (*type == item_change_log) {
            auto log = read_change_log(data, change_log_budget);
            if (!log) {
                return std::unexpected(log.error());
            }
            a.change_log = std::move(*log);
        } else {
            return std::unexpected(unsupported("unknown item in an additional record"));
        }
    }
    return r.at == raw.size() ? std::expected<Aux, Error>{std::move(out)} : bad();
}

// ---- the footer ----------------------------------------------------------------------------
Bytes footer(std::uint64_t at, std::uint64_t aux_offset, std::uint32_t aux_bytes, bool recovery,
             bool history) {
    Bytes out;
    put(out, at, 8);
    put(out, aux_offset, 8);
    put(out, aux_bytes, 4);
    put(out, flag_experimental, 4);
    const std::uint64_t features =
        (recovery ? feature_recovery : 0) | (history ? feature_history : 0);
    put(out, features, 8);
    put(out, crc32c(out), 4);
    add(out, as_bytes(footer_magic));
    return out;
}

// Where the footer at `at` says the additional record is. It ends where the footer starts, or where
// recovery data does.
struct FooterPlace : Place {
    bool recovery = false;
    bool history = false;
};
std::expected<FooterPlace, Error> read_footer(View bytes, std::uint64_t at) {
    if (bytes.size() != footer_v2_bytes ||
        !has_tag(bytes.last(footer_magic.size()), footer_magic)) {
        return std::unexpected(malformed("bad footer magic"));
    }
    Reader r{bytes, 0};
    const auto own = r.get(8), aux = r.get(8), size = r.get(4), flags = r.get(4),
               features = r.get(8);
    if (r.get(4) != crc32c(bytes.first(32))) {
        return std::unexpected(corrupt("footer checksum mismatch"));
    }
    if (*flags != flag_experimental || (*features & ~(feature_recovery | feature_history)) != 0) {
        return std::unexpected(unsupported("the archive uses features this version does not know"));
    }
    const bool has_recovery = (*features & feature_recovery) != 0;
    const bool has_history = (*features & feature_history) != 0;
    if (*own != at || *aux < header_bytes || *aux > at || at - *aux < *size ||
        (!has_recovery && at - *aux != *size)) {
        return std::unexpected(malformed("bad footer"));
    }
    FooterPlace out;
    out.aux_offset = *aux;
    out.aux_bytes = static_cast<std::uint32_t>(*size);
    out.recovery = has_recovery;
    out.history = has_history;
    return out;
}

std::expected<Bytes, Error> read_bounded(const ReadAt &read, std::uint64_t offset,
                                         std::uint64_t size) {
    if (size > max_trailer_stored + footer_v2_bytes) {
        return std::unexpected(too_large("an index record is too large"));
    }
    auto bytes = read(offset, size);
    if (bytes && bytes->size() != size) {
        return std::unexpected(malformed("range outside the archive"));
    }
    return bytes;
}

// Tag, addition, strategy and the frame's facts, then its files.
Bytes front_table(std::uint32_t g, const Recipe &recipe, std::uint32_t first_frame,
                  std::uint32_t frame, const Frame &f, const FrameFacts &facts,
                  std::span<const Entry *const> files, std::uint32_t piece_crc) {
    Bytes out;
    put(out, g, 4);
    put(out, frame, 4);
    put_strategy(out, recipe);
    put(out, f.raw, 8);
    put(out, f.stored, 8);
    put(out, f.group, 1);
    put(out, facts.codec, 1);
    put(out, facts.filter, 1);
    put(out, 0, 1);
    put(out, facts.dictionary, 4);
    add(out, facts.sha256);
    put(out, files.size(), 4);
    put_paths(out, files, [](const Entry *e) -> std::string_view { return e->path; });
    put_column(out, files, 8, [](const Entry *e) { return e->size; });
    put_column(out, files, 8, [](const Entry *e) { return e->modified; });
    put_column(out, files, 8, [](const Entry *e) { return e->frame_offset; });
    put_column(out, files, 4, [&](const Entry *e) { return frame - (e->frame - first_frame); });
    put_column(out, files, 4, [&](const Entry *e) { return e->frames > 1 ? piece_crc : e->crc; });
    return out;
}
} // namespace

std::expected<void, Error> check_content_size(const Index &index, std::uint64_t new_frames) {
    std::uint64_t bytes = 0;
    for (std::size_t g = 0; g < index.generations.size(); ++g) {
        const auto &gen = index.generations[g];
        bytes += content_bytes(index, g,
                               g + 1 == index.generations.size() ? new_frames
                                                                 : gen.end_frame - gen.first_frame);
    }
    if (bytes > max_metadata_raw) {
        return std::unexpected(too_large(
            "the index would be larger than " + std::to_string(max_metadata_raw >> 20) + " MiB" +
            (shared_limit(index.generations.back().recipe.fields) == 0
                 ? "; blocks of 1 MiB (--block 1M) instead of one per file need far less"
                 : "")));
    }
    return {};
}

bool valid_note(std::string_view note) {
    return note.size() <= max_note_bytes && internal::unicode::decode_utf8(note).has_value();
}

std::uint64_t change_log_entry_bytes(const ChangeLogEntry &entry) noexcept {
    std::uint64_t bytes = change_log_entry_head_bytes;
    for (const auto &t : entry.targets) {
        bytes += change_log_target_head_bytes + t.path.size();
    }
    return bytes;
}

std::uint64_t change_log_bytes(const ChangeLog &log) noexcept {
    if (log.empty()) {
        return 0;
    }
    std::uint64_t bytes = change_log_head_bytes;
    for (const auto &entry : log.entries) {
        bytes += change_log_entry_bytes(entry);
    }
    return bytes;
}

std::array<std::byte, header_bytes> header_v2() { return header_with(flag_experimental); }
std::array<std::byte, header_bytes> header_v2_encrypted() {
    return header_with(flag_experimental | flag_encrypted);
}

bool is_version_2(std::span<const std::byte> header) noexcept {
    Reader r{header, header_magic.size()};
    return header.size() >= header_bytes && has_tag(header, header_magic) &&
           r.get(4) == format_version_2;
}

bool is_encrypted(std::span<const std::byte> header) noexcept {
    if (!is_version_2(header)) {
        return false;
    }
    Reader r{header, 12};
    const auto flags = *r.get(4);
    r.at = 28;
    return (flags & flag_encrypted) != 0 && *r.get(4) == crc32c(header.first(28));
}

Error encrypted_not_supported() {
    return {ErrorCode::unsupported_feature,
            "the archive is encrypted, and this cannot be done with such an archive yet (seedarc "
            "decrypt writes it without encryption)"};
}

FrameFacts frame_facts(const RecipeFields &recipe, std::uint8_t group, std::uint64_t raw,
                       std::uint32_t jpeg_blocks) noexcept {
    FrameFacts out;
    if (group == store_group) {
        return out;
    }
    if (group == jpeg_group) {
        if (jpeg_blocks != 0) {
            out.codec = codec::frame_codec_jpeg;
            out.dictionary = jpeg_blocks;
        }
        return out;
    }
    out.codec = recipe.codec == codec::solid_zstd ? 1 : 2;
    out.filter = recipe.filter;
    out.dictionary =
        codec::solid_frame_dictionary(recipe.codec, recipe.level, recipe.extreme, dict_size(recipe),
                                      static_cast<std::size_t>(raw));
    return out;
}

FrameFiles::FrameFiles(std::span<const Entry> entries, std::uint32_t first_frame,
                       std::size_t frames)
    : first_frame_(first_frame), at_first_(frames), owner_(frames) {
    for (std::size_t f = 0; f < frames; ++f) {
        owner_[f] = static_cast<std::uint32_t>(f);
    }
    for (const auto &e : entries) {
        const auto first = e.frame - first_frame;
        at_first_[first].push_back(&e);
        if (e.frames > 1 && owner_[first + 1] == first + 1) { // aliases share their range
            std::fill_n(owner_.begin() + first, e.frames, first);
        }
    }
}

std::vector<const Entry *> FrameFiles::of(std::size_t frame) const {
    std::vector<const Entry *> out;
    for (const auto *e : at_first_[owner_[frame]]) {
        if (e->frame - first_frame_ == frame || e->frames > 1) {
            out.push_back(e);
        }
    }
    return out;
}

std::expected<std::vector<std::byte>, Error>
front_table_record(std::uint64_t offset, std::uint32_t g, const Recipe &recipe,
                   std::uint32_t first_frame, std::uint32_t frame, const Frame &f,
                   const FrameFacts &facts, std::span<const Entry *const> files,
                   std::uint32_t piece_crc) {
    return make_record(table_tag, offset,
                       front_table(g, recipe, first_frame, frame, f, facts, files, piece_crc),
                       trailer_level(recipe));
}

std::expected<std::vector<std::byte>, Error> addition_tail(Index &m) {
    const auto g = m.generations.size() - 1;
    if (m.generations.size() > max_generations || m.additions.size() != m.generations.size() ||
        m.facts.size() != m.frames.size()) {
        return std::unexpected(too_large("too many additions for one archive"));
    }
    auto &a = m.additions[g];
    const auto level = trailer_level(m.generations[g].recipe);
    const auto raw = content(m, g);
    a.fingerprint =
        fingerprint(g == 0 ? codec::Sha256Digest{} : m.additions[g - 1].fingerprint, raw);
    a.index_offset = m.trailer_offset;
    auto out = make_record(index_tag, a.index_offset, raw, level);
    if (!out) {
        return std::unexpected(out.error());
    }
    a.index_bytes = static_cast<std::uint32_t>(out->size());
    a.aux_offset = a.index_offset + a.index_bytes;
    const auto aux = make_record(aux_tag, a.aux_offset, additional(m, g), level);
    if (!aux) {
        return std::unexpected(aux.error());
    }
    a.aux_bytes = static_cast<std::uint32_t>(aux->size());
    a.recovery_bytes = 0;
    if (a.recovery.kind != Recovery::Kind::none) {
        const auto l = layout_of(m, g);
        if (!l) {
            return std::unexpected(l.error());
        }
        a.recovery_bytes = l->segment_bytes();
    }
    const bool recovery =
        std::ranges::any_of(m.additions, [](const Addition &x) { return x.recovery_bytes != 0; });
    add(*out, *aux);
    add(*out, footer(a.aux_offset + a.aux_bytes + a.recovery_bytes, a.aux_offset, a.aux_bytes,
                     recovery, m.history));
    return out;
}

std::expected<Index, Error> read_index_v2(const ReadAt &read, std::uint64_t size) {
    if (size < header_bytes + footer_v2_bytes) {
        return std::unexpected(malformed("not a SeedArc solid archive (too short)"));
    }
    const auto head = read_bounded(read, 0, header_bytes);
    if (!head) {
        return std::unexpected(head.error());
    }
    if (!is_version_2(*head)) {
        return std::unexpected(malformed("not a format version 2 archive"));
    }
    if (is_encrypted(*head)) {
        return std::unexpected(encrypted_not_supported());
    }
    if (!std::ranges::equal(*head, header_v2())) {
        // One answer for other flags and for damage: version 1's frozen bad samples hold a header
        // that only claims version 2, and every reader must call it unsupported (ADR-0017).
        return std::unexpected(unsupported("unsupported or damaged header of format version 2"));
    }
    Budgets budgets;
    Index m;
    m.format = format_version_2;
    const auto read_aux = [&](const Place &p) -> std::expected<Aux, Error> {
        const auto bytes = read_bounded(read, p.aux_offset, p.aux_bytes);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        const auto raw = open_record(aux_tag, p.aux_offset, *bytes, budgets.metadata);
        if (!raw) {
            return std::unexpected(raw.error());
        }
        m.trailer_raw_bytes += raw->size();
        m.trailer_stored_bytes += bytes->size();
        auto aux = read_additional(*raw, budgets.change_log);
        if (aux && m.history && !aux->addition.change_log.empty()) {
            return std::unexpected(malformed("a history archive cannot hold a change log"));
        }
        return aux;
    };
    // The last footer and additional record say where the others are.
    const auto last_at = size - footer_v2_bytes;
    const auto last_footer = read_bounded(read, last_at, footer_v2_bytes);
    if (!last_footer) {
        return std::unexpected(last_footer.error());
    }
    auto last_place = read_footer(*last_footer, last_at);
    if (!last_place) {
        return std::unexpected(last_place.error());
    }
    m.history = last_place->history;
    auto last = read_aux(*last_place);
    if (!last) {
        return std::unexpected(last.error());
    }
    if (last->addition.index_bytes > last_place->aux_offset - header_bytes) {
        return std::unexpected(malformed("bad content index size"));
    }
    last_place->index_bytes = last->addition.index_bytes;
    last_place->index_offset = last_place->aux_offset - last_place->index_bytes;
    auto places = last->before;
    places.push_back(*last_place);
    bool recovery = false; // in an addition so far

    std::uint64_t start = header_bytes;
    codec::Sha256Digest print{};
    for (std::uint32_t g = 0; g < places.size(); ++g) {
        const auto &p = places[g];
        const bool is_last = g + 1 == places.size();
        const auto follows = [&](std::uint64_t at, std::uint64_t n) { return n <= last_at - at; };
        if (p.index_offset < start || p.index_offset > last_at ||
            !follows(p.index_offset, p.index_bytes) ||
            p.aux_offset != p.index_offset + p.index_bytes || !follows(p.aux_offset, p.aux_bytes)) {
            return std::unexpected(malformed("bad place of an addition"));
        }
        auto aux = is_last ? std::move(last) : read_aux(p);
        if (!aux) {
            return std::unexpected(aux.error());
        }
        auto footer_at = p.aux_offset + p.aux_bytes;
        if (aux->addition.recovery.kind != Recovery::Kind::none) {
            const auto from = g == 0 ? 0 : start;
            const auto l = recovery_layout(aux->addition.recovery, from, footer_at - from);
            if (!l) {
                return std::unexpected(l.error());
            }
            aux->addition.recovery_bytes = l->segment_bytes();
            if (!follows(footer_at, aux->addition.recovery_bytes)) {
                return std::unexpected(malformed("bad place of an addition"));
            }
            footer_at += aux->addition.recovery_bytes;
            recovery = true;
        }
        if (is_last) {
            if (footer_at != last_at || last_place->recovery != recovery) {
                return std::unexpected(malformed("bad footer"));
            }
        } else {
            if (!follows(footer_at, footer_v2_bytes)) {
                return std::unexpected(malformed("bad place of an addition"));
            }
            const auto bytes = read_bounded(read, footer_at, footer_v2_bytes);
            if (!bytes) {
                return std::unexpected(bytes.error());
            }
            const auto there = read_footer(*bytes, footer_at);
            if (!there) {
                return std::unexpected(there.error());
            }
            if (there->aux_offset != p.aux_offset || there->recovery != recovery ||
                there->history != m.history) {
                return std::unexpected(malformed("bad footer"));
            }
        }
        if (aux->number != g || aux->start != start || aux->addition.index_bytes != p.index_bytes ||
            !std::ranges::equal(aux->before, std::span{places}.first(g))) {
            return std::unexpected(malformed("the additions do not follow one another"));
        }
        const auto stored = read_bounded(read, p.index_offset, p.index_bytes);
        if (!stored) {
            return std::unexpected(stored.error());
        }
        const auto raw = open_record(index_tag, p.index_offset, *stored, budgets.metadata);
        if (!raw) {
            return std::unexpected(raw.error());
        }
        m.trailer_raw_bytes += raw->size();
        m.trailer_stored_bytes += stored->size();
        print = fingerprint(print, *raw);
        if (print != aux->addition.fingerprint) {
            return std::unexpected(corrupt("content fingerprint mismatch"));
        }
        auto &a = aux->addition;
        a.index_offset = p.index_offset;
        a.aux_offset = p.aux_offset;
        a.aux_bytes = p.aux_bytes;
        const auto frames = aux->frames;
        const auto frames_before = m.frames.size();
        m.additions.push_back(std::move(a));
        if (auto ok = read_content(*raw, start, m, budgets, true, m.history); !ok) {
            return std::unexpected(ok.error());
        }
        if (m.frames.size() - frames_before != frames) {
            return std::unexpected(malformed("bad frame count"));
        }
        if (std::uint64_t{m.generations[g].end_file - m.generations[g].first_file} +
                m.additions[g].change_log.removed_files_from_here >
            max_archive_files) {
            return std::unexpected(
                malformed("change log removed file count exceeds archive limit"));
        }
        start = footer_at + footer_v2_bytes;
    }
    m.trailer_offset = places.back().index_offset;
    m.trailer_level = trailer_level(m.generations.back().recipe);
    if (auto ok = check_entries(m); !ok) {
        return std::unexpected(ok.error());
    }
    if (m.history) {
        if (auto ok = check_history_index(m); !ok) {
            return std::unexpected(ok.error());
        }
    } else {
        if (auto ok = join_directories(m); !ok) {
            return std::unexpected(ok.error());
        }
        if (auto ok = check_paths(m); !ok) {
            return std::unexpected(ok.error());
        }
    }
    return m;
}

std::expected<std::vector<std::byte>, Error> additional_record(const ReadAt &read,
                                                               const Addition &a) {
    const auto bytes = read_bounded(read, a.aux_offset, a.aux_bytes);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    auto budget = max_metadata_raw;
    return open_record(aux_tag, a.aux_offset, *bytes, budget);
}

std::expected<void, Error> check_front_tables(const ReadAt &read, const Index &m,
                                              std::span<const std::uint32_t> piece_crc,
                                              const std::stop_token &stop) {
    for (std::uint32_t g = 0; g < m.additions.size(); ++g) {
        const auto &tables = m.additions[g].table_bytes;
        if (tables.empty()) {
            continue;
        }
        const auto &gen = m.generations[g];
        const FrameFiles files{
            std::span{m.entries}.subspan(gen.first_file, gen.end_file - gen.first_file),
            gen.first_frame, tables.size()};
        for (std::uint32_t i = 0; i < tables.size(); ++i) {
            if (stop.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "reading cancelled"});
            }
            const auto f = gen.first_frame + i;
            const auto at = m.frames[f].offset - tables[i];
            const auto bytes = read_bounded(read, at, tables[i]);
            if (!bytes) {
                return std::unexpected(bytes.error());
            }
            auto budget = max_trailer_raw;
            const auto raw = open_record(table_tag, at, *bytes, budget);
            if (!raw) {
                return std::unexpected(raw.error());
            }
            if (*raw != front_table(g, gen.recipe, gen.first_frame, i, m.frames[f], m.facts[f],
                                    files.of(i), piece_crc[f])) {
                return std::unexpected(corrupt("a front table differs from the index"));
            }
        }
    }
    return {};
}

std::optional<RecordHead> record_head_at(std::span<const std::byte> head, std::uint64_t offset,
                                         std::uint64_t size) {
    if (head.size() < record_v2_overhead || offset > size) {
        return std::nullopt;
    }
    RecordHead out;
    if (has_tag(head, table_tag)) {
        out.kind = RecordKind::front_table;
    } else if (has_tag(head, index_tag)) {
        out.kind = RecordKind::content_index;
    } else if (has_tag(head, aux_tag)) {
        out.kind = RecordKind::additional;
    } else {
        return std::nullopt;
    }
    Reader r{head, table_tag.size()};
    const auto own = *r.get(8), raw = *r.get(4), stored = *r.get(4);
    if (own != offset || raw == 0 || raw > max_trailer_raw || stored == 0 ||
        stored > max_trailer_stored) {
        return std::nullopt;
    }
    out.bytes = stored + record_v2_overhead;
    return out.bytes <= size - offset ? std::optional{out} : std::nullopt;
}

bool record_intact(std::span<const std::byte> record) {
    if (record.size() <= record_v2_overhead) {
        return false;
    }
    Reader tail{record, record.size() - 4};
    return tail.get(4) == crc32c(record.first(record.size() - 4));
}

bool footer_intact(std::span<const std::byte> bytes, std::uint64_t offset) {
    return read_footer(bytes, offset).has_value();
}

bool footer_has_history(std::span<const std::byte> bytes, std::uint64_t offset) {
    const auto f = read_footer(bytes, offset);
    return f.has_value() && f->history;
}

std::optional<LoneFooterInfo> read_lone_footer_info(std::span<const std::byte> bytes,
                                                    std::uint64_t offset) {
    const auto f = read_footer(bytes, offset);
    if (!f) {
        return std::nullopt;
    }
    return LoneFooterInfo{f->aux_offset, f->aux_bytes, f->recovery, f->history};
}

std::expected<LoneAuxInfo, Error> read_lone_aux_info(std::span<const std::byte> aux_record,
                                                     std::uint64_t offset, SalvageBudget &budget) {
    const auto raw = open_record(aux_tag, offset, aux_record, budget.metadata);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    const auto aux = read_additional(*raw, budget.change_log);
    if (!aux) {
        return std::unexpected(aux.error());
    }
    LoneAuxInfo info;
    info.number = aux->number;
    info.index_bytes = aux->addition.index_bytes;
    info.index_offset =
        offset >= aux->addition.index_bytes ? offset - aux->addition.index_bytes : 0;
    info.before_indexes.reserve(aux->before.size());
    for (const auto &p : aux->before) {
        info.before_indexes.emplace_back(p.index_offset, p.index_bytes);
    }
    return info;
}

std::expected<FrontTable, Error> read_front_table(std::span<const std::byte> record,
                                                  std::uint64_t offset, SalvageBudget &budget) {
    const auto bad = [] { return std::unexpected(malformed("bad front table")); };
    const auto raw = open_record(table_tag, offset, record, budget.metadata);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    Reader r{*raw, 0};
    FrontTable out;
    const auto generation = r.get(4), number = r.get(4), revision = r.get(2), zero = r.get(2),
               seed = r.get(4);
    if (!seed || *generation >= max_generations || *zero != 0 ||
        !canonical_record(static_cast<std::uint16_t>(*revision),
                          static_cast<std::uint32_t>(*seed))) {
        return bad();
    }
    out.generation = static_cast<std::uint32_t>(*generation);
    out.number = static_cast<std::uint32_t>(*number);
    out.recipe = decode_seed(static_cast<std::uint32_t>(*seed));
    const auto &fields = out.recipe.fields;
    const auto raw_size = r.get(8), stored = r.get(8), group = r.get(1), codec_id = r.get(1),
               filter = r.get(1), zero_2 = r.get(1), dictionary = r.get(4);
    if (!dictionary || left(r) < out.facts.sha256.size() + 4) {
        return bad();
    }
    out.frame.raw = *raw_size;
    out.frame.stored = *stored;
    out.frame.group = static_cast<std::uint8_t>(*group);
    if (*zero_2 != 0 || out.frame.raw > frame_limit(fields) ||
        !frame_fits(fields, max_groups, out.frame, *codec_id, *dictionary)) {
        return bad();
    }
    out.facts = facts_wanted(fields, out.frame, *codec_id, *dictionary);
    if (*codec_id != out.facts.codec || *filter != out.facts.filter ||
        *dictionary != out.facts.dictionary) {
        return bad();
    }
    std::ranges::copy(View{*raw}.subspan(r.at, out.facts.sha256.size()), out.facts.sha256.begin());
    r.at += out.facts.sha256.size();
    const auto count = r.get(4);
    if (*count == 0 || *count > max_archive_files || *count > left(r) / 36) {
        return bad();
    }
    const auto files = static_cast<std::size_t>(*count);
    auto paths = read_paths(r, files, budget.paths);
    if (!paths) {
        return std::unexpected(paths.error());
    }
    if (left(r) != files * 32) {
        return bad();
    }
    auto size = column(r, files, 8), modified = column(r, files, 8), at = column(r, files, 8),
         piece = column(r, files, 4), crc = column(r, files, 4);
    const bool photo = out.frame.group == jpeg_group;
    const auto limit = frame_limit(fields), shared = photo ? 0 : shared_limit(fields);
    const auto alone = [&](const Entry &e) { return e.size > shared; }; // has its frames to itself
    std::uint64_t joined = 0;
    std::set<std::pair<std::uint64_t, std::uint64_t>> placed;
    out.files.reserve(files);
    for (auto &path : *paths) {
        Entry e;
        e.path = std::move(path);
        e.size = *size.get(8);
        e.modified = static_cast<std::int64_t>(*modified.get(8));
        e.frame_offset = *at.get(8);
        e.frame = static_cast<std::uint32_t>(*piece.get(4));
        e.crc = static_cast<std::uint32_t>(*crc.get(4));
        e.group = out.frame.group;
        const auto pieces = frames_for(e.size, limit);
        if (pieces > std::numeric_limits<std::uint32_t>::max() || e.frame >= pieces ||
            e.frame > out.number || (photo && (e.size == 0 || pieces != 1))) {
            return bad();
        }
        e.frames = static_cast<std::uint32_t>(pieces);
        if (alone(e)) {
            // Its copies are alike.
            if (e.frame_offset != 0 || out.frame.raw != std::min(limit, e.size - e.frame * limit) ||
                (!out.files.empty() &&
                 (out.files[0].size != e.size || out.files[0].frame != e.frame ||
                  out.files[0].crc != e.crc))) {
                return bad();
            }
            joined = out.frame.raw;
        } else {
            // The files lie one behind the other; anything else is a copy of an earlier one.
            if (!out.files.empty() && alone(out.files[0])) {
                return bad();
            }
            if (e.frame_offset == joined && e.size <= out.frame.raw - joined &&
                e.size <= shared - joined) {
                joined += e.size;
                placed.emplace(e.frame_offset, e.size);
            } else if (!placed.contains({e.frame_offset, e.size})) {
                return bad();
            }
        }
        out.files.push_back(std::move(e));
    }
    if (std::max<std::uint64_t>(joined, 1) != out.frame.raw) {
        return bad();
    }
    return out;
}

std::expected<Index, Error> read_lone_addition(std::span<const std::byte> record,
                                               std::uint64_t offset,
                                               std::span<const std::byte> aux_record,
                                               SalvageBudget &budget) {
    const auto raw = open_record(index_tag, offset, record, budget.metadata);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    Index m;
    m.format = format_version_2;
    std::uint64_t start = 0;
    std::uint32_t frames = 0;
    const bool placed = !aux_record.empty();
    if (placed) {
        const auto extra =
            open_record(aux_tag, offset + record.size(), aux_record, budget.metadata);
        if (!extra) {
            return std::unexpected(extra.error());
        }
        auto aux = read_additional(*extra, budget.change_log);
        if (!aux) {
            return std::unexpected(aux.error());
        }
        if (aux->addition.index_bytes != record.size() || aux->start < header_bytes ||
            aux->start > offset) {
            return std::unexpected(malformed("the additional record is of another addition"));
        }
        start = aux->start;
        frames = aux->frames;
        auto &a = aux->addition;
        a.aux_offset = offset + record.size();
        a.aux_bytes = static_cast<std::uint32_t>(aux_record.size());
        if (const auto from = aux->number == 0 ? 0 : start;
            a.recovery.kind != Recovery::Kind::none) {
            const auto l = recovery_layout(a.recovery, from, a.aux_offset + a.aux_bytes - from);
            if (!l) {
                return std::unexpected(l.error());
            }
            a.recovery_bytes = l->segment_bytes();
        }
        m.additions.push_back(std::move(aux->addition));
    } else {
        m.additions.emplace_back();
    }
    m.additions.back().index_offset = offset;
    m.additions.back().index_bytes = static_cast<std::uint32_t>(record.size());
    Budgets budgets;
    budgets.paths = budget.paths;
    if (auto ok = read_content(*raw, start, m, budgets, placed); !ok) {
        return std::unexpected(ok.error());
    }
    budget.paths = budgets.paths;
    if (placed && m.frames.size() != frames) {
        return std::unexpected(malformed("bad frame count"));
    }
    if (auto ok = check_entries(m); !ok) {
        return std::unexpected(ok.error());
    }
    return m;
}
} // namespace seedarc::experimental::solid
