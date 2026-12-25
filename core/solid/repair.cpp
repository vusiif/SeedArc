// SPDX-License-Identifier: GPL-3.0-or-later
// repair_archive and check_repair (ADR-0033 section 7): the damaged archive is only read; what is
// written is opened and decoded like any other archive before it gets its name.
#include "solid/repair.hpp"

#include "codec/reed_solomon.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/encryption.hpp"
#include "solid/pack.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace seedarc::experimental {
namespace solid {
namespace {
using Bytes = std::vector<std::byte>;
constexpr std::uint64_t piece = std::uint64_t{1} << 20;

Error beyond(std::string what) {
    return {ErrorCode::integrity_error,
            std::move(what) + "; extract --salvage saves the files that are still whole"};
}
Error cancelled() { return {ErrorCode::cancelled, "repairing cancelled"}; }

struct Candidate {
    std::uint64_t at = 0;
    std::uint32_t copies = 0;
    std::uint64_t content_bytes = 0;
};
std::optional<Candidate> candidate_at(std::span<const std::byte> bytes, std::uint64_t at) {
    const auto head = read_table_head(bytes, at);
    return head ? std::optional{Candidate{at, head->copies, head->content_bytes}} : std::nullopt;
}

// The tables an index that can still be read tells of.
std::vector<Candidate> tables_by_index(ArchiveFile &in) {
    std::vector<Candidate> out;
    const auto add = [&](const std::expected<RecoveryLayout, Error> &l) {
        for (std::uint32_t copy = 0; l && copy < l->copies; ++copy) {
            out.push_back({l->table_at(copy), l->copies, l->content_bytes()});
        }
    };
    if (is_encrypted(read_or_zeros(in, 0, header_bytes))) {
        const auto e = EncryptedArchive::open(reader_of(in), in.size);
        for (std::size_t g = 0; e && g < e->segments().size(); ++g) {
            if (e->segments()[g].recovery_bytes != 0) {
                add(e->segments()[g].layout());
            }
        }
        return out;
    }
    const auto index = read_index_v2(reader_of(in), in.size);
    for (std::size_t g = 0; index && g < index->additions.size(); ++g) {
        if (index->additions[g].recovery_bytes != 0) {
            add(layout_of(*index, g));
        }
    }
    return out;
}

// Every table head that checks, wherever it is.
std::expected<std::vector<Candidate>, Error> tables_by_search(ArchiveFile &in,
                                                              const std::stop_token &stop) {
    std::vector<Candidate> out;
    const auto gaps = in.volumes ? in.volumes->gaps() : in.holes;
    for (std::uint64_t base = 0; base < in.size; base += piece) {
        if (stop.stop_requested()) {
            return std::unexpected(cancelled());
        }
        base = past_gap(gaps, base, piece);
        const auto bytes =
            read_or_zeros(in, base, std::min(piece + table_head_bytes, in.size - base));
        const std::string_view text{reinterpret_cast<const char *>(bytes.data()), bytes.size()};
        for (auto p = text.find("SARCRCV2"); p != std::string_view::npos && p < piece;
             p = text.find("SARCRCV2", p + 1)) {
            if (const auto c = candidate_at(std::span{bytes}.subspan(p), base + p)) {
                out.push_back(*c);
            }
        }
    }
    return out;
}

struct Segment {
    RecoveryLayout l;
    Bytes content;
    [[nodiscard]] std::span<const std::byte> hash(std::uint64_t block) const {
        constexpr auto n = sizeof(BlockHash);
        return std::span{content}.subspan(content_head_bytes + static_cast<std::size_t>(block) * n,
                                          n);
    }
    [[nodiscard]] std::span<const std::byte> footer() const {
        return std::span{content}.subspan(content_head_bytes - footer_v2_bytes, footer_v2_bytes);
    }
};

// The content of the table `c`, each page from whichever copy has it whole.
std::optional<Segment> gather(ArchiveFile &in, const Candidate &c) {
    const auto page_at = [&](std::uint64_t table, std::uint64_t page) -> std::optional<Bytes> {
        const auto from = page * table_page_bytes;
        const auto n = std::min<std::uint64_t>(table_page_bytes, c.content_bytes - from);
        const auto at = table + table_head_bytes + from + page * 4;
        if (at + n + 4 > in.size) {
            return std::nullopt;
        }
        auto bytes = read_or_zeros(in, at, n + 4);
        Reader check{bytes, static_cast<std::size_t>(n)};
        const auto crc = *check.get(4);
        bytes.resize(static_cast<std::size_t>(n));
        return crc == crc32c(bytes) ? std::optional{std::move(bytes)} : std::nullopt;
    };
    if (c.content_bytes < content_head_bytes || c.content_bytes > in.size) {
        return std::nullopt; // so a table that lies allocates no more than the file is long
    }
    const auto first = page_at(c.at, 0);
    if (!first) {
        return std::nullopt;
    }
    const auto l = read_content_head(*first, c.copies);
    if (!l || l->content_bytes() != c.content_bytes) {
        return std::nullopt;
    }
    bool own = false;
    for (std::uint32_t copy = 0; copy < l->copies; ++copy) {
        own = own || l->table_at(copy) == c.at;
    }
    // More cannot be repaired than there is parity, and blocks are only as large as so much data
    // needs: a table that lies costs no more than a real one.
    const auto parity = l->parity_blocks() * l->block;
    const auto end = l->footer_at() + footer_v2_bytes;
    if (!own || (end > in.size && end - in.size > parity + 2 * l->copies * l->table_bytes()) ||
        !l->plausible_block()) {
        return std::nullopt;
    }
    Segment s{*l, {}};
    s.content.reserve(static_cast<std::size_t>(c.content_bytes));
    for (std::uint64_t page = 0; page * table_page_bytes < c.content_bytes; ++page) {
        std::optional<Bytes> bytes;
        for (std::uint32_t copy = 0; copy < l->copies && !bytes; ++copy) {
            bytes = page_at(l->table_at(copy), page);
        }
        if (!bytes) {
            return std::nullopt;
        }
        s.content.insert(s.content.end(), bytes->begin(), bytes->end());
    }
    // Page 0 of another copy could say something else.
    return read_content_head(s.content, c.copies) == l ? std::optional{std::move(s)} : std::nullopt;
}

// From the end backwards: what lies in the bytes a table protects cannot be another table of the
// same archive (it could be one in a stored file).
std::vector<Segment> segments(ArchiveFile &in, std::vector<Candidate> candidates) {
    std::ranges::sort(candidates, {}, &Candidate::at);
    std::vector<Segment> out;
    for (auto c = candidates.rbegin(); c != candidates.rend(); ++c) {
        if (out.empty() || c->at < out.back().l.start) {
            if (auto s = gather(in, *c);
                s && (out.empty() || s->l.footer_at() + footer_v2_bytes <= out.back().l.start)) {
                out.push_back(std::move(*s));
            }
        }
    }
    std::ranges::reverse(out);
    return out;
}

// One flag per block: 1 when it is not as its hash says.
std::expected<std::vector<char>, Error> bad_blocks(ArchiveFile &in, const Segment &s,
                                                   const std::stop_token &stop) {
    const auto &l = s.l;
    std::vector<char> bad(static_cast<std::size_t>(l.blocks()), 0);
    for (std::uint64_t i = 0; i < l.blocks();) {
        if (stop.stop_requested()) {
            return std::unexpected(cancelled());
        }
        const auto at = l.block_at(i);
        std::uint64_t n = 1; // blocks that lie together
        while (i + n < l.blocks() && (n + 1) * l.block <= piece &&
               l.block_at(i + n) == at + n * l.block) {
            ++n;
        }
        const auto bytes = read_or_zeros(in, at, (n - 1) * l.block + l.bytes_of(i + n - 1));
        for (std::uint64_t k = 0; k < n; ++k, ++i) {
            const auto one =
                std::span{bytes}.subspan(static_cast<std::size_t>(k * l.block), l.bytes_of(i));
            const bool whole = bytes_there(in, at + k * l.block, one.size()) == one.size();
            bad[static_cast<std::size_t>(i)] =
                whole && std::ranges::equal(block_hash(one, l.block), s.hash(i)) ? 0 : 1;
        }
    }
    return bad;
}

struct Column {
    std::uint32_t x = 0;
    std::vector<std::uint16_t> lost;   // data slices
    std::vector<std::uint16_t> rows;   // parity to rebuild them from, as many
    std::vector<std::uint16_t> parity; // damaged itself
    Bytes rest;                        // per row, then per damaged parity: what is known of it
};
// The columns with something bad in them; fails when one has too much.
std::expected<std::vector<Column>, Error> damaged_columns(const RecoveryLayout &l,
                                                          std::span<const char> bad) {
    std::vector<Column> out;
    std::uint32_t hopeless = 0, worst = 0;
    for (std::uint32_t x = 0; x < l.rows; ++x) {
        Column c;
        c.x = x;
        for (std::uint32_t slice = 0; slice < l.k; ++slice) {
            const auto i = std::uint64_t{slice} * l.rows + x;
            if (i < l.data_blocks() && bad[static_cast<std::size_t>(i)] != 0) {
                c.lost.push_back(static_cast<std::uint16_t>(slice));
            }
        }
        for (std::uint32_t r = 0; r < l.m; ++r) {
            const auto i = l.data_blocks() + std::uint64_t{r} * l.rows + x;
            if (bad[static_cast<std::size_t>(i)] != 0) {
                c.parity.push_back(static_cast<std::uint16_t>(r));
            } else if (c.rows.size() < c.lost.size()) {
                c.rows.push_back(static_cast<std::uint16_t>(r));
            }
        }
        if (c.rows.size() < c.lost.size()) {
            ++hopeless;
            worst = std::max(worst, static_cast<std::uint32_t>(c.lost.size() + c.parity.size()));
        } else if (!c.lost.empty() || !c.parity.empty()) {
            out.push_back(std::move(c));
        }
    }
    if (hopeless != 0) {
        return std::unexpected(
            beyond("more is damaged or missing than the recovery data can repair: in " +
                   std::to_string(hopeless) + " of " + std::to_string(l.rows) +
                   " groups of blocks up to " + std::to_string(worst) + " are bad, and " +
                   std::to_string(l.m) + " can be"));
    }
    return out;
}

// Calls `done` with each rebuilt block and its number.
template <class Done>
std::expected<void, Error> rebuild(ArchiveFile &in, const Segment &s, std::vector<Column> columns,
                                   std::uint64_t memory, const std::stop_token &stop, Done done) {
    const auto &l = s.l;
    const std::size_t block = l.block;
    const auto width = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(memory / (std::uint64_t{l.m + 1} * block), 1, l.rows));
    const auto finish = [&](std::uint64_t i, std::span<const std::byte> bytes) {
        return std::ranges::equal(block_hash(bytes, l.block), s.hash(i))
                   ? done(i, bytes.first(l.bytes_of(i)))
                   : std::expected<void, Error>{
                         std::unexpected(beyond("a rebuilt block does not match its hash"))};
    };
    for (auto from = columns.begin(); from != columns.end();) {
        const auto first = from->x;
        auto to = from;
        for (; to != columns.end() && to->x - first < width; ++to) {
            to->rest.assign((to->rows.size() + to->parity.size()) * block, std::byte{0});
        }
        const auto n = std::prev(to)->x - first + 1;
        for (std::uint32_t slice = 0; slice < l.k; ++slice) {
            if (stop.stop_requested()) {
                return std::unexpected(cancelled());
            }
            const auto i = std::uint64_t{slice} * l.rows + first;
            if (i >= l.data_blocks()) {
                break;
            }
            const auto at = i * block;
            const auto run =
                read_or_zeros(in, l.start + at, std::min<std::uint64_t>(n * block, l.length - at));
            for (auto c = from; c != to; ++c) {
                const auto offset = (c->x - first) * block;
                if (offset >= run.size() ||
                    std::ranges::binary_search(c->lost, static_cast<std::uint16_t>(slice))) {
                    continue;
                }
                const auto data =
                    std::span{run}.subspan(offset, std::min(block, run.size() - offset));
                for (std::size_t r = 0; r < c->rows.size() + c->parity.size(); ++r) {
                    const auto row =
                        r < c->rows.size() ? c->rows[r] : c->parity[r - c->rows.size()];
                    codec::gf_add_scaled(std::span{c->rest}.subspan(r * block, data.size()), data,
                                         codec::cauchy(l.k, row, slice));
                }
            }
        }
        for (; from != to; ++from) {
            auto &c = *from;
            const auto parity_block = [&](std::uint16_t row) {
                return l.data_blocks() + std::uint64_t{row} * l.rows + c.x;
            };
            for (std::size_t r = 0; r < c.rows.size(); ++r) {
                const auto parity = read_or_zeros(in, l.block_at(parity_block(c.rows[r])), block);
                codec::gf_add_scaled(std::span{c.rest}.subspan(r * block, block), parity, 1);
            }
            const auto inverse = codec::cauchy_inverse(l.k, c.rows, c.lost);
            if (!inverse) {
                return std::unexpected(Error{ErrorCode::integrity_error, "repair out of step"});
            }
            Bytes made(block);
            for (std::size_t j = 0; j < c.lost.size(); ++j) {
                std::ranges::fill(made, std::byte{0});
                for (std::size_t r = 0; r < c.rows.size(); ++r) {
                    codec::gf_add_scaled(made, std::span{c.rest}.subspan(r * block, block),
                                         (*inverse)[j * c.rows.size() + r]);
                }
                if (auto r = finish(std::uint64_t{c.lost[j]} * l.rows + c.x, made); !r) {
                    return r;
                }
                for (std::size_t p = 0; p < c.parity.size(); ++p) {
                    codec::gf_add_scaled(
                        std::span{c.rest}.subspan((c.rows.size() + p) * block, block), made,
                        codec::cauchy(l.k, c.parity[p], c.lost[j]));
                }
            }
            for (std::size_t p = 0; p < c.parity.size(); ++p) {
                if (auto r = finish(parity_block(c.parity[p]),
                                    std::span{c.rest}.subspan((c.rows.size() + p) * block, block));
                    !r) {
                    return r;
                }
            }
            c.rest = {};
        }
    }
    return {};
}
} // namespace

std::expected<Mended, Error> Mended::make(ArchiveFile &in, const Scratch &scratch,
                                          const std::stop_token &stop, std::uint64_t memory) {
    if (check_header(read_or_zeros(in, 0, header_bytes))) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "an archive of format version 1 has no recovery data"});
    }
    auto found = segments(in, tables_by_index(in));
    if (found.empty()) {
        auto candidates = tables_by_search(in, stop);
        if (!candidates) {
            return std::unexpected(candidates.error());
        }
        const bool any = !candidates->empty();
        found = segments(in, std::move(*candidates));
        if (found.empty()) {
            return std::unexpected(
                any ? beyond("every copy of the recovery data's table is damaged")
                    : Error{ErrorCode::invalid_argument,
                            "no recovery data was found: this archive cannot be repaired; extract "
                            "--salvage saves the files that are still whole"});
        }
    }
    // What is to be rebuilt, so that the store knows how much it has to hold.
    std::vector<std::vector<Column>> columns;
    std::vector<std::pair<std::uint64_t, Bytes>> records; // tables and footers
    std::uint64_t total = 0;
    for (const auto &s : found) {
        const auto bad = bad_blocks(in, s, stop);
        if (!bad) {
            return std::unexpected(bad.error());
        }
        auto damaged = damaged_columns(s.l, *bad);
        if (!damaged) {
            return std::unexpected(damaged.error());
        }
        columns.push_back(std::move(*damaged));
        total += static_cast<std::uint64_t>(std::ranges::count(*bad, char{1})) * s.l.block;
        const auto expect = [&](std::uint64_t at, Bytes bytes) {
            if (bytes_there(in, at, bytes.size()) != bytes.size() ||
                read_or_zeros(in, at, bytes.size()) != bytes) {
                total += bytes.size();
                records.emplace_back(at, std::move(bytes));
            }
        };
        for (std::uint32_t copy = 0; copy < s.l.copies; ++copy) {
            expect(s.l.table_at(copy), table(s.l, copy, s.content));
        }
        expect(s.l.footer_at(), Bytes(s.footer().begin(), s.footer().end()));
    }
    const auto end = found.back().l.footer_at() + footer_v2_bytes;
    const bool only_count = total > memory && !scratch;
    auto store = Spill::make(only_count ? 0 : total, memory, scratch);
    if (!store) {
        return std::unexpected(store.error());
    }
    Mended out{in, std::move(*store)};
    out.damaged_ = total;
    if (only_count) {
        out.only_counted_ = true;
        out.size_ = std::max(end, in.size);
        return out;
    }
    const auto keep = [&](std::uint64_t at,
                          std::span<const std::byte> bytes) -> std::expected<void, Error> {
        out.patches_.push_back({at, bytes.size(), out.store_.size()});
        return out.store_.append(bytes);
    };
    for (const auto &[at, bytes] : records) {
        if (auto r = keep(at, bytes); !r) {
            return std::unexpected(r.error());
        }
    }
    for (std::size_t i = 0; i < found.size(); ++i) {
        const auto &l = found[i].l;
        if (auto r = rebuild(in, found[i], std::move(columns[i]), memory, stop,
                             [&](std::uint64_t block, std::span<const std::byte> bytes) {
                                 return keep(l.block_at(block), bytes);
                             });
            !r) {
            return std::unexpected(r.error());
        }
    }
    std::ranges::sort(out.patches_, {}, &Patch::at);
    // Behind the last recovery data there can be more additions without any. What is no addition
    // that can be read is left out: an unfinished append, or something else.
    out.size_ = std::max(end, in.size);
    if (in.size > end) {
        const ReadAt read = [&](std::uint64_t offset, std::uint64_t size) {
            return out.read(offset, size);
        };
        const auto head = out.read(0, header_bytes);
        if (!head) {
            return std::unexpected(head.error());
        }
        const bool whole = is_encrypted(*head) ? EncryptedArchive::open(read, in.size).has_value()
                                               : read_index_v2(read, in.size).has_value();
        if (!whole) {
            out.size_ = end;
            out.left_out_ = in.size - end;
        }
    }
    return out;
}

std::expected<std::vector<std::byte>, Error> Mended::read(std::uint64_t offset,
                                                          std::uint64_t size) {
    if (offset > size_ || size > size_ - offset) {
        return std::unexpected(malformed("range outside the archive"));
    }
    auto out = read_or_zeros(*in_, offset, size);
    // Patches do not overlap.
    auto p = std::ranges::upper_bound(patches_, offset, {}, &Patch::at);
    if (p != patches_.begin() && std::prev(p)->at + std::prev(p)->size > offset) {
        --p;
    }
    for (; p != patches_.end() && p->at < offset + size; ++p) {
        const auto from = std::max(p->at, offset);
        const auto to = std::min(p->at + p->size, offset + size);
        if (auto r = store_.read(p->from + (from - p->at),
                                 std::span{out}.subspan(static_cast<std::size_t>(from - offset),
                                                        static_cast<std::size_t>(to - from)));
            !r) {
            return std::unexpected(r.error());
        }
    }
    return out;
}

std::vector<VolumeHead> volume_cuts(std::span<const VolumeSet::Volume> volumes,
                                    std::span<const std::uint64_t> ends, std::uint64_t size,
                                    std::uint64_t volume_bytes) {
    const auto room = volume_bytes - volume_head_bytes;
    std::map<std::uint32_t, const VolumeHead *> known;
    // An append in place starts a new volume, everything else does not: go by what is there.
    bool cut_first = true;
    for (const auto &v : volumes) {
        if (v.head.start >= size) {
            continue; // not of this archive
        }
        known.emplace(v.head.number, &v.head);
        const auto next = std::ranges::upper_bound(ends, v.head.start);
        cut_first = cut_first && (next == ends.end() || *next >= v.head.start + v.head.length);
    }
    const auto last = known.empty() ? 0 : known.rbegin()->first;
    // Depth first, each step's possible lengths best first.
    struct Step {
        VolumeHead head;
        std::vector<std::uint64_t> lengths; // still to try, the best last
    };
    std::vector<Step> path;
    std::set<std::pair<std::uint32_t, std::uint64_t>> tried;
    const auto open = [&](std::uint32_t number, std::uint64_t start) {
        if (number > max_volumes || !tried.emplace(number, start).second) {
            return false;
        }
        Step s;
        s.head.number = number;
        s.head.start = start;
        s.head.volume_bytes = volume_bytes;
        if (const auto k = known.find(number); k != known.end()) {
            const auto length = k->second->length;
            if (k->second->start != start ||
                (length != room && !std::ranges::binary_search(ends, start + length))) {
                return false;
            }
            s.lengths.push_back(k->second->length);
        } else {
            if (size - start >= room) {
                s.lengths.push_back(room);
            }
            const auto full = s.lengths.size();
            for (auto e = std::ranges::upper_bound(ends, start);
                 e != ends.end() && *e - start < room; ++e) {
                s.lengths.push_back(*e - start);
            }
            std::ranges::reverse(s.lengths.begin() + static_cast<std::ptrdiff_t>(full),
                                 s.lengths.end()); // the nearest end is tried first
            if (!cut_first) {
                std::ranges::reverse(s.lengths);
            }
        }
        path.push_back(std::move(s));
        return true;
    };
    (void)open(1, 0);
    while (!path.empty()) {
        auto &s = path.back();
        if (s.lengths.empty()) {
            path.pop_back();
            continue;
        }
        s.head.length = s.lengths.back();
        s.lengths.pop_back();
        const auto end = s.head.start + s.head.length;
        if (end == size && s.head.number >= last) {
            std::vector<VolumeHead> out;
            for (auto &step : path) {
                step.head.ends_addition =
                    std::ranges::binary_search(ends, step.head.start + step.head.length);
                out.push_back(step.head);
            }
            return out;
        }
        if (end < size) {
            (void)open(s.head.number + 1, end);
        }
    }
    return {};
}

namespace {
// One file to write: the whole archive, or a volume.
struct Part {
    VolumeHead head; // number 0: no volume
    std::optional<SafeOutputFile> file;
};

struct Repair {
    ArchiveFile in;
    std::optional<Mended> mended;
    ArchiveOutline outline;  // of the archive as mended
    std::vector<Part> parts; // what has to be written
    RepairSummary summary;

    std::expected<std::vector<std::byte>, Error> read(std::uint64_t offset, std::uint64_t size) {
        const bool written = std::ranges::any_of(parts, [&](const Part &p) {
            return p.file && p.head.start <= offset &&
                   offset + size <= p.head.start + p.head.length;
        });
        auto out = written ? std::expected<Bytes, Error>{Bytes(static_cast<std::size_t>(size))}
                           : mended->read(offset, size);
        for (auto &p : parts) {
            const auto from = std::max(offset, p.head.start);
            const auto to = std::min(offset + size, p.head.start + p.head.length);
            if (!out || !p.file || from >= to) {
                continue;
            }
            const auto prefix = p.head.number == 0 ? 0 : volume_head_bytes;
            if (auto r =
                    p.file->read(prefix + (from - p.head.start),
                                 std::span{*out}.subspan(static_cast<std::size_t>(from - offset),
                                                         static_cast<std::size_t>(to - from)));
                !r) {
                return std::unexpected(r.error());
            }
        }
        return out;
    }
    // Every file, after every index check.
    static std::expected<void, Error> check_files(ArchiveFile &whole, const DecodeOptions &decode,
                                                  const std::stop_token &stop) {
        return visit_archive(
            whole,
            [](const Entry &, std::span<const std::byte>,
               const Piece &) -> std::expected<void, Error> { return {}; },
            stop, {}, decode);
    }
    std::expected<void, Error> check_plain(const ReadAt &from, const DecodeOptions &decode,
                                           const std::stop_token &stop) {
        auto whole = open_archive_read(from, mended->size());
        if (!whole) {
            return std::unexpected(whole.error());
        }
        if (auto r = check_files(*whole, decode, stop); !r) {
            return r;
        }
        if (auto r = check_recovery_data(*whole, stop); !r) {
            return r;
        }
        auto its = outline_of(from, whole->index);
        if (!its) {
            return std::unexpected(its.error());
        }
        outline = std::move(*its);
        summary.unprotected = static_cast<std::uint32_t>(std::ranges::count(
            whole->index.additions, std::uint64_t{0}, &Addition::recovery_bytes));
        return {};
    }
    // An encrypted archive: without its password the heads, lengths and recovery data only.
    std::expected<void, Error> check_encrypted(const ReadAt &from,
                                               const std::optional<std::string> &password,
                                               const DecodeOptions &decode,
                                               const std::stop_token &stop) {
        const auto e = EncryptedArchive::open(from, mended->size());
        if (!e) {
            return std::unexpected(e.error());
        }
        if (auto r = e->check_recovery(stop); !r) {
            return r;
        }
        outline = e->outline();
        summary.unprotected = static_cast<std::uint32_t>(std::ranges::count(
            e->segments(), std::uint64_t{0}, &EncryptedArchive::Segment::recovery_bytes));
        summary.contents_checked = password.has_value();
        if (!password) {
            return {};
        }
        auto opened = open_sealed(from, mended->size(), *password);
        if (!opened) {
            return std::unexpected(opened.error());
        }
        if (auto r = check_files(opened->file, decode, stop); !r) {
            return r;
        }
        return opened->locked->archive.check_padding(stop);
    }
    std::expected<void, Error> check(const std::optional<std::string> &password,
                                     const DecodeOptions &decode, const std::stop_token &stop) {
        const ReadAt from = [this](std::uint64_t offset, std::uint64_t size) {
            return read(offset, size);
        };
        const auto head = read(0, header_bytes);
        if (!head) {
            return std::unexpected(head.error());
        }
        summary.encrypted = is_encrypted(*head);
        if (auto r = check_encryption_options(summary.encrypted, password, {}); !r) {
            return r;
        }
        auto r = summary.encrypted ? check_encrypted(from, password, decode, stop)
                                   : check_plain(from, decode, stop);
        if (!r && (r.error().code == ErrorCode::integrity_error ||
                   r.error().code == ErrorCode::malformed_archive)) {
            return std::unexpected(beyond("what the recovery data does not cover is damaged too (" +
                                          r.error().message + ")"));
        }
        return r;
    }
};

// Whether no byte of this volume changes: a rebuilt block can reach into it and be the same there.
bool as_it_was(Repair &r, const VolumeHead &cut) {
    return std::ranges::none_of(r.mended->patches(), [&](const Mended::Patch &p) {
        const auto from = std::max(p.at, cut.start);
        const auto to = std::min(p.at + p.size, cut.start + cut.length);
        if (from >= to) {
            return false;
        }
        const auto should = r.mended->read(from, to - from);
        return !should || bytes_there(r.in, from, to - from) != to - from ||
               *should != read_or_zeros(r.in, from, to - from);
    });
}

std::expected<void, Error> prepare(Repair &r, const std::filesystem::path &archive,
                                   const Scratch &scratch,
                                   const std::optional<std::string> &password,
                                   const DecodeOptions &decode, const std::stop_token &stop) {
    auto in = open_without_index(archive);
    if (!in) {
        return std::unexpected(in.error());
    }
    r.in = std::move(*in);
    auto mended = Mended::make(r.in, scratch, stop);
    if (!mended) {
        return std::unexpected(mended.error());
    }
    r.mended.emplace(std::move(*mended));
    auto &s = r.summary;
    s.archive_bytes = r.mended->size();
    s.damaged_bytes = r.mended->damaged();
    s.left_out_bytes = r.mended->left_out();
    s.only_counted = r.mended->only_counted();
    if (s.only_counted) {
        return {};
    }
    if (auto ok = r.check(password, decode, stop); !ok) {
        return ok;
    }
    if (!r.in.volumes) {
        if (s.damaged_bytes != 0 || s.left_out_bytes != 0) {
            Part p;
            p.head.length = s.archive_bytes;
            r.parts.push_back(std::move(p));
        }
        return {};
    }
    const auto &set = *r.in.volumes;
    if (auto ok = set.check_set(r.outline); !ok) {
        return ok;
    }
    // A volume without a readable head may be of another length than it was.
    std::vector<VolumeSet::Volume> sure;
    std::ranges::copy_if(set.volumes(), std::back_inserter(sure), [&](const VolumeSet::Volume &v) {
        return !std::ranges::contains(set.holes().headless, v.head.number);
    });
    const auto &ends = r.outline.ends;
    auto cuts = volume_cuts(set.volumes(), ends, s.archive_bytes, set.volume_bytes());
    if (cuts.empty()) {
        cuts = volume_cuts(sure, ends, s.archive_bytes, set.volume_bytes());
    }
    if (cuts.empty()) {
        return std::unexpected(beyond("the lost volumes' places cannot be told"));
    }
    for (const auto &cut : cuts) {
        const auto v = std::ranges::find(set.volumes(), cut.number,
                                         [](const VolumeSet::Volume &x) { return x.head.number; });
        const bool good = v != set.volumes().end() &&
                          !std::ranges::contains(set.holes().headless, cut.number) &&
                          as_it_was(r, cut);
        if (!good) {
            Part p;
            p.head = cut;
            r.parts.push_back(std::move(p));
            s.volumes.push_back(cut.number);
        }
    }
    return {};
}

std::expected<void, Error> write(Repair &r, const SafeOutputDirectory &directory,
                                 const std::string &basename,
                                 const std::optional<std::string> &password,
                                 const DecodeOptions &decode, const std::stop_token &stop) {
    const auto name = [&](const Part &p) {
        return p.head.number == 0 ? basename : r.in.volumes->names().of(p.head.number);
    };
    codec::Sha256Digest set{};
    if (r.in.volumes) {
        set = r.in.volumes->volumes().front().head.set;
    }
    std::vector<SafeOutputFile> files; // all of them first: a name may be taken
    for (const auto &p : r.parts) {
        auto file = directory.begin_file(name(p));
        if (!file) {
            return std::unexpected(file.error());
        }
        files.push_back(std::move(*file));
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        auto &p = r.parts[i];
        auto *file = &files[i];
        const bool volume = p.head.number != 0;
        if (volume) {
            if (auto ok = file->reserve_prefix(volume_head_bytes); !ok) {
                return ok;
            }
        }
        codec::Sha256Stream hash;
        for (std::uint64_t at = 0; at < p.head.length;) {
            if (stop.stop_requested()) {
                return std::unexpected(cancelled());
            }
            const auto bytes =
                r.mended->read(p.head.start + at, std::min(piece, p.head.length - at));
            if (!bytes) {
                return std::unexpected(bytes.error());
            }
            if (volume) {
                hash.update(*bytes);
            }
            if (auto ok = file->append(*bytes); !ok) {
                return ok;
            }
            at += bytes->size();
        }
        if (volume) {
            p.head.set = set;
            p.head.sha256 = hash.finish();
            const auto head = volume_head(p.head);
            const auto old =
                std::ranges::find(r.in.volumes->volumes(), p.head.number,
                                  [](const VolumeSet::Volume &v) { return v.head.number; });
            const bool differs =
                old != r.in.volumes->volumes().end() && old->head != p.head &&
                !std::ranges::contains(r.in.volumes->holes().headless, p.head.number);
            if (!read_volume_head(head) || differs) {
                return std::unexpected(beyond("a rebuilt volume does not fit its own head"));
            }
            if (auto ok = file->write_prefix(head); !ok) {
                return ok;
            }
        }
        p.file = std::move(*file);
    }
    // Once more, now from the files written.
    if (auto ok = r.check(password, decode, stop); !ok) {
        return ok;
    }
    std::vector<std::pair<std::string, ObjectId>> published;
    for (auto p = r.parts.rbegin(); p != r.parts.rend(); ++p) {
        const auto id = p->file->identity();
        const auto prefix = p->head.number == 0 ? 0 : volume_head_bytes;
        if (auto ok = p->file->commit(prefix + p->head.length, stop); !ok) {
            for (const auto &[done, its_id] : published) {
                if (const auto gone = directory.remove_owned_child(done, its_id, false); !gone) {
                    ok.error().message +=
                        "; " + done + " could not be removed again: " + gone.error().message;
                }
            }
            return ok;
        }
        published.emplace_back(name(*p), id);
    }
    return {};
}

std::expected<RepairSummary, Error> no_memory() {
    return std::unexpected(Error{ErrorCode::resource_limit, "out of memory repairing the archive"});
}
} // namespace
} // namespace solid

bool may_be_repairable(const std::filesystem::path &path) {
    if (solid::is_in_volumes(path)) {
        return true;
    }
    std::ifstream in(path, std::ios::binary);
    std::array<std::byte, solid::header_bytes> head{};
    in.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size()));
    return in.good() && solid::is_version_2(head);
}

std::expected<RepairSummary, Error> check_repair(const std::filesystem::path &archive,
                                                 const RepairOptions &options,
                                                 std::stop_token stop) {
    try {
        solid::Repair r;
        if (auto ok =
                solid::prepare(r, archive, {}, options.password,
                               solid::decode_options(options.jobs, options.memory_budget), stop);
            !ok) {
            return std::unexpected(ok.error());
        }
        return r.summary;
    } catch (const std::bad_alloc &) {
        return solid::no_memory();
    }
}

std::expected<RepairSummary, Error> repair_archive(const std::filesystem::path &archive,
                                                   const std::filesystem::path &output,
                                                   const RepairOptions &options,
                                                   std::stop_token stop) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(output, ec).lexically_normal();
    if (ec || target.empty()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
    }
    const bool volumes = solid::is_in_volumes(archive);
    if (!volumes && (!target.has_filename() || !target.has_parent_path())) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
    }
    // For volumes the output is a folder, which is made when it is not there.
    bool made = false;
    if (volumes) {
        made = std::filesystem::create_directory(target, ec);
        if (ec) {
            return std::unexpected(
                Error{ErrorCode::io_error, "cannot make the output folder: " + ec.message()});
        }
    }
    auto done = [&]() -> std::expected<RepairSummary, Error> {
        try {
            const auto directory =
                SafeOutputDirectory::open_existing(volumes ? target : target.parent_path());
            if (!directory) {
                return std::unexpected(directory.error());
            }
            solid::Repair r;
            const auto decode = solid::decode_options(options.jobs, options.memory_budget);
            const solid::Scratch scratch = [&] {
                return directory->begin_file(solid::scratch_name);
            };
            if (auto ok = solid::prepare(r, archive, scratch, options.password, decode, stop);
                !ok) {
                return std::unexpected(ok.error());
            }
            if (!r.parts.empty()) {
                const auto name = volumes ? std::string{} : solid::utf8(target.filename());
                if (auto ok = solid::write(r, *directory, name, options.password, decode, stop);
                    !ok) {
                    return std::unexpected(ok.error());
                }
                r.summary.written = static_cast<std::uint32_t>(r.parts.size());
            }
            return r.summary;
        } catch (const std::bad_alloc &) {
            return solid::no_memory();
        }
    }();
    if (made && (!done || done->written == 0)) {
        std::filesystem::remove(target, ec); // only when it is empty
    }
    return done;
}
} // namespace seedarc::experimental
