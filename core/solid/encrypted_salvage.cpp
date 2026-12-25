// SPDX-License-Identifier: GPL-3.0-or-later
// Every head, end mark and set of key parameters says where it lies or belongs, so each counts
// wherever it is found: at its own place, in the copy behind the addition, or in the tables of the
// recovery data. The authentication codes decide in the end what is right.
#include "solid/encrypted_salvage.hpp"

#include "codec/crypto.hpp"
#include "solid/container_v2.hpp"
#include "solid/encryption_format.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <new>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace seedarc::experimental::solid {
namespace {
using namespace sealed;
using Bytes = std::vector<std::byte>;
using View = std::span<const std::byte>;
using Range = std::pair<std::uint64_t, std::uint64_t>; // [first, second)
constexpr std::uint64_t scan_block = std::uint64_t{1} << 20;

Error lost_for_good(std::string what) { return {ErrorCode::malformed_archive, std::move(what)}; }

std::string_view text_of(View bytes) {
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}
std::string_view text_of(const Tag &tag) { return {tag.data(), tag.size()}; }

struct Pieces {
    struct Head {
        EncryptedArchive::Segment segment;
        bool own_place = false;
        std::optional<std::uint64_t> copy_at; // where the copy behind the addition starts
    };
    std::optional<std::pair<Bytes, KeyCost>> parameters;
    std::map<std::uint32_t, Head> heads;           // by number
    std::map<std::uint64_t, std::uint64_t> sealed; // what end marks say, by their head's place
    bool in_place = false;                         // anything intact where it says it lies
};

void take_parameters(Pieces &out, View bytes, std::uint64_t at) {
    const auto cost = read_parameters(bytes);
    const bool own = at == header_bytes;
    if (cost && (own || !out.parameters)) {
        out.parameters.emplace(Bytes(bytes.begin(), bytes.end()), *cost);
    }
    out.in_place = out.in_place || (cost && own);
}

void take_head(Pieces &out, View bytes, std::uint64_t at, bool behind_parameters) {
    const auto s = read_segment_head(bytes);
    if (!s || s->number >= max_generations || (s->number == 0) != (s->head_at == first_segment) ||
        s->head_at < first_segment) {
        return;
    }
    const bool own = s->head_at == at;
    out.in_place = out.in_place || own;
    auto &h = out.heads[s->number];
    if (own || !h.own_place) {
        const auto copy = h.segment.head == s->head ? h.copy_at : std::nullopt;
        h = {*s, own, copy};
    }
    if (!own && behind_parameters && h.segment.head == s->head) {
        h.copy_at = at - key_parameters_bytes;
    }
}

void take_mark(Pieces &out, View bytes, std::uint64_t at, std::uint64_t size) {
    const auto mark = read_end_mark(bytes);
    if (!mark || mark->head_at < first_segment || mark->head_at >= mark->own ||
        mark->sealed <= pad_field || mark->sealed > size) {
        return;
    }
    out.in_place = out.in_place || mark->own == at;
    if (mark->own == at || !out.sealed.contains(mark->head_at)) {
        if (out.sealed.size() < 4 * std::size_t{max_generations}) {
            out.sealed.insert_or_assign(mark->head_at, mark->sealed);
        }
    }
}

std::expected<Pieces, Error> find_pieces(ArchiveFile &in, const std::stop_token &stop) {
    Pieces out;
    const auto gaps = in.volumes ? in.volumes->gaps() : std::vector<Range>{};
    // A piece starts in a block's first scan_block bytes and lies whole in what is read of it.
    constexpr std::uint64_t more = key_parameters_bytes;
    for (std::uint64_t base = 0; base < in.size; base += scan_block) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "salvaging cancelled"});
        }
        base = past_gap(gaps, base, scan_block);
        const auto bytes = read_or_zeros(in, base, std::min(scan_block + more, in.size - base));
        const auto text = text_of(bytes);
        for (auto p = text.find("SARC"); p != std::string_view::npos && p < scan_block + end_tag_at;
             p = text.find("SARC", p + 1)) {
            const View rest = View{bytes}.subspan(p);
            const auto tag = text.substr(p, sizeof(Tag));
            if (tag == text_of(end_tag)) {
                if (p >= end_tag_at && p - end_tag_at < scan_block) {
                    const auto from = p - end_tag_at;
                    take_mark(out, View{bytes}.subspan(from, end_mark_bytes), base + from, in.size);
                }
            } else if (p < scan_block && tag == text_of(parameters_tag)) {
                if (rest.size() >= key_parameters_bytes) {
                    take_parameters(out, rest.first(key_parameters_bytes), base + p);
                }
            } else if (p < scan_block && tag == text_of(segment_tag)) {
                if (rest.size() >= segment_head_bytes) {
                    const auto at = base + p;
                    const auto before =
                        at < key_parameters_bytes
                            ? Bytes{}
                            : read_or_zeros(in, at - key_parameters_bytes, key_parameters_bytes);
                    take_head(out, rest.first(segment_head_bytes), at,
                              !before.empty() && has_tag(before, parameters_tag));
                }
            }
        }
    }
    return out;
}

// What was sealed when so many bytes lie between the head and the copy; nullopt: not possible.
std::optional<std::uint64_t> sealed_in(std::uint64_t bytes) {
    const auto blocks = bytes / stride + (bytes % stride != 0 ? 1 : 0);
    if (blocks == 0 || bytes <= blocks * codec::seal_bytes + pad_field) {
        return std::nullopt;
    }
    const auto sealed = bytes - blocks * codec::seal_bytes;
    return sealed_bytes(sealed) == bytes ? std::optional{sealed} : std::nullopt;
}

// Reads what can be read of the additions.
class BlockReader {
  public:
    struct Part {
        EncryptedArchive::Segment head;
        std::array<std::byte, segment_random_bytes> random_before{};
        std::uint64_t limit = 0;             // where the next head or the file's end is
        std::optional<std::uint64_t> sealed; // unknown: as many whole blocks as fit
        std::uint64_t blocks = 0;
        std::uint64_t start = 0; // in the plain archive
        std::uint64_t length = 0;
        bool exact = false; // `length` is known, not only no more than that
        [[nodiscard]] std::uint64_t blocks_at() const { return head.head_at + segment_head_bytes; }
    };

    BlockReader(std::shared_ptr<ArchiveFile> outer, codec::SecretKey master)
        : outer_(std::move(outer)), master_(std::move(master)) {}

    // The block's plain bytes; empty when it is not there or not authentic. Until the next call.
    View block(const Part &p, std::uint64_t n) {
        if (n >= p.blocks) {
            return {};
        }
        if (cached_part_ == p.head.number && cached_block_ == n && cached_) {
            return plain_;
        }
        const bool last = p.sealed && n + 1 == p.blocks;
        const auto length = last ? *p.sealed - n * sealed_block : std::uint64_t{sealed_block};
        const auto at = p.blocks_at() + n * stride;
        const auto stored = length + codec::seal_bytes;
        cached_part_ = p.head.number;
        cached_block_ = n;
        cached_ = true;
        plain_.clear();
        if (bytes_there(*outer_, at, stored) != stored) {
            return plain_;
        }
        const auto bytes = read_or_zeros(*outer_, at, stored);
        const auto *key = key_of(p);
        plain_.resize(static_cast<std::size_t>(length));
        if (key == nullptr || (!codec::unseal(plain_, bytes, nonce(n, last), *key) &&
                               (p.sealed || !codec::unseal(plain_, bytes, nonce(n, true), *key)))) {
            plain_.clear();
        }
        return plain_;
    }

    // What is sealed in the addition, zeros for what cannot be read.
    void read(const Part &p, std::uint64_t offset, std::span<std::byte> to) {
        while (!to.empty()) {
            const auto in_block = static_cast<std::size_t>(offset % sealed_block);
            const auto n = std::min(to.size(), std::size_t{sealed_block} - in_block);
            const auto from = block(p, offset / sealed_block);
            if (from.size() > in_block) {
                std::ranges::copy(from.subspan(in_block, std::min(n, from.size() - in_block)),
                                  to.begin());
            }
            offset += n;
            to = to.subspan(n);
        }
    }

    void forget() noexcept { cached_ = false; } // when what is known of a part has changed

  private:
    const codec::SecretKey *key_of(const Part &p) {
        if (!key_ || key_number_ != p.head.number) {
            auto key = segment_key(master_, p.head.head, p.random_before);
            if (!key) {
                throw std::bad_alloc{}; // all it can fail with
            }
            key_ = std::move(*key);
            key_number_ = p.head.number;
        }
        return &*key_;
    }

    std::shared_ptr<ArchiveFile> outer_;
    codec::SecretKey master_;
    std::optional<codec::SecretKey> key_;
    std::uint32_t key_number_ = 0;
    std::vector<std::byte> plain_;
    bool cached_ = false;
    std::uint32_t cached_part_ = 0;
    std::uint64_t cached_block_ = 0;
};
using Part = BlockReader::Part;

// How long the addition is, from the end mark, the copy's place, or where what follows starts.
void measure(Part &p, const Pieces &pieces, const Pieces::Head &head, BlockReader &reader) {
    const auto room = p.limit - p.blocks_at();
    const auto use = [&](std::optional<std::uint64_t> sealed) {
        if (!sealed || *sealed <= pad_field || *sealed > room || sealed_bytes(*sealed) > room) {
            return false;
        }
        p.sealed = sealed;
        p.blocks = blocks_of(*sealed);
        return true;
    };
    const auto mark = pieces.sealed.find(p.head.head_at);
    if (mark != pieces.sealed.end() && use(mark->second)) {
        return;
    }
    if (head.copy_at && *head.copy_at > p.blocks_at() &&
        use(sealed_in(*head.copy_at - p.blocks_at()))) {
        return;
    }
    // Copy and mark both damaged but not cut off: then the last block says whether this is right.
    constexpr std::uint64_t behind = segment_copy_bytes + end_mark_bytes;
    if (p.head.recovery.kind == Recovery::Kind::none && room > behind &&
        use(sealed_in(room - behind))) {
        if (!reader.block(p, p.blocks - 1).empty()) {
            return;
        }
        p.sealed.reset();
        reader.forget();
    }
    p.blocks = room / stride;
}

// The plain length, exactly when the last block can be read or nothing was padded.
void measure_plain(Part &p, BlockReader &reader) {
    if (!p.sealed) {
        p.length = p.blocks * sealed_block;
        return;
    }
    p.length = *p.sealed - pad_field;
    p.exact = !p.head.padded;
    std::array<std::byte, pad_field> field{};
    const auto last = (p.blocks - 1) * sealed_block;
    const auto at = *p.sealed - pad_field;
    // The field can reach into the block before.
    const bool there = !reader.block(p, p.blocks - 1).empty() &&
                       (at >= last || !reader.block(p, p.blocks - 2).empty());
    if (there) {
        reader.read(p, at, field);
        if (const auto zeros = padding_in(*p.sealed, p.head.padded, field)) {
            p.length -= *zeros;
            p.exact = true;
        }
    }
}

// Where in the plain archive the addition starts, from what it holds itself: its footer, or the
// record it starts with, which say where they lie.
std::optional<std::uint64_t> own_start(const Part &p, BlockReader &reader) {
    const auto own_offset = [](View bytes, std::size_t at) {
        Reader r{bytes, at};
        return *r.get(8);
    };
    if (p.exact && p.length >= footer_v2_bytes) {
        std::array<std::byte, footer_v2_bytes> footer{};
        reader.read(p, p.length - footer.size(), footer);
        const auto own = own_offset(footer, 0);
        if (footer_intact(footer, own) && own >= p.length - footer.size()) {
            return own - (p.length - footer.size());
        }
    }
    std::array<std::byte, record_v2_overhead> head{};
    if (p.length < head.size()) {
        return std::nullopt;
    }
    reader.read(p, 0, head);
    const auto own = own_offset(head, sizeof(Tag));
    constexpr auto most = std::uint64_t{1} << 62;
    const auto record =
        own < most ? record_head_at(head, own, own + p.length) : std::optional<RecordHead>{};
    if (!record) {
        return std::nullopt;
    }
    Bytes bytes(static_cast<std::size_t>(record->bytes));
    reader.read(p, 0, bytes);
    return record_intact(bytes) ? std::optional{own} : std::nullopt;
}

// Where the addition must have ended: at the next head behind it. A copy that follows on no head
// that is known leads to nothing and says nothing about the others either: anybody can write one.
std::uint64_t limit_of(const Pieces &pieces,
                       std::map<std::uint32_t, Pieces::Head>::const_iterator h,
                       std::uint64_t size) {
    for (auto next = std::next(h); next != pieces.heads.end(); ++next) {
        const auto &[number, head] = *next;
        if (head.segment.head_at > h->second.segment.head_at &&
            (head.own_place || pieces.heads.contains(number - 1))) {
            return std::min(size, head.segment.head_at);
        }
    }
    return size;
}

// The additions whose head is known and that of the one before, whose R their keys need, each with
// its place in the plain archive.
std::vector<Part> lay_out(const Pieces &pieces, std::uint64_t size, BlockReader &reader) {
    std::vector<Part> parts;
    for (auto h = pieces.heads.begin(); h != pieces.heads.end(); ++h) {
        const auto &[number, head] = *h;
        Part p;
        p.head = head.segment;
        if (number != 0) {
            const auto before = pieces.heads.find(number - 1);
            if (before == pieces.heads.end()) {
                continue;
            }
            p.random_before = before->second.segment.random;
        }
        p.limit = limit_of(pieces, h, size);
        if (p.head.head_at >= p.limit || p.limit - p.head.head_at <= segment_head_bytes) {
            continue; // cut off, or heads that contradict each other
        }
        measure(p, pieces, head, reader);
        measure_plain(p, reader);
        const auto *before = parts.empty() ? nullptr : &parts.back();
        if (number == 0) {
            p.start = 0;
        } else if (before != nullptr && before->exact && before->head.number + 1 == number) {
            p.start = before->start + before->length;
        } else if (const auto own = own_start(p, reader)) {
            p.start = *own;
        } else {
            continue;
        }
        if (before != nullptr && p.start < before->start + (before->exact ? before->length : 0)) {
            continue;
        }
        if (!parts.empty()) {
            auto &b = parts.back();
            b.length = std::min(b.length, p.start - b.start);
        }
        parts.push_back(std::move(p));
    }
    std::erase_if(parts, [](const Part &p) { return p.length == 0; });
    return parts;
}

// Ranges of the plain archive of which nothing is there: between the parts, and what lies in
// missing volumes.
std::vector<Range> holes_in(const std::vector<Part> &parts, const std::vector<Range> &gaps) {
    std::vector<Range> out;
    const auto add = [&](std::uint64_t from, std::uint64_t to) {
        if (from >= to) {
            return;
        }
        if (!out.empty() && from <= out.back().second) {
            out.back().second = std::max(out.back().second, to);
        } else {
            out.emplace_back(from, to);
        }
    };
    std::uint64_t at = 0;
    for (const auto &p : parts) {
        add(at, p.start);
        for (const auto &[from, to] : gaps) {
            const auto begin = p.blocks_at();
            if (to <= begin || from >= begin + p.blocks * stride) {
                continue;
            }
            const auto first = from <= begin ? 0 : (from - begin) / stride;
            const auto end = (to - begin - 1) / stride + 1;
            add(p.start + std::min(p.length, first * sealed_block),
                p.start + std::min(p.length, end * sealed_block));
        }
        at = p.start + p.length;
    }
    return out;
}

// Of the encrypted archive: what belongs to no part, what lies behind the last whole block of a
// part whose end is not known, and what the last part lacks at its end: with that, whole additions
// may have been cut off.
std::uint64_t not_covered(const std::vector<Part> &parts, std::uint64_t size) {
    std::uint64_t at = first_segment, lost = 0;
    for (const auto &p : parts) {
        lost += p.head.head_at > at ? p.head.head_at - at : 0;
        at = p.blocks_at() + p.blocks * stride;
        if (p.sealed) { // up to the next head: copy, recovery data and end mark
            auto end = p.blocks_at() + sealed_bytes(*p.sealed) + segment_copy_bytes;
            if (p.head.recovery.kind != Recovery::Kind::none) {
                auto s = p.head;
                s.sealed = *p.sealed;
                const auto l = s.layout();
                end += l ? l->segment_bytes() : 0;
            }
            at = end + end_mark_bytes;
        }
    }
    return lost + (size > at ? size - at : at - size);
}
} // namespace

std::expected<Encrypted, Error> was_encrypted(ArchiveFile &archive, const std::stop_token &stop) {
    try {
        const auto head = read_or_zeros(archive, 0, first_segment);
        const auto header = View{head}.first(header_bytes);
        if (is_encrypted(header)) {
            return Encrypted::yes;
        }
        if (std::ranges::equal(header, header_v2())) {
            return Encrypted::no;
        }
        if (read_parameters(View{head}.subspan(header_bytes))) {
            return Encrypted::yes;
        }
        const auto pieces = find_pieces(archive, stop);
        if (!pieces) {
            return std::unexpected(pieces.error());
        }
        if (pieces->in_place) {
            return Encrypted::yes;
        }
        return pieces->parameters && !pieces->heads.empty() ? Encrypted::perhaps : Encrypted::no;
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory salvaging"});
    }
}

std::expected<Remains, Error> open_remains(ArchiveFile archive,
                                           const std::optional<std::string> &password,
                                           const std::stop_token &stop) {
    if (!password) {
        return std::unexpected(Error{ErrorCode::invalid_argument, std::string{password_needed}});
    }
    try {
        const auto pieces = find_pieces(archive, stop);
        if (!pieces) {
            return std::unexpected(pieces.error());
        }
        if (!pieces->parameters) {
            return std::unexpected(
                lost_for_good("the encrypted archive's key parameters and every copy of them are "
                              "damaged, so that its password no longer opens it"));
        }
        const auto &[parameters, cost] = *pieces->parameters;
        auto master = master_key(View{parameters}.first<key_parameters_bytes>(), cost, *password);
        if (!master) {
            return std::unexpected(master.error());
        }
        Remains out;
        out.outer = std::make_shared<ArchiveFile>(std::move(archive));
        struct State {
            BlockReader reader;
            std::vector<Part> parts;
        };
        const auto state = std::make_shared<State>(BlockReader{out.outer, std::move(*master)});
        state->parts = lay_out(*pieces, out.outer->size, state->reader);
        if (state->parts.empty()) {
            return std::unexpected(
                lost_for_good("the heads of all additions of the encrypted archive are damaged, "
                              "copies included"));
        }
        out.lost_bytes = not_covered(state->parts, out.outer->size);
        out.plain.size = state->parts.back().start + state->parts.back().length;
        out.plain.holes = holes_in(state->parts, out.outer->volumes ? out.outer->volumes->gaps()
                                                                    : std::vector<Range>{});
        out.plain.other = [state](std::uint64_t offset,
                                  std::uint64_t size) -> std::expected<Bytes, Error> {
            Bytes bytes(static_cast<std::size_t>(size));
            const auto end = offset + size; // read_at has checked them
            for (const auto &p : state->parts) {
                const auto from = std::max(offset, p.start);
                const auto to = std::min(end, p.start + p.length);
                if (from < to) {
                    state->reader.read(
                        p, from - p.start,
                        std::span{bytes}.subspan(static_cast<std::size_t>(from - offset),
                                                 static_cast<std::size_t>(to - from)));
                }
            }
            return bytes;
        };
        return out;
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory salvaging"});
    }
}
} // namespace seedarc::experimental::solid