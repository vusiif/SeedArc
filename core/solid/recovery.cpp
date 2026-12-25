// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/recovery.hpp"

#include "codec/reed_solomon.hpp"
#include "codec/sha256.hpp"
#include "seedarc/crc32c.hpp"
#include "solid/decode.hpp"
#include "solid/pack.hpp"

#include <algorithm>
#include <bit>
#include <new>
#include <string>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
constexpr std::array<char, 8> table_tag{'S', 'A', 'R', 'C', 'R', 'C', 'V', '2'};
constexpr std::uint32_t small_block = 4096;
constexpr std::uint32_t large_block = 16384;
constexpr std::uint64_t large_from = std::uint64_t{16} << 20; // protected bytes
constexpr std::uint64_t most_blocks = std::uint64_t{1} << 20;
constexpr std::uint32_t most_rows = 65536; // recovery_layout stays far below
constexpr std::uint32_t most_value = 100;  // percent or volumes
constexpr std::uint64_t read_at_once = std::uint64_t{1} << 20;
constexpr std::size_t strip = 16384; // worked on at once: stays in the cache

constexpr std::uint64_t divide_up(std::uint64_t a, std::uint64_t b) { return (a + b - 1) / b; }

Error out_of_memory() {
    return {ErrorCode::resource_limit, "out of memory making or checking recovery data"};
}
Error cancelled() { return {ErrorCode::cancelled, "making or checking recovery data cancelled"}; }
Error damaged(std::string what) {
    return {ErrorCode::integrity_error,
            "the recovery data is damaged (" + std::move(what) + "); the files are not affected"};
}

// The parity of every column and the hashes of all blocks, columns in batches of `width`.
struct Parity {
    std::vector<BlockHash> hashes;
    Spill bytes; // batch by batch, each slice after slice
    std::uint32_t width = 0;
};
std::expected<Parity, Error> compute(const RecoveryLayout &l, const ReadAt &read,
                                     std::uint64_t memory, const Scratch &scratch,
                                     const std::stop_token &stop) {
    const std::uint64_t column = std::uint64_t{l.m + 1} * l.block; // of memory, a data block too
    const auto width =
        static_cast<std::uint32_t>(std::clamp<std::uint64_t>(memory / column, 1, l.rows));
    auto spill = Spill::make(l.parity_blocks() * l.block, memory, scratch);
    if (!spill) {
        return std::unexpected(spill.error());
    }
    Parity out{std::vector<BlockHash>(static_cast<std::size_t>(l.blocks())), std::move(*spill),
               width};
    const auto data = l.data_blocks();
    std::vector<std::byte> parity;
    for (std::uint32_t first = 0; first < l.rows; first += width) {
        const auto n = std::min(width, l.rows - first);
        const auto run = std::size_t{n} * l.block; // of one slice
        parity.assign(run * l.m, std::byte{0});
        for (std::uint32_t c = 0; c < l.k; ++c) {
            if (stop.stop_requested()) {
                return std::unexpected(cancelled());
            }
            const auto block = std::uint64_t{c} * l.rows + first;
            if (block >= data) {
                break; // the last slice need not be full
            }
            const auto at = block * l.block;
            const auto got = read(l.start + at, std::min<std::uint64_t>(run, l.length - at));
            if (!got) {
                return std::unexpected(got.error());
            }
            const std::span bytes{*got};
            for (std::size_t i = 0; i * l.block < bytes.size(); ++i) {
                const auto from = bytes.subspan(i * l.block);
                out.hashes[static_cast<std::size_t>(block) + i] =
                    block_hash(from.first(std::min<std::size_t>(from.size(), l.block)), l.block);
            }
            for (std::size_t s = 0; s < bytes.size(); s += strip) {
                const auto part = bytes.subspan(s, std::min(strip, bytes.size() - s));
                for (std::uint32_t r = 0; r < l.m; ++r) {
                    codec::gf_add_scaled(std::span{parity}.subspan(r * run + s, part.size()), part,
                                         codec::cauchy(l.k, r, c));
                }
            }
        }
        for (std::uint32_t r = 0; r < l.m; ++r) {
            for (std::uint32_t i = 0; i < n; ++i) {
                out.hashes[static_cast<std::size_t>(data + std::uint64_t{r} * l.rows + first + i)] =
                    block_hash(
                        std::span{parity}.subspan(r * run + std::size_t{i} * l.block, l.block),
                        l.block);
            }
        }
        if (auto r = out.bytes.append(parity); !r) {
            return std::unexpected(r.error());
        }
    }
    return out;
}

std::expected<void, Error> write_segment(const ArchiveSink &out, const RecoveryLayout &l,
                                         std::span<const std::byte> footer, std::uint64_t memory,
                                         const std::stop_token &stop) {
    auto parity = compute(l, out.read, memory, out.scratch, stop);
    if (!parity) {
        return std::unexpected(parity.error());
    }
    const auto content = table_content(l, footer, parity->hashes);
    std::vector<std::byte> buffer;
    for (std::uint32_t copy = 0; copy < l.copies; ++copy) {
        if (auto r = out.append(table(l, copy, content)); !r) {
            return r;
        }
        const auto end = copy + 1 < l.copies ? l.parity_before(copy + 1) : l.parity_blocks();
        for (auto p = l.parity_before(copy); p < end;) {
            if (stop.stop_requested()) {
                return std::unexpected(cancelled());
            }
            // Of one slice and one batch the blocks lie together.
            const auto slice = p / l.rows;
            const auto x = static_cast<std::uint32_t>(p % l.rows);
            const auto first = x - x % parity->width;
            const auto n = std::min(parity->width, l.rows - first);
            const auto count = std::min<std::uint64_t>(end - p, first + n - x);
            buffer.resize(static_cast<std::size_t>(count * l.block));
            const auto at = std::uint64_t{first} * l.m + slice * n + (x - first); // in blocks
            if (auto r = parity->bytes.read(at * l.block, buffer); !r) {
                return r;
            }
            if (auto r = out.append(buffer); !r) {
                return r;
            }
            p += count;
        }
    }
    return {};
}

std::expected<void, Error> check_segment(const ReadAt &read, const RecoveryLayout &l,
                                         const std::stop_token &stop) {
    const auto footer = read(l.footer_at(), footer_v2_bytes);
    if (!footer) {
        return std::unexpected(footer.error());
    }
    const auto first = read(l.table_at(0), l.table_bytes());
    if (!first) {
        return std::unexpected(first.error());
    }
    std::vector<std::byte> content;
    content.reserve(static_cast<std::size_t>(l.content_bytes()));
    for (auto at = std::size_t{table_head_bytes}; at < first->size();) {
        const auto n = std::min(first->size() - at - 4, table_page_bytes);
        const auto page = std::span{*first}.subspan(at, n);
        content.insert(content.end(), page.begin(), page.end());
        at += n + 4;
    }
    const auto fixed = table_content(l, *footer, {});
    if (!std::ranges::equal(fixed, std::span{content}.first(fixed.size()))) {
        return std::unexpected(damaged("its table does not fit the archive"));
    }
    for (std::uint32_t copy = 0; copy < l.copies; ++copy) {
        const auto there = read(l.table_at(copy), l.table_bytes());
        if (!there) {
            return std::unexpected(there.error());
        }
        if (*there != table(l, copy, content)) {
            return std::unexpected(damaged("a copy of its table"));
        }
    }
    const auto data = l.data_blocks();
    for (std::uint64_t i = 0; i < l.blocks();) {
        if (stop.stop_requested()) {
            return std::unexpected(cancelled());
        }
        // Data blocks lie together, parity blocks between the tables.
        const auto n =
            i < data ? std::min(std::max<std::uint64_t>(read_at_once / l.block, 1), data - i) : 1;
        const auto run = read(l.block_at(i), (n - 1) * l.block + l.bytes_of(i + n - 1));
        if (!run) {
            return std::unexpected(run.error());
        }
        for (std::uint64_t j = 0; j < n; ++j, ++i) {
            const auto block =
                std::span{*run}.subspan(static_cast<std::size_t>(j * l.block), l.bytes_of(i));
            const auto hash = block_hash(block, l.block);
            const auto at = content_head_bytes + static_cast<std::size_t>(i) * hash.size();
            if (!std::ranges::equal(hash, std::span{content}.subspan(at, hash.size()))) {
                return std::unexpected(
                    damaged(i < data ? "its hashes are not the archive's" : "its parity"));
            }
        }
    }
    return {};
}
} // namespace

// ---- the layout -----------------------------------------------------------------------------
std::uint64_t RecoveryLayout::content_bytes() const {
    return content_head_bytes + blocks() * sizeof(BlockHash);
}
std::uint64_t RecoveryLayout::table_bytes() const {
    const auto content = content_bytes();
    return table_head_bytes + content + divide_up(content, table_page_bytes) * 4;
}
std::uint64_t RecoveryLayout::block_at(std::uint64_t i) const {
    if (i < data_blocks()) {
        return start + i * block;
    }
    const auto p = i - data_blocks();
    std::uint32_t copy = 1; // the first table behind the block
    while (parity_before(copy) <= p) {
        ++copy;
    }
    return start + length + copy * table_bytes() + p * block;
}
std::uint32_t RecoveryLayout::bytes_of(std::uint64_t i) const {
    return i + 1 == data_blocks() ? static_cast<std::uint32_t>(length - i * block) : block;
}
bool RecoveryLayout::plausible_block() const {
    return block <= large_block ||
           std::max(length, parity_blocks() * block) > most_blocks / 2 * block;
}

std::expected<RecoveryLayout, Error> recovery_layout(const RecoverySetting &s, std::uint64_t start,
                                                     std::uint64_t length) {
    const bool by_volumes = s.kind == Recovery::Kind::volumes;
    if ((s.kind != Recovery::Kind::percent && !by_volumes) || s.value < 1 || s.value > most_value ||
        (by_volumes ? s.volume_bytes < min_volume_bytes : s.volume_bytes != 0) || length == 0) {
        return std::unexpected(malformed("bad recovery setting"));
    }
    const auto piece = by_volumes ? s.volume_bytes - volume_head_bytes : 0;
    if (length > max_protected_bytes || start > max_protected_bytes ||
        piece > max_protected_bytes / s.value) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "too much for recovery data of one addition"});
    }
    // Losing n volumes takes parity of that size, however little is protected.
    const auto scale = std::max(length, piece * s.value);
    RecoveryLayout l;
    l.start = start;
    l.length = length;
    l.block = scale < large_from ? small_block : large_block;
    while (divide_up(scale, l.block) > most_blocks) {
        l.block *= 2;
    }
    const auto data = l.data_blocks();
    for (auto rows = divide_up(data, codec::max_shards - 1);; ++rows) {
        const auto k = divide_up(data, rows);
        // A volume holds at most piece / block + 2 blocks in a row, and one can hold the end of the
        // data and the start of the parity.
        const auto m = by_volumes
                           ? s.value * divide_up(piece / l.block + 2, rows) + 1
                           : std::min(std::max<std::uint64_t>(divide_up(k * s.value, 100), 2), k);
        if (k + m <= codec::max_shards) {
            l.rows = static_cast<std::uint32_t>(rows);
            l.k = static_cast<std::uint32_t>(k);
            l.m = static_cast<std::uint32_t>(m);
            break;
        }
    }
    l.copies = by_volumes ? s.value + 1U : 2U;
    return l;
}

std::expected<RecoveryLayout, Error> layout_of(const Index &index, std::size_t g) {
    const auto &a = index.additions[g];
    const auto start = g == 0 ? 0 : index.generations[g].record_offset;
    return recovery_layout(a.recovery, start, a.aux_offset + a.aux_bytes - start);
}

std::expected<RecoverySetting, Error> choose_recovery(const std::optional<Recovery> &wanted,
                                                      const RecoverySetting &before,
                                                      std::optional<std::uint64_t> volume_bytes) {
    auto s = before;
    if (wanted) {
        s = {wanted->kind, wanted->value, 0};
        if (s.kind == Recovery::Kind::none) {
            return RecoverySetting{};
        }
        if (s.value < 1 || s.value > most_value) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "recovery data takes 1 to 100 percent or volumes"});
        }
        if (s.kind == Recovery::Kind::volumes && !volume_bytes) {
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "recovery data for lost volumes needs an archive in "
                                         "volumes; without, give a percentage"});
        }
    }
    if (s.kind == Recovery::Kind::volumes && volume_bytes) {
        s.volume_bytes = *volume_bytes;
    }
    return s;
}

// ---- blocks at hand -------------------------------------------------------------------------
std::expected<Spill, Error> Spill::make(std::uint64_t total, std::uint64_t memory,
                                        const Scratch &scratch) {
    Spill s;
    if (total > memory && scratch) {
        auto file = scratch();
        if (!file) {
            return std::unexpected(file.error());
        }
        s.file_ = std::move(*file);
    } else {
        s.bytes_.reserve(static_cast<std::size_t>(total));
    }
    return s;
}

std::expected<void, Error> Spill::append(std::span<const std::byte> bytes) {
    size_ += bytes.size();
    if (file_) {
        return file_->append(bytes);
    }
    bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
    return {};
}

std::expected<void, Error> Spill::read(std::uint64_t offset, std::span<std::byte> to) {
    if (file_) {
        return file_->read(offset, to);
    }
    std::ranges::copy(std::span{bytes_}.subspan(static_cast<std::size_t>(offset), to.size()),
                      to.begin());
    return {};
}

// ---- tables ---------------------------------------------------------------------------------
BlockHash block_hash(std::span<const std::byte> bytes, std::uint32_t whole) {
    const std::vector<std::byte> zeros(whole - bytes.size());
    const auto digest = codec::sha256({bytes, zeros});
    BlockHash out;
    std::copy_n(digest.begin(), out.size(), out.begin());
    return out;
}

std::vector<std::byte> table_content(const RecoveryLayout &l, std::span<const std::byte> footer,
                                     std::span<const BlockHash> hashes) {
    std::vector<std::byte> out;
    out.reserve(content_head_bytes + hashes.size_bytes());
    put(out, l.start, 8);
    put(out, l.length, 8);
    put(out, l.block, 4);
    put(out, l.rows, 4);
    put(out, l.k, 2);
    put(out, l.m, 2);
    out.insert(out.end(), footer.begin(), footer.end());
    for (const auto &h : hashes) {
        out.insert(out.end(), h.begin(), h.end());
    }
    return out;
}

std::vector<std::byte> table(const RecoveryLayout &l, std::uint32_t copy,
                             std::span<const std::byte> content) {
    std::vector<std::byte> out;
    out.reserve(static_cast<std::size_t>(l.table_bytes()));
    const auto tag = std::as_bytes(std::span{table_tag});
    out.insert(out.end(), tag.begin(), tag.end());
    put(out, l.table_at(copy), 8);
    put(out, copy, 2);
    put(out, l.copies, 2);
    put(out, content.size(), 4);
    put(out, crc32c(out), 4);
    while (!content.empty()) {
        const auto page = content.first(std::min(content.size(), table_page_bytes));
        out.insert(out.end(), page.begin(), page.end());
        put(out, crc32c(page), 4);
        content = content.subspan(page.size());
    }
    return out;
}

std::optional<TableHead> read_table_head(std::span<const std::byte> head, std::uint64_t offset) {
    if (head.size() < table_head_bytes ||
        !std::ranges::equal(head.first(table_tag.size()), std::as_bytes(std::span{table_tag}))) {
        return std::nullopt;
    }
    Reader r{head, table_tag.size()};
    const auto own = *r.get(8);
    TableHead out;
    out.copy = static_cast<std::uint32_t>(*r.get(2));
    out.copies = static_cast<std::uint32_t>(*r.get(2));
    out.content_bytes = *r.get(4);
    if (*r.get(4) != crc32c(head.first(table_head_bytes - 4)) || own != offset || out.copies < 2 ||
        out.copies > most_value + 1 || out.copy >= out.copies) {
        return std::nullopt;
    }
    return out;
}

std::optional<RecoveryLayout> read_content_head(std::span<const std::byte> content,
                                                std::uint32_t copies) {
    if (content.size() < content_head_bytes || copies < 2 || copies > most_value + 1) {
        return std::nullopt;
    }
    Reader r{content, 0};
    RecoveryLayout l;
    l.start = *r.get(8);
    l.length = *r.get(8);
    l.block = static_cast<std::uint32_t>(*r.get(4));
    l.rows = static_cast<std::uint32_t>(*r.get(4));
    l.k = static_cast<std::uint32_t>(*r.get(2));
    l.m = static_cast<std::uint32_t>(*r.get(2));
    l.copies = copies;
    if (l.start > max_protected_bytes || l.length == 0 || l.length > max_protected_bytes ||
        !std::has_single_bit(l.block) || l.block < small_block || l.data_blocks() > most_blocks ||
        l.rows == 0 || l.rows > most_rows || l.m == 0 || l.k + l.m > codec::max_shards ||
        l.k != divide_up(l.data_blocks(), l.rows)) {
        return std::nullopt;
    }
    return l;
}

// ---- writing and checking -------------------------------------------------------------------
std::expected<void, Error> write_recovery(const ArchiveSink &out, const RecoveryLayout &l,
                                          std::span<const std::byte> footer,
                                          const std::stop_token &stop, std::uint64_t memory) {
    try {
        if (auto r = write_segment(out, l, footer, memory, stop); !r) {
            return r;
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
    if (out.bytes_written() != l.footer_at()) {
        return std::unexpected(Error{ErrorCode::integrity_error, "recovery data out of step"});
    }
    return {};
}

std::expected<void, Error> check_recovery(const ReadAt &read, const RecoveryLayout &l,
                                          const std::stop_token &stop) {
    try {
        return check_segment(read, l, stop);
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}

std::expected<void, Error> write_addition_end(const ArchiveSink &out, Index &index,
                                              const std::stop_token &stop, std::uint64_t memory) {
    index.trailer_offset = out.bytes_written();
    auto &addition = index.additions.back();
    const auto setting = addition.recovery;
    if (out.sealed) {
        addition.recovery = {};
    }
    const auto tail = addition_tail(index);
    addition.recovery = setting;
    if (!tail) {
        return std::unexpected(tail.error());
    }
    const auto footer = std::span{*tail}.last(footer_v2_bytes);
    if (auto r = out.append(std::span{*tail}.first(tail->size() - footer.size())); !r) {
        return r;
    }
    if (addition.recovery_bytes != 0) {
        const auto l = layout_of(index, index.additions.size() - 1);
        if (!l) {
            return std::unexpected(l.error());
        }
        if (auto r = write_recovery(out, *l, footer, stop, memory); !r) {
            return r;
        }
    }
    auto r = out.append(footer);
    return r && out.end_addition ? out.end_addition(stop) : r;
}

std::expected<void, Error> check_recovery_data(ArchiveFile &archive, const std::stop_token &stop) {
    const auto &m = archive.index;
    for (std::size_t g = 0; g < m.additions.size(); ++g) {
        if (m.additions[g].recovery_bytes == 0) {
            continue;
        }
        const auto l = layout_of(m, g);
        if (!l) {
            return std::unexpected(l.error());
        }
        if (auto r = check_recovery(reader_of(archive), *l, stop); !r) {
            return r;
        }
    }
    return {};
}
} // namespace seedarc::experimental::solid
