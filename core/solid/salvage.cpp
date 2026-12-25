// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/salvage.hpp"

#include "codec/sha256.hpp"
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
struct Records {
    std::vector<Table> tables;
    std::vector<Lone> additions;
    std::vector<Range> explained;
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
            break;
        case RecordKind::additional:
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
void place_backwards(Lone &lone, std::vector<Table> &tables, std::uint64_t nowhere,
                     std::vector<Range> &explained) {
    auto &frames = lone.content.frames;
    std::map<std::uint32_t, Table *> by_number;
    for (auto &t : tables) {
        if (!t.used && t.offset < lone.offset && t.table.number < frames.size() &&
            t.table.facts == lone.content.facts[t.table.number] &&
            t.table.frame.raw == frames[t.table.number].raw) {
            by_number.insert_or_assign(t.table.number, &t); // the nearest
        }
    }
    std::optional<std::uint64_t> end = lone.offset;
    for (std::size_t i = frames.size(); i-- > 0;) {
        auto &f = frames[i];
        const auto it = by_number.find(static_cast<std::uint32_t>(i));
        if (it != by_number.end()) {
            f.offset = it->second->end;
            it->second->used = true;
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

std::expected<SalvagePlan, Error> plan(ArchiveFile &archive, const std::stop_token &stop,
                                       std::uint64_t max_raw) {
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
    for (auto &a : additions) {
        if (a.placed) {
            found->explained.emplace_back(a.content.generations[0].record_offset, a.offset);
            const auto &there = a.content.additions[0];
            const auto end = there.aux_offset + there.aux_bytes;
            if (end < archive.size) { // recovery data and the footer
                found->explained.emplace_back(end, std::min(addition_end(there), archive.size));
            }
        } else {
            place_backwards(a, found->tables, nowhere, found->explained);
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
                                               std::uint64_t max_raw) {
    try {
        return plan(archive, stop, max_raw);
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
    auto plan = solid::plan_salvage(*a, stop);
    if (!plan && *encrypted == solid::Encrypted::perhaps) { // nothing plain in it
        if (auto r = unlock(); !r) {
            return std::unexpected(r.error());
        }
        plan = solid::plan_salvage(*a, stop);
    }
    if (!plan) {
        return std::unexpected(plan.error());
    }
    progress.end();
    if (a->index.entries.empty() && a->index.directories.empty()) {
        return std::unexpected(
            Error{ErrorCode::integrity_error, "nothing in the archive could be salvaged"});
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
    if (remains && remains->lost_bytes > 0) {
        s.unexplained_bytes += std::min(
            remains->lost_bytes, std::numeric_limits<std::uint64_t>::max() - s.unexplained_bytes);
    }
    if (auto r = extraction::extract_picked(target, *a, *picked, options, s.extracted, progress,
                                            output, stop);
        !r) {
        return std::unexpected(r.error());
    }
    return s;
}
} // namespace seedarc::experimental
