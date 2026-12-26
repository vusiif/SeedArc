// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/salvage.hpp"

#include "codec/sha256.hpp"
#include "filesystem/archive_path_internal.hpp"
#include "filesystem/unicode_profile.hpp"
#include "seedarc/archive_path.hpp"
#include "solid/container_v2.hpp"
#include "solid/encrypted_salvage.hpp"
#include "solid/inspect.hpp"
#include "solid/progress.hpp"
#include "solid/staging.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

namespace seedarc::experimental {
namespace solid {
namespace {
using Bytes = std::vector<std::byte>;
using Range = std::pair<std::uint64_t, std::uint64_t>; // [first, second) of the archive
constexpr std::uint64_t scan_block = std::uint64_t{1} << 20;
constexpr std::uint64_t sector = 4096;

struct Found {
    RecordKind kind = RecordKind::footer;
    std::uint64_t offset = 0;
    Bytes bytes;
    [[nodiscard]] std::uint64_t end() const noexcept { return offset + bytes.size(); }
};

// Looks for intact records. A record counts only where it says it lies.
class Scanner {
  public:
    Scanner(ArchiveFile &archive, const std::stop_token &stop)
        : archive_(archive), read_(reader_of(archive)), size_(archive.size), stop_(stop),
          gaps_(archive.volumes ? archive.volumes->gaps() : archive.holes),
          // Every head that looks right makes its whole record be read; in a file made for it that
          // could be the same bytes over and over.
          wasted_left_(std::min(there(), std::uint64_t{1} << 58) * 16 + 64 * scan_block) {}

    // The record at `at`, if one is intact there.
    std::expected<std::optional<Found>, Error> here(std::uint64_t at) {
        if (at + footer_v2_bytes <= size_) {
            const auto bytes = read_(at, footer_v2_bytes);
            if (bytes && footer_intact(*bytes, at)) {
                return Found{RecordKind::footer, at, std::move(*bytes)};
            }
        }
        if (size_ - at < record_v2_overhead) {
            return std::nullopt;
        }
        const auto head = read_(at, record_v2_overhead);
        if (!head) {
            return std::nullopt; // unreadable: as good as damaged
        }
        return whole(*head, at);
    }

    // The first intact record at `from` or later.
    std::expected<std::optional<Found>, Error> next(std::uint64_t from) {
        // Tags start with "SARC"; a footer has its own 36 bytes before its tag.
        constexpr std::uint64_t before = footer_v2_bytes - 8;
        for (auto base = from / scan_block * scan_block; base < size_;
             base += std::min(scan_block, size_ - base)) {
            if (stop_.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "salvaging cancelled"});
            }
            base = past_gap(gaps_, base, scan_block);
            from = std::max(from, base);
            load(base);
            const std::string_view text{reinterpret_cast<const char *>(block_.data()),
                                        block_.size()};
            const auto first = static_cast<std::size_t>(from > base ? from - base : 0);
            for (auto p = text.find("SARC", first); p != std::string_view::npos && p < scan_block;
                 p = text.find("SARC", p + 1)) {
                const auto tag = base + p;
                if (text.substr(p, 8) == "SARCEND2") {
                    if (tag >= from + before) {
                        const auto bytes = read_(tag - before, footer_v2_bytes);
                        if (bytes && footer_intact(*bytes, tag - before)) {
                            return Found{RecordKind::footer, tag - before, std::move(*bytes)};
                        }
                    }
                    continue;
                }
                auto r = whole(std::span{block_}.subspan(p), tag);
                if (!r || *r) {
                    return r;
                }
            }
        }
        return std::nullopt;
    }

    // Counts bytes read for nothing.
    std::expected<void, Error> waste(std::uint64_t bytes) {
        if (bytes > wasted_left_) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "too many damaged records that look whole"});
        }
        wasted_left_ -= bytes;
        return {};
    }

  private:
    // The bytes that no missing volume took.
    [[nodiscard]] std::uint64_t there() const {
        auto n = size_;
        for (const auto &[from, to] : gaps_) {
            n -= to - from;
        }
        return n;
    }

    std::expected<std::optional<Found>, Error> whole(std::span<const std::byte> head,
                                                     std::uint64_t at) {
        const auto record = record_head_at(head, at, size_);
        if (!record || bytes_there(archive_, at, record->bytes) != record->bytes) {
            return std::nullopt;
        }
        auto bytes = read_(at, record->bytes);
        if (!bytes) {
            if (bytes.error().code == ErrorCode::resource_limit) {
                return std::unexpected(bytes.error());
            }
            return std::nullopt;
        }
        if (record_intact(*bytes)) {
            return Found{record->kind, at, std::move(*bytes)};
        }
        if (auto ok = waste(record->bytes); !ok) {
            return std::unexpected(ok.error());
        }
        return std::nullopt;
    }

    // The block at `base`, with a record's head more; what cannot be read counts as zeros, sector
    // by sector.
    void load(std::uint64_t base) {
        if (base == block_at_) {
            return;
        }
        const auto count = std::min(size_ - base, scan_block + record_v2_overhead);
        if (auto bytes = read_(base, count)) {
            block_ = std::move(*bytes);
        } else {
            block_.assign(static_cast<std::size_t>(count), std::byte{0});
            for (std::uint64_t i = 0; i < count; i += sector) {
                if (const auto part = read_(base + i, std::min(sector, count - i))) {
                    std::ranges::copy(*part, block_.begin() + static_cast<std::ptrdiff_t>(i));
                }
            }
        }
        block_at_ = base;
    }

    ArchiveFile &archive_;
    ReadAt read_;
    std::uint64_t size_;
    const std::stop_token &stop_;
    std::vector<Range> gaps_; // missing volumes, in order
    std::uint64_t wasted_left_;
    Bytes block_;
    std::uint64_t block_at_ = std::numeric_limits<std::uint64_t>::max();
};

struct Table {
    std::uint64_t offset = 0;
    std::uint64_t end = 0; // where its frame starts
    FrontTable table;
    bool used = false; // or not to be used
};
struct Lone { // an addition whose content index was found
    std::uint64_t offset = 0;
    Bytes index;
    Bytes aux;
    Index content;
    bool placed = false; // the frames' offsets are known
};
struct StandaloneAux {
    std::uint64_t offset = 0;
    Bytes bytes;
};
struct Records {
    std::vector<Table> tables;
    std::vector<Lone> additions;
    std::vector<StandaloneAux> aux_records; // every intact SARCAUX2 found (for history gen IDs)
    std::vector<Range> explained;
    bool saw_history_footer = false;
    std::optional<LoneFooterInfo> end_footer;
};

// From the start on: record, frame, record, frame; where that breaks, the next intact record.
std::expected<Records, Error> walk(ArchiveFile &a, const std::stop_token &stop) {
    Records out;
    out.explained.emplace_back(0, std::min<std::uint64_t>(header_bytes, a.size));
    Scanner scanner{a, stop};
    SalvageBudget tables;
    tables.metadata *= 2; // a split file is in the table of each of its frames
    tables.paths *= 2;
    const auto read = reader_of(a);
    for (std::uint64_t at = header_bytes; at < a.size;) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "salvaging cancelled"});
        }
        auto found = scanner.here(at);
        const bool expected_here = found && *found;
        if (found && !*found) {
            found = scanner.next(at);
        }
        if (!found) {
            return std::unexpected(found.error());
        }
        if (!*found) {
            break;
        }
        auto &r = **found;
        at = r.end();
        out.explained.emplace_back(r.offset, r.end());
        switch (r.kind) {
        case RecordKind::footer:
            if (const auto info = read_lone_footer_info(r.bytes, r.offset)) {
                if (info->history) {
                    out.saw_history_footer = true;
                }
                if (r.end() == a.size) {
                    out.end_footer = *info;
                }
            }
            break;
        case RecordKind::additional:
            out.aux_records.push_back(StandaloneAux{r.offset, r.bytes});
            if (!out.additions.empty() && out.additions.back().aux.empty() &&
                out.additions.back().offset + out.additions.back().index.size() == r.offset) {
                // The footer behind it says nothing that is not known now.
                out.explained.emplace_back(r.end(), std::min(r.end() + footer_v2_bytes, a.size));
                out.additions.back().aux = std::move(r.bytes);
            }
            break;
        case RecordKind::content_index: {
            if (out.additions.size() == max_generations) {
                return std::unexpected(Error{ErrorCode::resource_limit, "too many additions"});
            }
            Lone lone;
            lone.offset = r.offset;
            lone.index = std::move(r.bytes);
            out.additions.push_back(std::move(lone));
            break;
        }
        case RecordKind::front_table: {
            auto table = read_front_table(r.bytes, r.offset, tables);
            if (!table) {
                break; // its frame stays unexplained
            }
            const auto stored = table->frame.stored;
            Table entry{r.offset, at, std::move(*table), false};
            if (stored > a.size - at) { // cut short
                out.explained.emplace_back(at, a.size);
            } else if (expected_here) {
                out.explained.emplace_back(at, at + stored);
                at += stored;
            } else {
                // Found by searching, it may be part of a file's own bytes: only a frame that is
                // really there is stepped over.
                const bool there = bytes_there(a, at, stored) == stored;
                const auto intact = [&] {
                    const auto frame = read(at, stored);
                    return frame && codec::sha256({*frame}) == entry.table.facts.sha256;
                };
                if (there && intact()) {
                    out.explained.emplace_back(at, at + stored);
                    at += stored;
                } else {
                    if (auto ok = scanner.waste(there ? stored : 0); !ok) {
                        return std::unexpected(ok.error());
                    }
                }
            }
            out.tables.push_back(std::move(entry));
            break;
        }
        }
    }
    return out;
}

// Offsets of the frames of an addition without its additional record, from its end backwards: each
// frame ends where the next one's table starts. SHA-256 decides later whether they are right.
// Returns the unique generation number if every matched front table agrees on one.
std::optional<std::uint32_t> place_backwards(Lone &lone, std::vector<Table> &tables,
                                             std::uint64_t nowhere, std::vector<Range> &explained) {
    auto &frames = lone.content.frames;
    std::map<std::uint32_t, Table *> by_number;
    for (auto &t : tables) {
        if (!t.used && t.offset < lone.offset && t.table.number < frames.size() &&
            t.table.facts == lone.content.facts[t.table.number] &&
            t.table.frame.raw == frames[t.table.number].raw) {
            by_number.insert_or_assign(t.table.number, &t); // the nearest
        }
    }
    std::optional<std::uint32_t> matched_gen;
    bool gen_conflict = false;
    std::optional<std::uint64_t> end = lone.offset;
    for (std::size_t i = frames.size(); i-- > 0;) {
        auto &f = frames[i];
        const auto it = by_number.find(static_cast<std::uint32_t>(i));
        if (it != by_number.end()) {
            f.offset = it->second->end;
            it->second->used = true;
            if (!matched_gen) {
                matched_gen = it->second->table.generation;
            } else if (*matched_gen != it->second->table.generation) {
                gen_conflict = true;
            }
            end = it->second->offset;
        } else if (end && *end - header_bytes >= f.stored) {
            f.offset = *end - f.stored;
            explained.emplace_back(f.offset, *end);
            end = by_number.empty() ? std::optional{f.offset} : std::nullopt;
        } else {
            f.offset = nowhere;
            end.reset();
        }
    }
    return gen_conflict ? std::nullopt : matched_gen;
}

// Whether what was found at an offset belongs to an addition whose frames have places: one of its
// own front tables, or bytes of a file (inside a frame that is intact) that look like a record. An
// addition that only claims a range covers nothing there.
class Covers {
  public:
    explicit Covers(ArchiveFile &archive) : archive_(archive), read_(reader_of(archive)) {}

    // For additions that do not move until this object is gone.
    bool in_frame(const Lone &a, std::uint64_t offset) {
        const auto &frames = a.content.frames;
        for (auto i = first_after(a, offset); i-- > 0;) {
            const auto &f = frames[i];
            if (f.offset > offset) {
                continue; // no place, or a place out of order
            }
            if (offset - f.offset >= f.stored) {
                return false;
            }
            const auto known = intact_.find({f.offset, f.stored});
            if (known != intact_.end() && known->second.first == a.content.facts[i].sha256) {
                return known->second.second;
            }
            const auto bytes = bytes_there(archive_, f.offset, f.stored) == f.stored
                                   ? read_(f.offset, f.stored)
                                   : std::expected<Bytes, Error>{std::unexpect};
            const bool ok = bytes && codec::sha256({*bytes}) == a.content.facts[i].sha256;
            intact_.insert_or_assign({f.offset, f.stored},
                                     std::pair{a.content.facts[i].sha256, ok});
            return ok;
        }
        return false;
    }
    static bool own_table(const Lone &a, const Table &t) {
        const auto &c = a.content;
        return t.table.number < c.frames.size() && t.table.facts == c.facts[t.table.number] &&
               a.placed && t.offset >= c.generations[0].record_offset && t.offset < a.offset;
    }

  private:
    static std::size_t first_after(const Lone &a, std::uint64_t offset) {
        const auto &frames = a.content.frames;
        if (!a.placed) {
            return frames.size(); // some have no place
        }
        return static_cast<std::size_t>(
            std::ranges::upper_bound(frames, offset, {}, &Frame::offset) - frames.begin());
    }
    ArchiveFile &archive_;
    ReadAt read_;
    std::map<Range, std::pair<codec::Sha256Digest, bool>> intact_;
};

// The found pieces put together as one index, before anything is decoded.
class Gathering {
  public:
    explicit Gathering(std::uint64_t max_raw) : max_raw_(max_raw) {
        m.format = format_version_2;
        m.salvaged = true;
    }

    Index m;
    std::vector<std::optional<std::uint32_t>> piece_crc; // per frame
    std::vector<std::string> directories;
    std::vector<LostFile> lost;

    void add(Lone &lone, std::uint64_t nowhere) {
        auto &c = lone.content;
        const auto first = static_cast<std::uint32_t>(m.frames.size());
        const auto generation = begin(c.generations[0].recipe);
        for (std::size_t i = 0; i < c.frames.size(); ++i) {
            c.frames[i].generation = generation;
            frame(c.frames[i], c.facts[i], std::nullopt, nowhere);
        }
        for (auto &e : c.entries) {
            e.frame += first;
            m.entries.push_back(std::move(e));
        }
        auto &dirs = c.additions[0].directories;
        directories.insert(directories.end(), dirs.begin(), dirs.end());
    }

    // The front tables of one generation, by frame number.
    void add(const std::vector<Table *> &tables, std::uint64_t nowhere) {
        const auto generation = begin(tables.front()->table.recipe);
        for (std::size_t i = 0; i < tables.size(); ++i) {
            const auto &t = tables[i]->table;
            const auto at = static_cast<std::uint32_t>(m.frames.size());
            auto f = t.frame;
            f.generation = generation;
            f.offset = tables[i]->end;
            const bool split = t.files[0].frames > 1;
            for (std::size_t j = 0; j < t.files.size(); ++j) {
                auto e = t.files[j];
                if (!split) {
                    e.frame = at;
                } else if (e.frame != 0) {
                    continue; // with its first piece
                } else if (all_pieces(tables, i, j)) {
                    e.frame = at;
                    e.crc = 0; // known once every piece is decoded
                } else {
                    lost.push_back({e.path, "part of its data is damaged"});
                    continue;
                }
                m.entries.push_back(std::move(e));
            }
            if (split && t.files[0].frame != 0 && !continues(tables, i)) {
                for (const auto &e : t.files) {
                    lost.push_back({e.path, "part of its data is damaged"});
                }
            }
            frame(f, t.facts, split ? std::optional{t.files[0].crc} : std::nullopt, nowhere);
        }
    }

  private:
    static bool same_file(const Entry &a, const Entry &b) {
        return a.path == b.path && a.size == b.size && a.modified == b.modified;
    }
    // tables[i] directly behind the table of the piece before.
    static bool continues(const std::vector<Table *> &tables, std::size_t i) {
        if (i == 0) {
            return false;
        }
        const auto &t = tables[i]->table, &p = tables[i - 1]->table;
        return p.number + 1 == t.number && p.files.size() == t.files.size() &&
               p.files[0].frame + 1 == t.files[0].frame && same_file(p.files[0], t.files[0]);
    }
    // Whether file j of tables[i], a first piece, has all the others behind it.
    static bool all_pieces(const std::vector<Table *> &tables, std::size_t i, std::size_t j) {
        const auto &e = tables[i]->table.files[j];
        if (e.frames > tables.size() - i) {
            return false;
        }
        for (std::uint32_t k = 1; k < e.frames; ++k) {
            const auto &t = tables[i + k]->table;
            if (!continues(tables, i + k) || t.files[0].frame != k || !same_file(t.files[j], e)) {
                return false;
            }
        }
        return true;
    }

    std::uint32_t begin(const Recipe &recipe) {
        Generation g;
        g.recipe = recipe;
        m.generations.push_back(std::move(g));
        return static_cast<std::uint32_t>(m.generations.size() - 1);
    }
    void frame(Frame f, const FrameFacts &facts, std::optional<std::uint32_t> crc,
               std::uint64_t nowhere) {
        if (f.raw > max_raw_) {
            f.offset = nowhere;
        }
        m.frames.push_back(f);
        m.facts.push_back(facts);
        piece_crc.push_back(crc);
    }

    std::uint64_t max_raw_;
};

// Case folded, with '/' before everything else: sorted, a directory is right before its contents.
std::u32string folded(std::string_view path) {
    std::u32string out;
    if (const auto text = internal::unicode::decode_utf8(path)) {
        for (const auto c : *text) {
            out.push_back(c == U'/' ? U'\0' : internal::unicode::simple_fold(c));
        }
    }
    return out;
}
bool below(std::u32string_view path, std::u32string_view directory) {
    return path.size() > directory.size() && path.starts_with(directory) &&
           path[directory.size()] == U'\0';
}

// Leaves the good entries whose paths can stand side by side. Of two that cannot, neither stays.
void choose_entries(Index &m, const std::vector<char> &good, std::vector<LostFile> &lost) {
    struct Item {
        std::u32string key;
        std::size_t entry = 0;
    };
    std::vector<Item> items;
    std::vector<const char *> why(m.entries.size(), nullptr);
    std::set<std::string_view> valid;
    for (std::size_t i = 0; i < m.entries.size(); ++i) {
        const auto &path = m.entries[i].path;
        if (!valid.contains(path) && !validate_archive_path(path)) {
            why[i] = "its path is not allowed";
            continue;
        }
        valid.insert(path);
        items.push_back({folded(path), i});
    }
    std::ranges::sort(items, [](const Item &a, const Item &b) {
        return std::tie(a.key, a.entry) < std::tie(b.key, b.entry);
    });
    constexpr const char *versions = "the archive holds different versions of it";
    constexpr const char *clash = "its path clashes with another one";
    std::vector<std::size_t> kept; // positions in items
    std::u32string blocked;        // a file left out for a clash: so is all below it
    std::vector<char> copy(m.entries.size(), 0);
    for (std::size_t first = 0; first < items.size();) {
        auto end = first + 1;
        while (end < items.size() && items[end].key == items[first].key) {
            ++end;
        }
        const auto drop = [&](const char *reason) {
            for (auto i = first; i < end; ++i) {
                why[items[i].entry] = reason;
            }
        };
        const auto &a = m.entries[items[first].entry];
        // The same file from two records is one file; the copy that checks is taken.
        auto best = first;
        bool alike = true;
        for (auto i = first; i < end; ++i) {
            const auto &b = m.entries[items[i].entry];
            // A split file's CRC32C is only known once it is decoded.
            const bool both = good[items[first].entry] != 0 && good[items[i].entry] != 0;
            alike = alike && a.path == b.path && a.size == b.size && a.modified == b.modified &&
                    (a.crc == b.crc || (!both && a.frames > 1));
            if (good[items[best].entry] == 0 && good[items[i].entry] != 0) {
                best = i;
            }
        }
        const auto &key = items[first].key;
        if (!blocked.empty() && below(key, blocked)) {
            drop(clash);
        } else if (!alike) {
            drop(versions);
            blocked = key;
        } else if (!kept.empty() && below(key, items[kept.back()].key)) {
            blocked = items[kept.back()].key; // a file used as a directory
            why[items[kept.back()].entry] = clash;
            kept.pop_back();
            drop(clash);
        } else {
            // Directories they share must be spelled alike.
            bool spelled = true;
            if (!kept.empty()) {
                const auto &other = items[kept.back()];
                const auto differ = std::ranges::mismatch(key, other.key);
                const auto same = std::u32string_view{key}.substr(
                    0, static_cast<std::size_t>(differ.in1 - key.begin()));
                const auto depth = std::ranges::count(same, U'\0');
                const std::string_view x = a.path, y = m.entries[other.entry].path;
                std::size_t p = 0;
                for (std::ptrdiff_t d = 0; d < depth; ++d) {
                    p = x.find('/', p) + 1;
                }
                spelled = x.substr(0, p) == y.substr(0, p);
            }
            if (!spelled) {
                drop(clash);
            } else {
                for (auto i = first; i < end; ++i) {
                    copy[items[i].entry] = i == best ? 0 : 1;
                }
                kept.push_back(best);
            }
        }
        first = end;
    }
    std::vector<Entry> entries;
    for (std::size_t i = 0; i < m.entries.size(); ++i) {
        auto &e = m.entries[i];
        if (copy[i] != 0) {
            continue;
        }
        if (why[i] == nullptr && good[i] == 0) {
            why[i] = "its data is damaged";
        }
        if (why[i] != nullptr) {
            lost.push_back({std::move(e.path), why[i]});
        } else {
            entries.push_back(std::move(e));
        }
    }
    m.entries = std::move(entries);
}

// The recorded empty directories that still make sense beside the files.
void choose_directories(Index &m, std::vector<std::string> found) {
    std::vector<std::string_view> files;
    std::set<std::u32string> keys;
    for (const auto &e : m.entries) {
        files.emplace_back(e.path);
        keys.insert(folded(e.path));
    }
    std::erase_if(found, [&](const std::string &d) {
        if (!validate_archive_path(d)) {
            return true;
        }
        auto key = folded(d);
        const auto at = keys.lower_bound(key);
        if (at != keys.end() && (*at == key || below(*at, key))) {
            return true; // a file, or not empty
        }
        for (auto slash = key.rfind(U'\0'); slash != std::u32string::npos;
             slash = key.rfind(U'\0')) {
            key.resize(slash);
            if (keys.contains(key)) {
                return true; // below a file
            }
        }
        return false;
    });
    std::ranges::sort(found);
    found.erase(std::ranges::unique(found).begin(), found.end());
    const std::set<std::string_view> all{found.begin(), found.end()};
    std::vector<std::string> empty;
    for (const auto &d : found) {
        const auto under = d + "/";
        const auto it = all.lower_bound(under);
        if (it == all.end() || !it->starts_with(under)) {
            empty.push_back(d);
        }
    }
    m.directories = std::move(empty);
    if (!check_paths(m)) {
        m.directories.clear(); // two that differ in case only: rather none than a guess
    }
}

std::uint64_t unexplained(std::vector<Range> ranges, std::uint64_t size) {
    std::ranges::sort(ranges);
    std::uint64_t at = 0, sum = 0;
    for (const auto &[from, to] : ranges) {
        if (from > at) {
            sum += from - at;
        }
        at = std::max(at, to);
    }
    return sum + (size > at ? size - at : 0);
}

// ADR-0035 §7.2: history-aware salvage replay.
// Generation numbers are taken ONLY from SARCAUX2, matched SARCFTB2, or a later SARCAUX2's
// before[] table; undetermined SARCIDX2 records are excluded and reported. SARCFTB2-only
// generations still replay their intact stored files. Damaged latest versions are NEVER silently
// replaced with older versions (reported as lost with --salvage --at <g_old>). Every file from
// before a missing middle-generation index that was not rewritten/referenced after the gap is
// individually marked in `possibly_stale`.
std::expected<SalvagePlan, Error>
plan_history_salvage(ArchiveFile &archive, Records &found, std::vector<Lone> &additions,
                     const std::vector<char> &foreign,
                     const std::vector<std::optional<std::uint32_t>> &ftb_matched_gen,
                     std::uint64_t max_raw, std::optional<std::uint32_t> at_generation,
                     const std::stop_token &stop) {
    const auto nowhere = archive.size;
    // Parse every intact SARCAUX2 record for authoritative generation numbers & before[] maps.
    SalvageBudget aux_budget;
    std::map<std::pair<std::uint64_t, std::uint32_t>, std::optional<std::uint32_t>>
        aux_gen_by_index; // {index_offset, index_bytes} -> unique gen (nullopt if conflict)
    std::set<std::pair<std::uint64_t, std::uint32_t>> aux_gen_conflict;
    std::map<std::pair<std::uint64_t, std::uint32_t>, std::uint32_t> aux_gen_by_place;
    std::map<std::uint32_t, std::uint64_t> max_aux_off_by_gen;
    std::optional<std::uint32_t> max_aux_gen;
    const auto record_aux_gen = [&](std::uint64_t idx_off, std::uint32_t idx_len, std::uint32_t g) {
        const std::pair<std::uint64_t, std::uint32_t> key{idx_off, idx_len};
        if (aux_gen_conflict.contains(key)) {
            return;
        }
        const auto it = aux_gen_by_index.find(key);
        if (it == aux_gen_by_index.end()) {
            aux_gen_by_index.emplace(key, g);
        } else if (it->second != g) {
            aux_gen_conflict.insert(key);
            it->second.reset();
        }
    };
    for (const auto &sa : found.aux_records) {
        const auto info = read_lone_aux_info(sa.bytes, sa.offset, aux_budget);
        if (!info) {
            continue;
        }
        aux_gen_by_place.emplace(std::pair{sa.offset, static_cast<std::uint32_t>(sa.bytes.size())},
                                 info->number);
        auto &prev_off = max_aux_off_by_gen[info->number];
        prev_off = std::max(prev_off, sa.offset);
        if (!max_aux_gen || info->number > *max_aux_gen) {
            max_aux_gen = info->number;
        }
        record_aux_gen(info->index_offset, info->index_bytes, info->number);
        for (std::uint32_t slot = 0; slot < info->before_indexes.size(); ++slot) {
            record_aux_gen(info->before_indexes[slot].first, info->before_indexes[slot].second,
                           slot);
        }
    }

    // Determine authoritative generation ID for each non-foreign Lone addition.
    SalvagePlan out;
    out.history = true;
    std::map<std::uint32_t, std::vector<std::size_t>> lones_by_gen;
    std::optional<std::uint32_t> max_known_gen = max_aux_gen;

    for (std::size_t i = 0; i < additions.size(); ++i) {
        if (foreign[i] != 0) {
            continue;
        }
        const auto &lone = additions[i];
        std::optional<std::uint32_t> gen;
        bool conflict = false;
        const auto merge_gen = [&](std::optional<std::uint32_t> cand) {
            if (!cand) {
                return;
            }
            if (!gen) {
                gen = *cand;
            } else if (*gen != *cand) {
                conflict = true;
            }
        };
        const std::pair<std::uint64_t, std::uint32_t> key{
            lone.offset, static_cast<std::uint32_t>(lone.index.size())};
        if (aux_gen_conflict.contains(key)) {
            conflict = true;
        } else if (const auto it = aux_gen_by_index.find(key); it != aux_gen_by_index.end()) {
            merge_gen(it->second);
        }
        merge_gen(ftb_matched_gen[i]);

        if (!gen || conflict) {
            out.undetermined_records.push_back("SARCIDX2 at offset " + std::to_string(lone.offset) +
                                               " (" + std::to_string(lone.index.size()) +
                                               " bytes): generation number cannot be "
                                               "determined");
            continue;
        }
        lones_by_gen[*gen].push_back(i);
        if (!max_known_gen || *gen > *max_known_gen) {
            max_known_gen = *gen;
        }
    }

    // Group remaining unused SARCFTB2 tables by generation & recipe seed.
    std::map<std::uint32_t, std::map<std::uint32_t, std::map<std::uint32_t, Table *>>> ftb_by_gen;
    for (auto &t : found.tables) {
        if (!t.used) {
            ftb_by_gen[t.table.generation][encode_seed(t.table.recipe)].emplace(t.table.number, &t);
            if (!max_known_gen || t.table.generation > *max_known_gen) {
                max_known_gen = t.table.generation;
            }
        }
    }

    if (!max_known_gen) {
        return std::unexpected(
            malformed("no history snapshot with a determinable generation number was found"));
    }
    const std::uint32_t target_gen = at_generation.value_or(*max_known_gen);
    if (target_gen > *max_known_gen) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "snapshot generation " + std::to_string(target_gen) +
                                         " was not found (highest recoverable snapshot is " +
                                         std::to_string(*max_known_gen) + ")"});
    }
    out.snapshot_generation = target_gen;

    // Gather all stored frames & entries for generations 0..target_gen and check them once.
    Gathering all{max_raw};
    struct GenSourceData {
        bool has_index = false;
        std::size_t lone_idx = 0; // when has_index && !index_conflict
        bool index_conflict = false;
        std::vector<std::size_t> stored_entry_indices; // indices into all.m.entries
        std::vector<std::size_t> ftb_entry_indices;    // from SARCFTB2-only tables
    };
    std::vector<GenSourceData> gen_data(target_gen + 1);

    for (std::uint32_t g = 0; g <= target_gen; ++g) {
        if (const auto it = lones_by_gen.find(g); it != lones_by_gen.end()) {
            if (it->second.size() > 1) {
                // Conflicting SARCIDX2 records claiming the same generation: treat as missing
                // index.
                gen_data[g].index_conflict = true;
                for (const auto idx : it->second) {
                    out.undetermined_records.push_back("conflicting SARCIDX2 at offset " +
                                                       std::to_string(additions[idx].offset) +
                                                       " claiming snapshot " + std::to_string(g));
                }
            } else {
                const auto idx = it->second[0];
                gen_data[g].has_index = true;
                gen_data[g].lone_idx = idx;
                const auto before_n = all.m.entries.size();
                all.add(additions[idx], nowhere);
                for (std::size_t e = before_n; e < all.m.entries.size(); ++e) {
                    gen_data[g].stored_entry_indices.push_back(e);
                }
            }
        }
        if (const auto fit = ftb_by_gen.find(g); fit != ftb_by_gen.end()) {
            for (const auto &[seed, numbered] : fit->second) {
                std::vector<Table *> tables;
                for (const auto &[number, t] : numbered) {
                    tables.push_back(t);
                }
                const auto before_n = all.m.entries.size();
                all.add(tables, nowhere);
                for (std::size_t e = before_n; e < all.m.entries.size(); ++e) {
                    gen_data[g].ftb_entry_indices.push_back(e);
                }
            }
        }
    }
    if (all.m.entries.size() > max_archive_files) {
        return std::unexpected(Error{ErrorCode::resource_limit, "too many files"});
    }

    archive.index = std::move(all.m);
    const auto good = check_entries_alone(archive, all.piece_crc, stop);
    if (!good) {
        return std::unexpected(good.error());
    }

    // Replay history 0..target_gen without silent downgrade and with ADR-0035 §7.2 #5
    // conflict resolution:
    // - Same-generation path clashes drop both conflicting entries;
    // - Cross-generation path clashes (file<->dir in either direction, case-only rename, or
    //   shared ancestor spelling difference) keep the later generation and report the earlier
    //   one in `out.lost` with its `--salvage --at <gen>`. A damaged later entry still
    //   supersedes an earlier clashing entry (never silently replaced with the earlier one).
    struct LiveState {
        std::uint32_t gen_put = 0; // last snapshot that put/updated this path
        bool is_good = false;
        Entry entry; // valid when is_good == true
        std::string bad_reason;
        std::optional<std::uint32_t>
            best_good_older; // latest snapshot < gen_put where path was intact
    };
    struct OrderedLive {
        std::string key;
        std::string path;
    };
    struct OrderedLiveLess {
        using is_transparent = void;
        bool operator()(const OrderedLive &a, const OrderedLive &b) const noexcept {
            return archive_path_less(a.key, b.key);
        }
        bool operator()(const OrderedLive &a, std::string_view key) const noexcept {
            return archive_path_less(a.key, key);
        }
        bool operator()(std::string_view key, const OrderedLive &b) const noexcept {
            return archive_path_less(key, b.key);
        }
    };
    struct GenPut {
        std::string path;
        std::string key;
        bool valid_path = false;
        bool is_good = false;
        Entry entry;
        std::string bad_reason;
        bool same_gen_clash = false;
    };

    const auto prefix_components = [](std::string_view p, std::size_t count) -> std::string_view {
        std::size_t slashes = 0;
        for (std::size_t i = 0; i < p.size(); ++i) {
            if (p[i] == '/' && ++slashes == count) {
                return p.substr(0, i);
            }
        }
        return p;
    };

    std::map<std::string, LiveState> live;
    std::set<OrderedLive, OrderedLiveLess> ordered_live;
    std::set<std::string> live_dirs;
    std::set<std::uint32_t> index_gaps;
    std::map<std::string, std::string> deferred_lost; // path -> reason (superseded/clash/invalid)

    const auto clear_ancestor_dirs = [&](std::string_view p) {
        for (std::size_t slash = p.rfind('/'); slash != std::string_view::npos;
             slash = slash == 0 ? std::string_view::npos : p.rfind('/', slash - 1)) {
            if (live_dirs.erase(std::string{p.substr(0, slash)}) > 0) {
                return;
            }
        }
    };

    const auto good_gen_of = [](const LiveState &st) -> std::optional<std::uint32_t> {
        return st.is_good ? std::optional{st.gen_put} : st.best_good_older;
    };

    const auto prev_good_gen_of = [&](const std::string &path) -> std::optional<std::uint32_t> {
        const auto it = live.find(path);
        if (it == live.end()) {
            return std::nullopt;
        }
        return good_gen_of(it->second);
    };

    const auto format_at_hint = [](std::optional<std::uint32_t> g_old) -> std::string {
        if (!g_old) {
            return {};
        }
        return "; intact older version in snapshot " + std::to_string(*g_old) +
               " (use --salvage --at " + std::to_string(*g_old) + ")";
    };

    const auto evict_ordered = [&](std::set<OrderedLive, OrderedLiveLess>::iterator it,
                                   const std::string &later_path, std::uint32_t later_gen) {
        const std::string old_path = it->path;
        ordered_live.erase(it);
        const auto lit = live.find(old_path);
        if (lit == live.end()) {
            return;
        }
        std::string reason = "path clashes with \"" + later_path + "\" in snapshot " +
                             std::to_string(later_gen) + format_at_hint(good_gen_of(lit->second));
        deferred_lost.insert_or_assign(old_path, std::move(reason));
        live.erase(lit);
    };

    const auto evict_cross_gen_clashes = [&](const std::string &key, const std::string &path,
                                             std::uint32_t g) {
        // 1. Exact folded key match with a different spelling (case-only rename).
        if (auto it = ordered_live.find(std::string_view{key});
            it != ordered_live.end() && it->path != path) {
            evict_ordered(it, path, g);
        }
        // 2. Earlier entries strictly below `key/` (earlier directory became file `path`).
        const std::string below_prefix = key + "/";
        for (auto it = ordered_live.lower_bound(std::string_view{below_prefix});
             it != ordered_live.end() && internal::is_strict_ancestor_key(key, it->key);) {
            auto cur = it++;
            evict_ordered(cur, path, g);
        }
        // 3 & 4. Earlier file at a strict ancestor of `key` (`node` -> `node/in.txt`), or
        // earlier entries under a shared folded ancestor directory with a different spelling.
        std::size_t comp = 0;
        for (std::size_t slash = key.find('/'); slash != std::string::npos;
             slash = key.find('/', slash + 1)) {
            ++comp;
            const std::string_view anc_k = std::string_view{key}.substr(0, slash);
            if (auto it = ordered_live.find(anc_k); it != ordered_live.end()) {
                evict_ordered(it, path, g);
            }
            const std::string_view anc_orig = prefix_components(path, comp);
            const std::string anc_slash = std::string{anc_k} + "/";
            auto it = ordered_live.lower_bound(std::string_view{anc_slash});
            if (it != ordered_live.end() && internal::is_strict_ancestor_key(anc_k, it->key) &&
                prefix_components(it->path, comp) != anc_orig) {
                while (it != ordered_live.end() &&
                       internal::is_strict_ancestor_key(anc_k, it->key)) {
                    auto cur = it++;
                    evict_ordered(cur, path, g);
                }
            }
        }
    };

    const auto apply_gen_puts = [&](std::uint32_t g, std::vector<GenPut> &puts) {
        std::vector<std::size_t> valid_idx;
        valid_idx.reserve(puts.size());
        for (std::size_t i = 0; i < puts.size(); ++i) {
            auto k = internal::folded_archive_path_key(puts[i].path);
            if (!k) {
                deferred_lost.insert_or_assign(puts[i].path, "its path is not allowed");
                continue;
            }
            puts[i].key = std::move(*k);
            puts[i].valid_path = true;
            valid_idx.push_back(i);
        }
        std::ranges::sort(valid_idx, [&](std::size_t a, std::size_t b) {
            if (puts[a].key != puts[b].key) {
                return archive_path_less(puts[a].key, puts[b].key);
            }
            return a < b;
        });

        // Mark same-generation clashes (ADR-0035 §7.2 #5: drop both within one generation).
        const auto mark_range = [&](std::size_t pos, std::string_view clash_prefix) {
            const auto matches = [&](const std::string &k) {
                return k == clash_prefix || internal::is_strict_ancestor_key(clash_prefix, k);
            };
            puts[valid_idx[pos]].same_gen_clash = true;
            for (std::size_t b = pos; b-- > 0 && matches(puts[valid_idx[b]].key);) {
                puts[valid_idx[b]].same_gen_clash = true;
            }
            for (std::size_t f = pos + 1; f < valid_idx.size() && matches(puts[valid_idx[f]].key);
                 ++f) {
                puts[valid_idx[f]].same_gen_clash = true;
            }
        };
        for (std::size_t i = 1; i < valid_idx.size(); ++i) {
            const auto &a = puts[valid_idx[i - 1]];
            const auto &b = puts[valid_idx[i]];
            const internal::OrderedPath oa{a.key, a.path, false};
            const internal::OrderedPath ob{b.key, b.path, false};
            if (internal::check_adjacent_paths(oa, ob)) {
                continue;
            }
            if (a.key == b.key || internal::is_strict_ancestor_key(a.key, b.key)) {
                mark_range(i - 1, a.key);
            } else {
                // Differing original spelling of a shared folded directory prefix.
                std::size_t comp = 1;
                std::string_view clash_prefix = prefix_components(a.key, 1);
                for (std::size_t slash = a.key.find('/'); slash != std::string::npos;
                     slash = a.key.find('/', slash + 1), ++comp) {
                    if (prefix_components(a.path, comp) != prefix_components(b.path, comp)) {
                        clash_prefix = std::string_view{a.key}.substr(0, slash);
                        break;
                    }
                }
                mark_range(i - 1, clash_prefix);
            }
        }

        // Apply every valid put in generation `g`: first evict earlier-generation clashing paths,
        // then insert non-clashing puts into `live` / `ordered_live` (or report same-gen clashes).
        for (const auto idx : valid_idx) {
            auto &put = puts[idx];
            clear_ancestor_dirs(put.path);
            evict_cross_gen_clashes(put.key, put.path, g);
            const auto older = prev_good_gen_of(put.path);
            if (put.same_gen_clash) {
                if (auto oit = ordered_live.find(std::string_view{put.key});
                    oit != ordered_live.end() && oit->path == put.path) {
                    ordered_live.erase(oit);
                }
                live.erase(put.path);
                deferred_lost.insert_or_assign(put.path,
                                               "its path clashes with another one in snapshot " +
                                                   std::to_string(g) + format_at_hint(older));
                continue;
            }
            LiveState st;
            st.gen_put = g;
            st.best_good_older = older;
            st.is_good = put.is_good;
            if (st.is_good) {
                st.entry = std::move(put.entry);
            } else {
                st.bad_reason = std::move(put.bad_reason);
            }
            ordered_live.emplace(OrderedLive{std::move(put.key), put.path});
            live.insert_or_assign(put.path, std::move(st));
        }
    };

    for (std::uint32_t g = 0; g <= target_gen; ++g) {
        const auto &gd = gen_data[g];
        if (!gd.has_index) {
            index_gaps.insert(g);
            // SARCFTB2-only stored files in this generation STILL participate in replay!
            std::map<std::string, std::vector<std::size_t>> ftb_by_path;
            for (const auto ei : gd.ftb_entry_indices) {
                ftb_by_path[archive.index.entries[ei].path].push_back(ei);
            }
            std::vector<GenPut> puts;
            puts.reserve(ftb_by_path.size());
            for (const auto &[path, indices] : ftb_by_path) {
                std::optional<std::size_t> best_ei;
                bool clash = false;
                for (const auto ei : indices) {
                    const auto &e = archive.index.entries[ei];
                    if (best_ei) {
                        const auto &b = archive.index.entries[*best_ei];
                        if (e.size != b.size || e.modified != b.modified ||
                            ((*good)[ei] && (*good)[*best_ei] && e.crc != b.crc)) {
                            clash = true;
                        }
                    }
                    if (!best_ei || ((*good)[*best_ei] == 0 && (*good)[ei] != 0)) {
                        best_ei = ei;
                    }
                }
                GenPut put;
                put.path = path;
                if (clash) {
                    put.is_good = false;
                    put.bad_reason = "conflicting versions in snapshot " + std::to_string(g);
                } else if (best_ei && (*good)[*best_ei] != 0) {
                    put.is_good = true;
                    put.entry = archive.index.entries[*best_ei];
                } else {
                    put.is_good = false;
                    put.bad_reason = "its data in snapshot " + std::to_string(g) + " is damaged";
                }
                puts.push_back(std::move(put));
            }
            apply_gen_puts(g, puts);
            continue;
        }

        const auto &add = additions[gd.lone_idx].content.additions[0];
        for (const auto &p : add.deleted_files) {
            if (live.erase(p) > 0) {
                if (const auto k = internal::folded_archive_path_key(p)) {
                    if (const auto oit = ordered_live.find(std::string_view{*k});
                        oit != ordered_live.end() && oit->path == p) {
                        ordered_live.erase(oit);
                    }
                }
            }
        }
        for (const auto &d : add.deleted_dirs) {
            live_dirs.erase(d);
        }

        std::vector<GenPut> puts;
        puts.reserve(gd.stored_entry_indices.size() + add.refs.size());
        // Stored files F_g.
        for (const auto ei : gd.stored_entry_indices) {
            const auto &e = archive.index.entries[ei];
            GenPut put;
            put.path = e.path;
            if ((*good)[ei] != 0) {
                put.is_good = true;
                put.entry = e;
            } else {
                put.is_good = false;
                put.bad_reason = "its data in snapshot " + std::to_string(g) + " is damaged";
            }
            puts.push_back(std::move(put));
        }
        // Cross-generation references R_g.
        for (const auto &r : add.refs) {
            GenPut put;
            put.path = r.path;
            if (r.target_gen >= g) {
                put.is_good = false;
                put.bad_reason =
                    "invalid cross-generation reference in snapshot " + std::to_string(g);
            } else if (!gen_data[r.target_gen].has_index) {
                // ADR-0035 §7.2 #1: missing target SARCIDX2 -> never guess, report unrecoverable!
                put.is_good = false;
                put.bad_reason = "referenced snapshot " + std::to_string(r.target_gen) +
                                 " index is missing; cannot resolve reference";
            } else if (r.target_entry >= gen_data[r.target_gen].stored_entry_indices.size()) {
                put.is_good = false;
                put.bad_reason = "reference target entry out of range in snapshot " +
                                 std::to_string(r.target_gen);
            } else {
                const auto tei = gen_data[r.target_gen].stored_entry_indices[r.target_entry];
                const auto &te = archive.index.entries[tei];
                if (te.size != r.size || te.crc != r.crc) {
                    put.is_good = false;
                    put.bad_reason = "reference size or checksum disagrees with snapshot " +
                                     std::to_string(r.target_gen);
                } else if ((*good)[tei] == 0) {
                    put.is_good = false;
                    put.bad_reason = "referenced data in snapshot " + std::to_string(r.target_gen) +
                                     " is damaged";
                } else {
                    put.is_good = true;
                    put.entry = te;
                    put.entry.path = r.path;
                    put.entry.modified = r.modified;
                }
            }
            puts.push_back(std::move(put));
        }
        apply_gen_puts(g, puts);

        // Added empty directories D_g.
        for (const auto &d : add.directories) {
            clear_ancestor_dirs(d);
            live_dirs.insert(d);
        }
    }

    // Assemble final entries, lost files (with --salvage --at <g_old> hints!), and per-file
    // possibly_stale warnings (ONLY for files actually written).
    std::vector<Entry> final_entries;
    out.lost = std::move(all.lost);
    for (auto &[path, st] : live) {
        if (!st.is_good) {
            out.lost.push_back(LostFile{path, st.bad_reason + format_at_hint(st.best_good_older)});
            continue;
        }
        // Check if any missing-index gap lies strictly AFTER st.gen_put (and <= target_gen).
        if (const auto gap_it = index_gaps.upper_bound(st.gen_put); gap_it != index_gaps.end()) {
            out.possibly_stale.push_back(LostFile{path, "may not be latest (snapshot " +
                                                            std::to_string(*gap_it) +
                                                            " index missing)"});
        }
        final_entries.push_back(std::move(st.entry));
    }
    for (auto &[path, reason] : deferred_lost) {
        if (!live.contains(path)) {
            out.lost.push_back(LostFile{path, std::move(reason)});
        }
    }

    archive.index.entries = std::move(final_entries);
    std::vector<std::string> dir_vec(live_dirs.begin(), live_dirs.end());
    choose_directories(archive.index, std::move(dir_vec));
    if (auto ok = check_paths(archive.index); !ok) {
        return std::unexpected(ok.error());
    }

    std::set<std::string_view> saved;
    for (const auto &e : archive.index.entries) {
        saved.insert(e.path);
    }
    std::erase_if(out.lost, [&](const LostFile &l) { return saved.contains(l.path); });
    std::erase_if(out.possibly_stale, [&](const LostFile &l) { return !saved.contains(l.path); });
    std::ranges::sort(out.lost, {}, &LostFile::path);
    const auto twice = std::ranges::unique(out.lost, {}, &LostFile::path);
    out.lost.erase(twice.begin(), twice.end());

    out.unexplained_bytes = unexplained(std::move(found.explained), archive.size);
    // Tail is verified ONLY when the archive ends with an intact footer whose pointed-to SARCAUX2
    // is itself intact and matches the highest known snapshot generation.
    bool end_aux_matches_max = false;
    if (found.end_footer) {
        const auto it =
            aux_gen_by_place.find({found.end_footer->aux_offset, found.end_footer->aux_bytes});
        if (it != aux_gen_by_place.end() && it->second == *max_known_gen) {
            end_aux_matches_max = true;
        }
    }
    out.tail_uncertain =
        !end_aux_matches_max || (archive.volumes && archive.volumes->holes().end_missing);
    if (found.end_footer && !end_aux_matches_max) {
        std::optional<std::uint64_t> max_gen_record_end;
        if (const auto ait = max_aux_off_by_gen.find(*max_known_gen);
            ait != max_aux_off_by_gen.end()) {
            max_gen_record_end = ait->second;
        } else if (const auto lit = lones_by_gen.find(*max_known_gen);
                   lit != lones_by_gen.end() && lit->second.size() == 1) {
            const auto &lone = additions[lit->second[0]];
            max_gen_record_end = lone.offset + lone.index.size();
        }
        if (max_gen_record_end && found.end_footer->aux_offset > *max_gen_record_end) {
            out.later_snapshot_unrecognized = true;
        }
    }
    return out;
}

std::expected<SalvagePlan, Error> plan(ArchiveFile &archive, const std::stop_token &stop,
                                       std::uint64_t max_raw,
                                       std::optional<std::uint32_t> at_generation) {
    auto found = walk(archive, stop);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (found->tables.empty() && found->additions.empty()) {
        return std::unexpected(malformed("no intact file list was found"));
    }
    SalvageBudget budget;
    std::vector<Lone> additions;
    for (auto &lone : found->additions) {
        auto content = read_lone_addition(lone.index, lone.offset, lone.aux, budget);
        lone.placed = content && !lone.aux.empty();
        if (!content && !lone.aux.empty()) {
            content = read_lone_addition(lone.index, lone.offset, {}, budget);
        }
        if (content) {
            lone.content = std::move(*content);
            additions.push_back(std::move(lone));
        }
    }
    const auto nowhere = archive.size; // reading there fails
    std::vector<std::optional<std::uint32_t>> ftb_matched_gen(additions.size());
    for (std::size_t i = 0; i < additions.size(); ++i) {
        auto &a = additions[i];
        if (a.placed) {
            found->explained.emplace_back(a.content.generations[0].record_offset, a.offset);
            const auto &there = a.content.additions[0];
            const auto end = there.aux_offset + there.aux_bytes;
            if (end < archive.size) { // recovery data and the footer
                found->explained.emplace_back(end, std::min(addition_end(there), archive.size));
            }
        } else {
            ftb_matched_gen[i] = place_backwards(a, found->tables, nowhere, found->explained);
        }
    }
    std::vector<char> foreign(additions.size(), 0);
    {
        Covers covers{archive};
        for (std::size_t i = 0; i < additions.size(); ++i) {
            foreign[i] = std::ranges::any_of(additions, [&](const Lone &a) {
                return a.offset > additions[i].offset && covers.in_frame(a, additions[i].offset);
            });
        }
        for (auto &t : found->tables) {
            t.used = t.used || std::ranges::any_of(additions, [&](const Lone &a) {
                         return a.offset > t.offset &&
                                (Covers::own_table(a, t) || covers.in_frame(a, t.offset));
                     });
        }
    }

    // Check whether this is a history archive (any non-foreign addition has content_flags==1 or
    // any intact footer has feature_history set).
    bool is_history = found->saw_history_footer;
    for (std::size_t i = 0; i < additions.size(); ++i) {
        if (foreign[i] == 0 && additions[i].content.history) {
            is_history = true;
            break;
        }
    }
    if (is_history) {
        return plan_history_salvage(archive, *found, additions, foreign, ftb_matched_gen, max_raw,
                                    at_generation, stop);
    }
    if (at_generation.has_value()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "--at applies only to history archives"});
    }

    Gathering all{max_raw};
    for (std::size_t i = 0; i < additions.size(); ++i) {
        if (foreign[i] == 0) {
            all.add(additions[i], nowhere);
        }
    }
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::map<std::uint32_t, Table *>> rest;
    for (auto &t : found->tables) {
        if (!t.used) {
            rest[{t.table.generation, encode_seed(t.table.recipe)}].emplace(t.table.number, &t);
        }
    }
    for (const auto &[key, numbered] : rest) {
        std::vector<Table *> tables;
        for (const auto &[number, t] : numbered) {
            tables.push_back(t);
        }
        all.add(tables, nowhere);
    }
    if (all.m.entries.size() > max_archive_files) {
        return std::unexpected(Error{ErrorCode::resource_limit, "too many files"});
    }
    archive.index = std::move(all.m);
    const auto good = check_entries_alone(archive, all.piece_crc, stop);
    if (!good) {
        return std::unexpected(good.error());
    }
    SalvagePlan out;
    out.lost = std::move(all.lost);
    choose_entries(archive.index, *good, out.lost);
    choose_directories(archive.index, std::move(all.directories));
    if (auto ok = check_paths(archive.index); !ok) {
        return std::unexpected(ok.error()); // never expected; extraction must not go on without it
    }
    std::set<std::string_view> saved;
    for (const auto &e : archive.index.entries) {
        saved.insert(e.path);
    }
    std::erase_if(out.lost, [&](const LostFile &l) { return saved.contains(l.path); });
    std::ranges::sort(out.lost, {}, &LostFile::path);
    const auto twice = std::ranges::unique(out.lost, {}, &LostFile::path);
    out.lost.erase(twice.begin(), twice.end());
    out.unexplained_bytes = unexplained(std::move(found->explained), archive.size);
    return out;
}
} // namespace

std::expected<SalvagePlan, Error> plan_salvage(ArchiveFile &archive, const std::stop_token &stop,
                                               std::uint64_t max_raw,
                                               std::optional<std::uint32_t> at_generation) {
    try {
        return plan(archive, stop, max_raw, at_generation);
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory salvaging"});
    }
}
} // namespace solid

std::expected<SalvageSummary, Error> salvage_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     const ExtractOptions &options,
                                                     std::stop_token stop) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(new_directory, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output directory"});
    }
    auto a = solid::open_without_index(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    if (a->size >= solid::header_bytes) { // a damaged header is no reason to stop, version 1 is
        const auto head = solid::reader_of(*a)(0, solid::header_bytes);
        if (head && solid::check_header(*head)) {
            return std::unexpected(Error{ErrorCode::unsupported_feature,
                                         "only archives of format version 2 can be salvaged"});
        }
    }
    solid::ProgressReporter progress{options.on_progress};
    progress.begin(ProgressPhase::preparing, 0);
    const auto encrypted = solid::was_encrypted(*a, stop);
    if (!encrypted) {
        return std::unexpected(encrypted.error());
    }
    std::optional<solid::Remains> remains;
    const auto unlock = [&]() -> std::expected<void, Error> {
        auto r = solid::open_remains(std::move(*a), options.password, stop);
        if (!r) {
            return std::unexpected(r.error());
        }
        remains = std::move(*r);
        *a = std::move(remains->plain);
        return {};
    };
    if (*encrypted == solid::Encrypted::yes) {
        if (auto r = unlock(); !r) {
            return std::unexpected(r.error());
        }
    }
    auto plan = solid::plan_salvage(*a, stop, solid::max_frame_raw, options.at_generation);
    if (!plan && *encrypted == solid::Encrypted::perhaps) { // nothing plain in it
        if (auto r = unlock(); !r) {
            return std::unexpected(r.error());
        }
        plan = solid::plan_salvage(*a, stop, solid::max_frame_raw, options.at_generation);
    }
    if (!plan) {
        return std::unexpected(plan.error());
    }
    progress.end();
    if (a->index.entries.empty() && a->index.directories.empty()) {
        std::string msg = "nothing in the archive could be salvaged";
        if (plan->history && !plan->lost.empty()) {
            msg += " for snapshot " + std::to_string(plan->snapshot_generation) + " (e.g. " +
                   plan->lost[0].path + ": " + plan->lost[0].reason + ")";
        }
        return std::unexpected(Error{ErrorCode::integrity_error, std::move(msg)});
    }
    auto picked = solid::pick(a->index, {});
    if (!picked) {
        return std::unexpected(picked.error());
    }
    std::ranges::fill(picked->frames, char{0}); // only the frames of what is saved
    for (const auto &e : a->index.entries) {
        std::fill_n(picked->frames.begin() + e.frame, e.frames, char{1});
    }
    std::uint64_t output = 0;
    for (const auto &e : a->index.entries) {
        output = e.size > std::numeric_limits<std::uint64_t>::max() - output
                     ? std::numeric_limits<std::uint64_t>::max()
                     : output + e.size;
    }
    if (options.max_output_bytes && output > *options.max_output_bytes) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "salvaging would write " + std::to_string(output) +
                                                 " bytes, more than the limit of " +
                                                 std::to_string(*options.max_output_bytes)});
    }
    if (options.on_plan) {
        options.on_plan(output, a->size);
    }
    if (stop.stop_requested()) {
        return std::unexpected(extraction::cancelled());
    }
    SalvageSummary s;
    s.encrypted = remains.has_value();
    if (const auto &volumes = remains ? remains->outer->volumes : a->volumes) {
        const auto &holes = volumes->holes();
        s.missing_volumes = holes.missing;
        s.unusable_volumes = holes.unusable;
        s.end_missing = holes.end_missing;
    }
    s.lost = std::move(plan->lost);
    s.unexplained_bytes = plan->unexplained_bytes;
    s.history = plan->history;
    s.snapshot_generation = plan->snapshot_generation;
    s.tail_uncertain = plan->tail_uncertain || s.end_missing;
    s.later_snapshot_unrecognized = plan->later_snapshot_unrecognized;
    s.possibly_stale = std::move(plan->possibly_stale);
    s.undetermined_records = std::move(plan->undetermined_records);
    if (remains && remains->lost_bytes > 0) {
        s.unexplained_bytes += std::min(
            remains->lost_bytes, std::numeric_limits<std::uint64_t>::max() - s.unexplained_bytes);
        s.tail_uncertain = true;
    }
    if (auto r = extraction::extract_picked(target, *a, *picked, options, s.extracted, progress,
                                            output, stop);
        !r) {
        return std::unexpected(r.error());
    }
    return s;
}
} // namespace seedarc::experimental
