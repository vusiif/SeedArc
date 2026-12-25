// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/sealed_files.hpp"

#include "seedarc/crc32c.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <new>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
constexpr std::size_t block_bytes = 4096;
constexpr std::size_t stride = block_bytes + codec::seal_bytes;
constexpr std::size_t blocks_at_once = 256; // 1 MiB

std::array<std::byte, codec::nonce_bytes> nonce(std::uint64_t block) {
    std::array<std::byte, codec::nonce_bytes> out{};
    for (std::size_t i = 0; i < 8; ++i) {
        out[i] = static_cast<std::byte>((block >> (8 * i)) & 0xff);
    }
    return out;
}

Error scratch_damaged() {
    return {ErrorCode::integrity_error, "the temporary file was changed while it was in use"};
}
} // namespace

// ---- the temporary file ---------------------------------------------------------------------
std::expected<SealedScratch, Error> SealedScratch::make(SafeOutputFile file) {
    auto key = codec::SecretKey::make();
    if (!key) {
        return std::unexpected(key.error());
    }
    if (auto r = codec::random_bytes(key->bytes()); !r) {
        return std::unexpected(r.error());
    }
    return SealedScratch{std::move(file), std::move(*key)};
}

std::expected<void, Error> SealedScratch::put_out(bool all) {
    const auto count =
        all ? (waiting_.size() + block_bytes - 1) / block_bytes : waiting_.size() / block_bytes;
    if (count == 0) {
        return {};
    }
    const auto plain =
        std::span<const std::byte>{waiting_}.first(std::min(waiting_.size(), count * block_bytes));
    std::vector<std::byte> sealed(plain.size() + count * codec::seal_bytes);
    for (std::size_t i = 0; i < count; ++i) {
        const auto part =
            plain.subspan(i * block_bytes, std::min(block_bytes, plain.size() - i * block_bytes));
        codec::seal(std::span{sealed}.subspan(i * stride, part.size() + codec::seal_bytes), part,
                    nonce(blocks_++), key_); // every number is used once
    }
    waiting_.erase(waiting_.begin(), waiting_.begin() + static_cast<std::ptrdiff_t>(plain.size()));
    return shared_->file.append(sealed);
}

std::expected<void, Error> SealedScratch::append(std::span<const std::byte> bytes) {
    constexpr auto enough = block_bytes * blocks_at_once;
    size_ += bytes.size();
    while (!bytes.empty()) {
        const auto part = bytes.first(std::min(bytes.size(), enough - waiting_.size()));
        waiting_.insert(waiting_.end(), part.begin(), part.end());
        bytes = bytes.subspan(part.size());
        if (waiting_.size() == enough) {
            if (auto r = put_out(false); !r) {
                return r;
            }
        }
    }
    return {};
}

std::expected<void, Error> SealedScratch::finish() { return put_out(true); }

std::expected<void, Error> SealedScratch::read(std::uint64_t offset,
                                               std::span<std::byte> to) const {
    if (offset > size_ || to.size() > size_ - offset) {
        return std::unexpected(scratch_damaged());
    }
    std::vector<std::byte> sealed;
    std::array<std::byte, block_bytes> whole{};
    while (!to.empty()) {
        const auto first = offset / block_bytes;
        const auto last =
            std::min((offset + to.size() - 1) / block_bytes, first + blocks_at_once - 1);
        const auto end = std::min(size_, (last + 1) * block_bytes);
        const auto count = static_cast<std::size_t>(last - first + 1);
        sealed.resize(static_cast<std::size_t>(end - first * block_bytes) +
                      count * codec::seal_bytes);
        {
            std::lock_guard lock(shared_->mutex);
            if (auto r = shared_->file.read(first * stride, sealed); !r) {
                return r;
            }
        }
        for (std::size_t i = 0; i < count; ++i) {
            const auto at = (first + i) * block_bytes;
            const auto length =
                static_cast<std::size_t>(std::min<std::uint64_t>(block_bytes, end - at));
            const auto inside = static_cast<std::size_t>(offset - at);
            const auto n = std::min(length - inside, to.size());
            const bool direct = n == length;
            const auto plain = direct ? to.first(length) : std::span{whole}.first(length);
            if (!codec::unseal(plain,
                               std::span<const std::byte>{sealed}.subspan(
                                   i * stride, length + codec::seal_bytes),
                               nonce(first + i), key_)) {
                return std::unexpected(scratch_damaged());
            }
            if (!direct) {
                std::ranges::copy(plain.subspan(inside, n), to.begin());
            }
            to = to.subspan(n);
            offset += n;
        }
    }
    return {};
}

// ---- the files in it ------------------------------------------------------------------------
std::expected<SealedFiles, Error> SealedFiles::copy(ArchiveFile &from, std::span<const char> chosen,
                                                    SafeOutputFile scratch,
                                                    const DecodeOptions &options,
                                                    ProgressReporter *progress,
                                                    const std::stop_token &stop) {
    auto made = SealedScratch::make(std::move(scratch));
    if (!made) {
        return std::unexpected(made.error());
    }
    SealedFiles out{std::move(*made)};
    const auto &m = from.index;
    std::vector<std::uint32_t> order;
    std::vector<char> frames(m.frames.size(), 0);
    for (std::uint32_t i = 0; i < m.entries.size(); ++i) {
        if (chosen[i] != 0) {
            order.push_back(i);
            std::fill_n(frames.begin() + m.entries[i].frame, m.entries[i].frames, char{1});
        }
    }
    std::ranges::sort(order, {},
                      [&](std::uint32_t i) -> const std::string & { return m.entries[i].path; });
    constexpr auto none = std::numeric_limits<std::uint32_t>::max();
    std::vector<std::uint32_t> place(m.entries.size(), none); // in `files_`
    for (const auto i : order) {
        const auto &e = m.entries[i];
        place[i] = static_cast<std::uint32_t>(out.files_.size());
        internal::InputEntry f;
        f.path = e.path;
        f.size = e.size;
        out.files_.push_back(std::move(f));
        out.crc_.push_back(e.crc);
    }
    out.start_.assign(out.files_.size(), 0);
    std::vector<std::uint64_t> copied(out.files_.size(), 0);
    // Where the bytes at a place in the archive went, and the file they were taken from.
    struct Taken {
        std::uint64_t start = 0;
        std::uint32_t file = 0;
    };
    std::map<std::pair<std::uint32_t, std::uint64_t>, Taken> taken;
    const VisitFile each = [&](const Entry &e, std::span<const std::byte> bytes,
                               Piece piece) -> std::expected<void, Error> {
        const auto n = place[static_cast<std::size_t>(&e - m.entries.data())];
        if (n == none) {
            return {};
        }
        if (progress != nullptr) {
            progress->add(bytes.size(), piece.last ? 1U : 0U);
        }
        copied[n] += bytes.size();
        if (bytes.empty()) {
            return {};
        }
        const auto [it, first] =
            taken.try_emplace({e.frame, e.frame_offset}, out.scratch_.size(), n);
        out.start_[n] = it->second.start;
        if (it->second.file != n) {
            return {}; // the same bytes as another file's
        }
        if (it->second.start + piece.offset != out.scratch_.size()) {
            return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
        }
        return out.scratch_.append(bytes);
    };
    if (!order.empty()) {
        auto decode = options;
        decode.counted = [&](const Entry &e) {
            return chosen[static_cast<std::size_t>(&e - m.entries.data())] != 0;
        };
        if (auto r = visit_files(from, each, stop, {}, frames, decode); !r) {
            return std::unexpected(r.error());
        }
    }
    if (auto r = out.scratch_.finish(); !r) {
        return std::unexpected(r.error());
    }
    for (std::size_t n = 0; n < copied.size(); ++n) {
        if (copied[n] != out.files_[n].size) {
            return std::unexpected(Error{ErrorCode::integrity_error, "copy out of step"});
        }
    }
    return out;
}

std::expected<bool, Error> SealedFiles::same(std::size_t i, std::size_t j) const {
    if (files_[i].size != files_[j].size || crc_[i] != crc_[j]) {
        return false;
    }
    if (files_[i].size == 0 || start_[i] == start_[j]) {
        return true;
    }
    std::vector<std::byte> a, b;
    try {
        const auto n =
            static_cast<std::size_t>(std::min<std::uint64_t>(files_[i].size, read_chunk));
        a.resize(n);
        b.resize(n);
        for (std::uint64_t at = 0; at < files_[i].size;) {
            const auto part =
                static_cast<std::size_t>(std::min<std::uint64_t>(files_[i].size - at, n));
            const auto mine = std::span{a}.first(part);
            const auto theirs = std::span{b}.first(part);
            if (auto r = scratch_.read(start_[i] + at, mine); !r) {
                return std::unexpected(r.error());
            }
            if (auto r = scratch_.read(start_[j] + at, theirs); !r) {
                return std::unexpected(r.error());
            }
            if (!std::ranges::equal(mine, theirs)) {
                return false;
            }
            at += part;
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
    }
    return true;
}

std::expected<std::uint32_t, Error> SealedFiles::append(std::size_t i, std::uint64_t offset,
                                                        std::uint64_t length,
                                                        std::optional<std::uint32_t> expected,
                                                        std::vector<std::byte> &joined) const {
    const auto size = files_[i].size;
    if (offset > size || length > size - offset) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "read outside the file"});
    }
    const auto at = joined.size();
    joined.resize(at + static_cast<std::size_t>(length));
    const auto target = std::span{joined}.subspan(at);
    if (auto r = scratch_.read(start_[i] + offset, target); !r) {
        return std::unexpected(r.error());
    }
    const auto crc = crc32c(target);
    if ((offset == 0 && length == size && crc != crc_[i]) || (expected && crc != *expected)) {
        return std::unexpected(scratch_damaged());
    }
    return crc;
}

// As TreeFiles does it, but nothing is kept: reading again costs little here.
std::expected<std::vector<std::uint8_t>, Error> SealedFiles::probe_store(const kind::Ruleset &rules,
                                                                         unsigned, std::uint64_t,
                                                                         std::stop_token stop) {
    const auto &budget = rules.budget();
    try {
        std::vector<std::uint8_t> flags(files_.size(), 0);
        std::vector<std::byte> head, tail;
        for (std::size_t i = 0; i < files_.size(); ++i) {
            if (stop.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "packing cancelled"});
            }
            const auto size = files_[i].size;
            if (size == 0) {
                continue;
            }
            head.resize(static_cast<std::size_t>(std::min<std::uint64_t>(size, budget.head)));
            tail.resize(static_cast<std::size_t>(std::min<std::uint64_t>(size, budget.tail)));
            if (auto r = scratch_.read(start_[i], head); !r) {
                return std::unexpected(r.error());
            }
            if (auto r = scratch_.read(start_[i] + size - tail.size(), tail); !r) {
                return std::unexpected(r.error());
            }
            std::optional<Error> failure;
            kind::Input input;
            input.head = head;
            input.tail = tail;
            input.size = size;
            input.read_at = [&](std::uint64_t offset, std::span<std::byte> to) {
                if (failure || offset > size || to.size() > size - offset) {
                    return false;
                }
                if (auto r = scratch_.read(start_[i] + offset, to); !r) {
                    failure = r.error();
                    return false;
                }
                return true;
            };
            const auto probed = rules.probe(input);
            if (failure) {
                return std::unexpected(*failure);
            }
            if (!probed) {
                return std::unexpected(probed.error());
            }
            flags[i] = probed->payload == kind::Payload::compressed && !probed->limited ? 1 : 0;
        }
        return flags;
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory probing inputs"});
    }
}
} // namespace seedarc::experimental::solid
