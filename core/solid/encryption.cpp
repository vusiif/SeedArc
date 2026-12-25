// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/encryption.hpp"

#include "filesystem/append_file.hpp"
#include "seedarc/crc32c.hpp"
#include "solid/append_marker.hpp"
#include "solid/copy_archive.hpp"
#include "solid/decode.hpp"
#include "solid/encryption_format.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/splice.hpp"
#include "solid/volumes.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <new>
#include <string>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
using Bytes = std::vector<std::byte>;
using View = std::span<const std::byte>;
using namespace sealed;
constexpr Tag check_tag{'S', 'A', 'R', 'C', 'C', 'H', 'K', '2'};
constexpr Tag key_tag{'S', 'A', 'R', 'C', 'K', 'E', 'Y', '2'};
constexpr std::uint16_t derivation_argon2id = 1;
constexpr std::uint16_t cipher_chacha20 = 1;
constexpr std::uint32_t mark_experimental = 1;
constexpr std::uint32_t mark_recovery = 2;
constexpr std::size_t salt_at = 32;
constexpr std::size_t check_at = 48;
constexpr std::size_t checked_head = 60; // of a segment head: what its key and CRC32C cover
constexpr std::size_t random_at = 32;
constexpr std::size_t max_password_bytes = 1024;
constexpr std::uint64_t blocks_at_once = 16; // 1 MiB
constexpr std::uint64_t most_bytes = std::uint64_t{1} << 62;

View bytes_of(const Tag &tag) { return std::as_bytes(std::span{tag}); }
void add(Bytes &out, View more) { out.insert(out.end(), more.begin(), more.end()); }
void add_zeros(Bytes &out, std::size_t n) { out.resize(out.size() + n); }

Error damaged(std::string_view what) {
    return {ErrorCode::integrity_error, "encrypted archive: " + std::string{what}};
}
Error bad(std::string_view what) {
    return {ErrorCode::malformed_archive, "encrypted archive: " + std::string{what}};
}
Error unsupported(std::string_view what) {
    return {ErrorCode::unsupported_feature, "encrypted archive: " + std::string{what}};
}
Error out_of_memory() {
    return {ErrorCode::resource_limit, "out of memory encrypting or decrypting the archive"};
}

codec::KeyedHash check_value(const codec::SecretKey &master, View parameters) {
    return codec::keyed_hash(
        master, {bytes_of(check_tag), header_v2_encrypted(), parameters.first(check_at)});
}

std::expected<Bytes, Error> read_exactly(const ReadAt &read, std::uint64_t offset,
                                         std::uint64_t size) {
    auto bytes = read(offset, size);
    if (bytes && bytes->size() != size) {
        return std::unexpected(bad("range outside the archive"));
    }
    return bytes;
}

} // namespace

bool sealed::has_tag(std::span<const std::byte> bytes, const Tag &tag) noexcept {
    return std::ranges::equal(bytes.first(tag.size()), bytes_of(tag));
}

std::array<std::byte, codec::nonce_bytes> sealed::nonce(std::uint64_t block, bool last) {
    std::array<std::byte, codec::nonce_bytes> out{};
    for (std::size_t i = 0; i < 8; ++i) {
        out[i] = static_cast<std::byte>((block >> (8 * i)) & 0xff);
    }
    out[8] = std::byte{last};
    return out;
}

std::expected<codec::SecretKey, Error>
sealed::segment_key(const codec::SecretKey &master, std::span<const std::byte> head,
                    std::span<const std::byte, segment_random_bytes> random_before) {
    return codec::derive_key(master, {bytes_of(key_tag), head.first(checked_head), random_before});
}

std::expected<codec::SecretKey, Error>
sealed::master_key(std::span<const std::byte, key_parameters_bytes> parameters, const KeyCost &cost,
                   std::string_view password) {
    if (auto r = check_password_length(password); !r) {
        return std::unexpected(r.error());
    }
    auto master = codec::argon2id(password, parameters.subspan<salt_at, codec::salt_bytes>(),
                                  cost.memory_kib, cost.passes);
    if (!master) {
        return std::unexpected(master.error());
    }
    if (!codec::equal_secret(check_value(*master, parameters),
                             parameters.subspan<check_at, sizeof(codec::KeyedHash)>())) {
        return std::unexpected(Error{ErrorCode::invalid_argument, std::string{wrong_password}});
    }
    return master;
}

std::expected<KeyCost, Error> sealed::read_parameters(std::span<const std::byte> bytes) {
    Reader r{bytes, key_parameters_bytes - 4};
    if (*r.get(4) != crc32c(bytes.first(key_parameters_bytes - 4))) {
        return std::unexpected(damaged("the key parameters are damaged"));
    }
    if (!has_tag(bytes, parameters_tag)) {
        return std::unexpected(bad("no key parameters"));
    }
    r.at = parameters_tag.size();
    const auto derivation = *r.get(2);
    const auto cipher = *r.get(2);
    const auto block = *r.get(4);
    KeyCost cost;
    cost.memory_kib = static_cast<std::uint32_t>(*r.get(4));
    cost.passes = static_cast<std::uint32_t>(*r.get(4));
    const auto lanes = *r.get(4);
    const auto zero = *r.get(4);
    if (derivation != derivation_argon2id || cipher != cipher_chacha20 || block != sealed_block ||
        lanes != 1 || zero != 0 ||
        std::ranges::any_of(bytes.subspan(80, 12), [](std::byte b) { return b != std::byte{0}; })) {
        return std::unexpected(unsupported("encrypted in a way this version does not know"));
    }
    if (cost.memory_kib < min_key_memory_kib || cost.memory_kib > max_key_memory_kib ||
        cost.passes < 1 || cost.passes > max_key_passes) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "encrypted archive: turning the password into the key would "
                                     "take memory or time outside this version's limits"});
    }
    return cost;
}

std::expected<EndMark, Error> sealed::read_end_mark(std::span<const std::byte> bytes) {
    if (!has_tag(bytes.subspan(end_tag_at), end_tag)) {
        return std::unexpected(damaged("no end mark where an addition should end"));
    }
    Reader r{bytes, 32};
    if (*r.get(4) != crc32c(bytes.first(32))) {
        return std::unexpected(damaged("an end mark is damaged"));
    }
    r.at = 0;
    EndMark out;
    out.own = *r.get(8);
    out.head_at = *r.get(8);
    out.sealed = *r.get(8);
    const auto flags = *r.get(4);
    if ((flags | mark_recovery) != (mark_experimental | mark_recovery) || *r.get(4) != 0) {
        return std::unexpected(unsupported("it uses features this version does not know"));
    }
    out.recovery = (flags & mark_recovery) != 0;
    return out;
}

std::expected<EncryptedArchive::Segment, Error>
sealed::read_segment_head(std::span<const std::byte> bytes) {
    Reader r{bytes, checked_head};
    if (*r.get(4) != crc32c(bytes.first(checked_head))) {
        return std::unexpected(damaged("the head of an addition is damaged"));
    }
    if (!has_tag(bytes, segment_tag)) {
        return std::unexpected(bad("no head where an addition should start"));
    }
    r.at = segment_tag.size();
    EncryptedArchive::Segment s;
    s.head_at = *r.get(8);
    s.number = static_cast<std::uint32_t>(*r.get(4));
    const auto kind = *r.get(1);
    const auto padding = *r.get(1);
    s.recovery.value = static_cast<std::uint16_t>(*r.get(2));
    s.recovery.volume_bytes = *r.get(8);
    r.at = random_at + segment_random_bytes;
    if (kind > static_cast<std::uint8_t>(Recovery::Kind::volumes) || padding > 1 ||
        (kind == 0 && (s.recovery.value != 0 || s.recovery.volume_bytes != 0)) || *r.get(4) != 0) {
        return std::unexpected(unsupported("an addition uses features this version does not know"));
    }
    s.recovery.kind = static_cast<Recovery::Kind>(kind);
    s.padded = padding == 1;
    std::ranges::copy(bytes.subspan(random_at, s.random.size()), s.random.begin());
    std::ranges::copy(bytes.first(s.head.size()), s.head.begin());
    return s;
}

std::optional<std::uint64_t> sealed::padding_in(std::uint64_t sealed, bool padded,
                                                std::span<const std::byte, pad_field> field) {
    Reader r{field};
    const auto zeros = *r.get(static_cast<int>(pad_field));
    const auto most = sealed - pad_field - 1; // an addition is not empty
    if (zeros > most || (padded ? padded_length(sealed - zeros) != sealed : zeros != 0)) {
        return std::nullopt;
    }
    return zeros;
}

std::uint64_t padded_length(std::uint64_t length) noexcept {
    if (length <= sealed_block) {
        return sealed_block;
    }
    const auto e = std::bit_width(length) - 1;
    const auto s = std::bit_width(static_cast<unsigned>(e));
    const auto step = std::uint64_t{1} << (e - s);
    return (length + step - 1) / step * step;
}

std::expected<void, Error> check_password_length(std::string_view password) {
    if (password.empty() || password.size() > max_password_bytes) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "a password has 1 to 1024 bytes (as UTF-8)"});
    }
    return {};
}

// ---- writing --------------------------------------------------------------------------------
std::expected<Encryptor, Error> Encryptor::make(Append out, std::string_view password,
                                                const KeyCost &cost, RandomBytes random) {
    if (auto r = check_password_length(password); !r) {
        return std::unexpected(r.error());
    }
    std::array<std::byte, codec::salt_bytes> salt{};
    if (auto r = random(salt); !r) {
        return std::unexpected(r.error());
    }
    auto master = codec::argon2id(password, salt, cost.memory_kib, cost.passes);
    if (!master) {
        return std::unexpected(master.error());
    }
    Encryptor e{std::move(out), std::move(random), std::move(*master)};
    auto &p = e.parameters_;
    add(p, bytes_of(parameters_tag));
    put(p, derivation_argon2id, 2);
    put(p, cipher_chacha20, 2);
    put(p, sealed_block, 4);
    put(p, cost.memory_kib, 4);
    put(p, cost.passes, 4);
    put(p, 1, 4);
    put(p, 0, 4);
    add(p, salt);
    add(p, check_value(e.master_, p));
    add_zeros(p, 12);
    put(p, crc32c(p), 4);
    if (const auto r = read_parameters(p); !r) { // what no reader would take is not written
        return std::unexpected(r.error());
    }
    if (auto r = e.put_out(header_v2_encrypted()); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = e.put_out(p); !r) {
        return std::unexpected(r.error());
    }
    return e;
}

std::expected<void, Error> Encryptor::put_out(std::span<const std::byte> bytes) {
    auto r = out_(bytes);
    if (r) {
        written_ += bytes.size();
    }
    return r;
}

std::expected<void, Error> Encryptor::begin_addition(bool padded, const RecoverySetting &recovery) {
    if (key_ || additions_ >= max_generations) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "too many additions for one archive, or one inside another"});
    }
    if (recovery.kind != Recovery::Kind::none) {
        if (const auto possible = recovery_layout(recovery, 0, 1); !possible) {
            return std::unexpected(possible.error());
        }
    }
    std::array<std::byte, segment_random_bytes> random{};
    if (auto r = random_(random); !r) {
        return r;
    }
    head_.clear();
    head_at_ = written_;
    add(head_, bytes_of(segment_tag));
    put(head_, head_at_, 8);
    put(head_, additions_, 4);
    put(head_, static_cast<std::uint8_t>(recovery.kind), 1);
    put(head_, padded ? 1 : 0, 1);
    put(head_, recovery.value, 2);
    put(head_, recovery.volume_bytes, 8);
    add(head_, random);
    put(head_, 0, 4);
    auto key = segment_key(master_, head_, last_random_);
    if (!key) {
        return std::unexpected(key.error());
    }
    put(head_, crc32c(head_), 4);
    key_ = std::move(*key);
    last_random_ = random;
    padded_ = padded;
    recovery_ = recovery;
    length_ = 0;
    next_block_ = 0;
    block_.clear();
    block_.reserve(sealed_block);
    return put_out(head_);
}

std::expected<void, Error> Encryptor::seal_block(bool last) {
    sealed_.resize(block_.size() + codec::seal_bytes);
    const auto number = next_block_++; // used up, whatever happens to the block from here on
    codec::seal(sealed_, block_, nonce(number, last), *key_);
    block_.clear();
    return put_out(sealed_);
}

std::expected<void, Error> Encryptor::append(std::span<const std::byte> bytes) {
    if (!key_) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "no addition was begun"});
    }
    length_ += bytes.size();
    while (!bytes.empty()) {
        if (block_.size() == sealed_block) { // more follows, so this is not the last block
            if (auto r = seal_block(false); !r) {
                return r;
            }
        }
        const auto part = bytes.first(std::min(bytes.size(), sealed_block - block_.size()));
        add(block_, part);
        bytes = bytes.subspan(part.size());
    }
    return {};
}

Bytes Encryptor::copy_of_head() const {
    Bytes out = parameters_;
    add(out, head_);
    return out;
}

std::expected<void, Error> Encryptor::end_addition(const BeforeMark &before_mark) {
    if (!key_ || length_ == 0 || length_ > most_bytes) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "an addition cannot be empty or this large"});
    }
    const auto content = length_ + pad_field;
    const auto sealed = padded_ ? padded_length(content) : content;
    const auto zeros = sealed - content;
    const Bytes nothing(static_cast<std::size_t>(std::min<std::uint64_t>(zeros, sealed_block)));
    for (auto left = zeros; left != 0;) {
        const auto n = std::min<std::uint64_t>(left, nothing.size());
        if (auto r = append(std::span{nothing}.first(static_cast<std::size_t>(n))); !r) {
            return r;
        }
        left -= n;
    }
    Bytes field;
    put(field, zeros, static_cast<int>(pad_field));
    if (auto r = append(field); !r) {
        return r;
    }
    if (auto r = seal_block(true); !r) {
        return r;
    }
    key_.reset();
    if (auto r = put_out(copy_of_head()); !r) {
        return r;
    }
    OuterEnd end;
    if (recovery_.kind != Recovery::Kind::none) {
        const auto start = additions_ == 0 ? 0 : head_at_;
        const auto l = recovery_layout(recovery_, start, written_ - start);
        if (!l) {
            return std::unexpected(l.error());
        }
        end.recovery = *l;
        written_ += l->segment_bytes(); // before_mark writes it
    }
    Bytes mark;
    put(mark, written_, 8);
    put(mark, head_at_, 8);
    put(mark, sealed, 8);
    put(mark, mark_experimental | (end.recovery ? mark_recovery : 0), 4);
    put(mark, 0, 4);
    put(mark, crc32c(mark), 4);
    add(mark, bytes_of(end_tag));
    std::ranges::copy(mark, end.mark.begin());
    if (before_mark) {
        if (auto r = before_mark(end); !r) {
            return r;
        }
    } else if (end.recovery) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "nobody writes recovery data"});
    }
    ++additions_;
    return put_out(mark);
}

// ---- reading --------------------------------------------------------------------------------
codec::Sha256Digest head_digest(std::span<const std::byte> head) noexcept {
    return codec::sha256({head});
}

std::uint64_t EncryptedArchive::Segment::end() const noexcept {
    return head_at + segment_head_bytes + sealed_bytes(sealed) + segment_copy_bytes +
           recovery_bytes + end_mark_bytes;
}

std::expected<RecoveryLayout, Error> EncryptedArchive::Segment::layout() const {
    const auto from = head_at == first_segment ? 0 : head_at; // the header belongs to addition 0
    return recovery_layout(recovery, from,
                           head_at + segment_head_bytes + sealed_bytes(sealed) +
                               segment_copy_bytes - from);
}

ArchiveOutline EncryptedArchive::outline() const {
    ArchiveOutline out;
    out.identity.assign(parameters_.begin(), parameters_.end());
    const auto &head = segments_.front().head;
    out.identity.insert(out.identity.end(), head.begin(), head.end());
    for (const auto &s : segments_) {
        out.ends.push_back(s.end());
    }
    return out;
}

std::expected<void, Error> EncryptedArchive::check_recovery(const std::stop_token &stop) const {
    for (const auto &s : segments_) {
        if (s.recovery_bytes == 0) {
            continue;
        }
        const auto l = s.layout();
        if (!l) {
            return std::unexpected(l.error());
        }
        if (auto r = solid::check_recovery(read_, *l, stop); !r) {
            return r;
        }
    }
    return {};
}

std::expected<EncryptedArchive, Error> EncryptedArchive::open(ReadAt read, std::uint64_t size) {
    constexpr auto least =
        segment_head_bytes + sealed_bytes(pad_field + 1) + segment_copy_bytes + end_mark_bytes;
    if (size < first_segment + least || size > most_bytes) {
        return std::unexpected(bad("too short, or too long"));
    }
    const auto front = read_exactly(read, 0, first_segment);
    if (!front) {
        return std::unexpected(front.error());
    }
    const View bytes{*front};
    if (!std::ranges::equal(bytes.first(header_bytes), header_v2_encrypted())) {
        return std::unexpected(unsupported("unsupported or damaged header"));
    }
    const auto parameters = bytes.subspan(header_bytes);
    const auto cost = read_parameters(parameters);
    if (!cost) {
        return std::unexpected(cost.error());
    }
    EncryptedArchive a;
    a.read_ = std::move(read);
    a.cost_ = *cost;
    a.file_bytes_ = size;
    std::ranges::copy(parameters, a.parameters_.begin());
    // From the end: every end mark says where its addition starts, where the one before ends.
    for (auto end = size; end != first_segment;) {
        if (a.segments_.size() == max_generations) {
            return std::unexpected(Error{ErrorCode::resource_limit,
                                         "encrypted archive: more additions than an archive can "
                                         "have"});
        }
        if (end < first_segment + least) {
            return std::unexpected(bad("bytes that belong to no addition"));
        }
        const auto mark_at = end - end_mark_bytes;
        const auto mark_bytes = read_exactly(a.read_, mark_at, end_mark_bytes);
        if (!mark_bytes) {
            return std::unexpected(mark_bytes.error());
        }
        const auto mark = read_end_mark(*mark_bytes);
        if (!mark) {
            return std::unexpected(mark.error());
        }
        if (mark->own != mark_at) {
            return std::unexpected(bad("an end mark is out of place"));
        }
        // Both below 2^62, so nothing here can wrap around.
        if (mark->head_at < first_segment || mark->head_at >= end || mark->sealed <= pad_field ||
            mark->sealed > end) {
            return std::unexpected(bad("the lengths of an addition do not fit"));
        }
        const auto copy_at = mark->head_at + segment_head_bytes + sealed_bytes(mark->sealed);
        const auto copy_end = copy_at + segment_copy_bytes;
        if (mark->recovery ? copy_end >= mark_at : copy_end != mark_at) {
            return std::unexpected(bad("the lengths of an addition do not fit"));
        }
        const auto head = read_exactly(a.read_, mark->head_at, segment_head_bytes);
        if (!head) {
            return std::unexpected(head.error());
        }
        auto s = read_segment_head(*head);
        if (!s) {
            return std::unexpected(s.error());
        }
        if (s->head_at != mark->head_at) {
            return std::unexpected(bad("the head of an addition is out of place"));
        }
        if ((s->recovery.kind != Recovery::Kind::none) != mark->recovery) {
            return std::unexpected(bad("an addition's head and end mark differ about recovery "
                                       "data"));
        }
        s->sealed = mark->sealed;
        s->recovery_bytes = mark_at - copy_end;
        if (mark->recovery) {
            const auto l = s->layout();
            if (!l) {
                return std::unexpected(l.error());
            }
            if (l->segment_bytes() != s->recovery_bytes) {
                return std::unexpected(bad("recovery data of another length than its setting "
                                           "gives"));
            }
        }
        if (s->padded && padded_length(s->sealed) != s->sealed) {
            return std::unexpected(bad("a padded length that padding never gives"));
        }
        const auto copy = read_exactly(a.read_, copy_at, segment_copy_bytes);
        if (!copy) {
            return std::unexpected(copy.error());
        }
        if (!std::ranges::equal(std::span{*copy}.first(key_parameters_bytes), a.parameters_) ||
            !std::ranges::equal(std::span{*copy}.subspan(key_parameters_bytes), *head)) {
            return std::unexpected(damaged("the copy of the key parameters or of an addition's "
                                           "head is not like the original"));
        }
        a.segments_.push_back(*s);
        end = mark->head_at;
    }
    std::ranges::reverse(a.segments_);
    for (std::size_t i = 0; i < a.segments_.size(); ++i) {
        if (a.segments_[i].number != i) {
            return std::unexpected(bad("the additions are not in order"));
        }
    }
    return a;
}

std::expected<void, Error> EncryptedArchive::unlock(std::string_view password) {
    auto master = master_key(parameters_, cost_, password);
    if (!master) {
        return std::unexpected(master.error());
    }
    master_ = std::move(*master);
    key_.reset();
    block_.clear();
    std::uint64_t start = 0;
    for (std::size_t i = 0; i < segments_.size(); ++i) {
        auto &s = segments_[i];
        std::array<std::byte, pad_field> field{};
        if (auto r = read_sealed(i, s.sealed - pad_field, field); !r) {
            return r;
        }
        const auto zeros = padding_in(s.sealed, s.padded, field);
        if (!zeros) {
            return std::unexpected(bad("an addition has the wrong amount of padding"));
        }
        s.start = start;
        s.length = s.sealed - pad_field - *zeros;
        start += s.length;
    }
    size_ = start;
    return {};
}

std::expected<void, Error> EncryptedArchive::use_key(std::size_t s) {
    if (key_ && key_of_ == s) {
        return {};
    }
    const std::array<std::byte, segment_random_bytes> none{};
    auto key = segment_key(*master_, segments_[s].head, s == 0 ? none : segments_[s - 1].random);
    if (!key) {
        return std::unexpected(key.error());
    }
    key_ = std::move(*key);
    key_of_ = s;
    return {};
}

std::expected<void, Error> EncryptedArchive::read_sealed(std::size_t s, std::uint64_t offset,
                                                         std::span<std::byte> to) {
    const auto &segment = segments_[s];
    const auto blocks = blocks_of(segment.sealed);
    const auto length_of = [&](std::uint64_t block) {
        return static_cast<std::size_t>(block + 1 == blocks ? segment.sealed - block * sealed_block
                                                            : sealed_block);
    };
    while (!to.empty()) {
        auto block = offset / sealed_block;
        auto inside = static_cast<std::size_t>(offset % sealed_block);
        if (!block_.empty() && block_segment_ == s && block_number_ == block) {
            const auto part = std::span{block_}.subspan(inside);
            const auto n = std::min(part.size(), to.size());
            std::ranges::copy(part.first(n), to.begin());
            to = to.subspan(n);
            offset += n;
            continue;
        }
        if (auto r = use_key(s); !r) {
            return r;
        }
        const auto count =
            std::min(blocks_at_once, (offset + to.size() - 1) / sealed_block - block + 1);
        const auto stored = (count - 1) * stride + length_of(block + count - 1) + codec::seal_bytes;
        const auto bytes =
            read_exactly(read_, segment.head_at + segment_head_bytes + block * stride, stored);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        for (std::uint64_t i = 0; i < count; ++i, ++block) {
            const auto length = length_of(block);
            const auto sealed = std::span{*bytes}.subspan(static_cast<std::size_t>(i * stride),
                                                          length + codec::seal_bytes);
            const bool whole = inside == 0 && to.size() >= length;
            if (!whole) {
                block_.resize(length);
                block_segment_ = s;
                block_number_ = block;
            }
            const auto plain = whole ? to.first(length) : std::span{block_};
            if (!codec::unseal(plain, sealed, nonce(block, block + 1 == blocks), *key_)) {
                block_.clear();
                return std::unexpected(damaged("addition " + std::to_string(s) +
                                               " is damaged or was changed (block " +
                                               std::to_string(block) + ")"));
            }
            const auto n = std::min(length - inside, to.size());
            if (!whole) {
                std::ranges::copy(plain.subspan(inside, n), to.begin());
            }
            to = to.subspan(n);
            offset += n;
            inside = 0;
        }
    }
    return {};
}

std::expected<std::vector<std::byte>, Error> EncryptedArchive::read(std::uint64_t offset,
                                                                    std::uint64_t size) {
    if (offset > size_ || size > size_ - offset) {
        return std::unexpected(bad("range outside the archive"));
    }
    Bytes out(static_cast<std::size_t>(size));
    auto s = static_cast<std::size_t>(
        std::ranges::upper_bound(segments_, offset, {}, &Segment::start) - segments_.begin() - 1);
    for (std::span rest{out}; !rest.empty(); ++s) {
        const auto from = offset - segments_[s].start;
        const auto part = rest.first(static_cast<std::size_t>(
            std::min<std::uint64_t>(rest.size(), segments_[s].length - from)));
        if (auto r = read_sealed(s, from, part); !r) {
            return std::unexpected(r.error());
        }
        rest = rest.subspan(part.size());
        offset += part.size();
    }
    return out;
}

std::expected<void, Error> EncryptedArchive::check(const Index &index) const {
    if (index.format != format_version_2 || index.additions.size() != segments_.size()) {
        return std::unexpected(bad("its additions are not those of the archive in it"));
    }
    for (std::size_t g = 0; g < segments_.size(); ++g) {
        const auto &s = segments_[g];
        const auto &a = index.additions[g];
        if (a.recovery.kind != Recovery::Kind::none ||
            s.start != (g == 0 ? 0 : index.generations[g].record_offset) ||
            s.start + s.length != addition_end(a)) {
            return std::unexpected(bad("its additions are not those of the archive in it"));
        }
    }
    return {};
}

std::expected<Encryptor, Error> EncryptedArchive::continue_with(Encryptor::Append out,
                                                                RandomBytes random) const {
    auto master = master_->copy();
    if (!master) {
        return std::unexpected(master.error());
    }
    Encryptor e{std::move(out), std::move(random), std::move(*master)};
    e.parameters_.assign(parameters_.begin(), parameters_.end());
    e.written_ = file_bytes_;
    e.additions_ = static_cast<std::uint32_t>(segments_.size());
    e.last_random_ = segments_.back().random;
    return e;
}

std::expected<void, Error> EncryptedArchive::check_padding(const std::stop_token &stop) {
    Bytes buffer(static_cast<std::size_t>(blocks_at_once * sealed_block));
    for (std::size_t i = 0; i < segments_.size(); ++i) {
        const auto end = segments_[i].sealed - pad_field;
        for (auto at = segments_[i].length; at < end;) {
            if (stop.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "decrypting cancelled"});
            }
            const auto part = std::span{buffer}.first(
                static_cast<std::size_t>(std::min<std::uint64_t>(end - at, buffer.size())));
            if (auto r = read_sealed(i, at, part); !r) {
                return r;
            }
            if (std::ranges::any_of(part, [](std::byte b) { return b != std::byte{0}; })) {
                return std::unexpected(bad("padding that is not zeros"));
            }
            at += part.size();
        }
    }
    return {};
}

// ---- the archive in it ----------------------------------------------------------------------
namespace {
using Locked = std::shared_ptr<OpenedArchive::Locked>;

std::expected<OpenedArchive, Error> open_locked(Locked locked, std::string_view password) {
    auto &e = locked->archive;
    if (auto r = e.unlock(password); !r) {
        return std::unexpected(r.error());
    }
    auto a = open_archive_read(
        [locked](std::uint64_t offset, std::uint64_t bytes) {
            return locked->archive.read(offset, bytes);
        },
        e.size());
    if (!a) {
        return std::unexpected(a.error());
    }
    if (auto r = e.check(a->index); !r) {
        return std::unexpected(r.error());
    }
    for (std::size_t g = 0; g < a->index.additions.size(); ++g) {
        a->index.additions[g].recovery = e.segments()[g].recovery;
    }
    a->unfinished = locked->unfinished;
    const auto size = locked->size;
    return OpenedArchive{std::move(*a), std::move(locked), size};
}

// The encrypted archive in the first `size` bytes of `outer`.
std::expected<Locked, Error> lock_around(ArchiveFile outer, std::uint64_t size) {
    if (size > outer.size) {
        return std::unexpected(bad("shorter than before the append"));
    }
    auto locked = std::make_shared<OpenedArchive::Locked>();
    locked->outer = std::move(outer);
    locked->size = size;
    auto e = EncryptedArchive::open(reader_of(locked->outer), size);
    if (!e) {
        return std::unexpected(e.error());
    }
    if (locked->outer.volumes) {
        if (auto r = locked->outer.volumes->check(e->outline()); !r) {
            return std::unexpected(r.error());
        }
    }
    locked->archive = std::move(*e);
    return locked;
}

// The archive before an append in place that was not finished, if the marker beside it says so and
// the archive up to there is the one it names; else null.
Locked before_append(const std::filesystem::path &path, bool volumes) {
    const auto marker = volumes ? read_volume_marker(path) : read_marker(path);
    if (!marker || !*marker) {
        return nullptr;
    }
    const auto &m = **marker;
    const auto id = internal::AppendFile::identity_of(volumes ? volume_path(path, 1) : path);
    if (!id || *id != m.archive) {
        return nullptr;
    }
    auto outer = open_outer(path, volumes ? std::optional{m.volumes} : std::nullopt);
    if (!outer) {
        return nullptr;
    }
    const auto encrypted = holds_encrypted(*outer);
    if (!encrypted || !*encrypted || (volumes && outer->size != m.size)) {
        return nullptr;
    }
    const auto all = outer->size;
    const auto locked = lock_around(std::move(*outer), m.size);
    if (!locked || head_digest((*locked)->archive.segments().back().head) != m.fingerprint) {
        return nullptr;
    }
    (*locked)->unfinished =
        volumes ? (*locked)->outer.volumes->newer_bytes() : all - (*locked)->size;
    return *locked;
}

bool is_damage(const Error &e) {
    return e.code == ErrorCode::malformed_archive || e.code == ErrorCode::integrity_error;
}

// Once `plain` says why this is no archive that is not encrypted.
std::expected<AnyArchive, Error> open_outside(const std::filesystem::path &path, Error plain,
                                              std::optional<std::uint32_t> count, bool markers) {
    const bool volumes = is_in_volumes(path);
    if (plain.code != ErrorCode::unsupported_feature && !volumes) {
        return std::unexpected(std::move(plain));
    }
    auto outer = open_outer(path, count);
    std::expected<Locked, Error> r = std::unexpected(plain);
    if (outer) {
        const auto encrypted = holds_encrypted(*outer);
        if (!encrypted || !*encrypted) {
            return std::unexpected(std::move(plain));
        }
        const auto size = outer->size;
        r = lock_around(std::move(*outer), size);
    }
    if (!r && markers && is_damage(r.error())) {
        if (auto before = before_append(path, volumes)) {
            r = std::move(before);
        }
    }
    return r ? std::expected<AnyArchive, Error>{AnyArchive{std::nullopt, std::move(*r)}}
             : std::unexpected(r.error());
}
} // namespace

std::expected<void, Error> check_encryption_options(bool encrypted,
                                                    const std::optional<std::string> &password,
                                                    std::optional<bool> padding) {
    if (!encrypted && (password || padding)) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "the archive is not encrypted, so a password and padding do "
                                     "not apply (seedarc encrypt makes an encrypted one)"});
    }
    return {};
}

std::expected<OpenedArchive, Error> open_sealed(ReadAt read, std::uint64_t size,
                                                std::string_view password) {
    auto e = EncryptedArchive::open(std::move(read), size);
    if (!e) {
        return std::unexpected(e.error());
    }
    return open_locked(std::make_shared<OpenedArchive::Locked>(ArchiveFile{}, std::move(*e), size),
                       password);
}

std::expected<AnyArchive, Error> open_any(const std::filesystem::path &path) {
    try {
        // First as any other archive: one that is not encrypted is read exactly as ever.
        auto a = open_archive(path);
        return a ? std::expected<AnyArchive, Error>{AnyArchive{std::move(*a), nullptr}}
                 : open_outside(path, a.error(), std::nullopt, true);
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}

std::expected<AnyArchive, Error> open_any_volumes(const std::filesystem::path &path,
                                                  std::optional<std::uint32_t> count) {
    try {
        auto a = open_volumes(path, count);
        return a ? std::expected<AnyArchive, Error>{AnyArchive{std::move(*a), nullptr}}
                 : open_outside(path, a.error(), count, false);
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}

std::expected<OpenedArchive, Error> open_any_with(AnyArchive archive,
                                                  const std::optional<std::string> &password) {
    if (archive.plain) {
        const auto size = archive.plain->size;
        return OpenedArchive{std::move(*archive.plain), nullptr, size};
    }
    if (!password) {
        return std::unexpected(Error{ErrorCode::invalid_argument, std::string{password_needed}});
    }
    try {
        return open_locked(std::move(archive.locked), *password);
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}

std::expected<OpenedArchive, Error> open_with_password(const std::filesystem::path &path,
                                                       const std::optional<std::string> &password) {
    auto a = open_any(path);
    return a ? open_any_with(std::move(*a), password) : std::unexpected(a.error());
}

// ---- the commands ---------------------------------------------------------------------------
namespace {
bool has_recovery(const Index &index) {
    return std::ranges::any_of(
        index.additions, [](const Addition &a) { return a.recovery.kind != Recovery::Kind::none; });
}

// Seals the plain archive's bytes, addition by addition. For archives without recovery data: with
// it the archive inside is another one, without its settings.
std::expected<void, Error> seal_all(OpenedArchive &from, Encryptor &to, std::optional<bool> padding,
                                    ProgressReporter &progress, const std::stop_token &stop) {
    const auto &additions = from.file.index.additions;
    std::size_t g = 0;
    std::uint64_t at = 0;
    bool begun = false;
    const auto append = [&](View bytes) -> std::expected<void, Error> {
        while (!bytes.empty()) {
            if (!begun) {
                const bool before = from.locked && from.locked->archive.segments()[g].padded;
                if (auto r = to.begin_addition(padding.value_or(before)); !r) {
                    return r;
                }
                begun = true;
            }
            const auto end = addition_end(additions[g]);
            const auto part = bytes.first(
                static_cast<std::size_t>(std::min<std::uint64_t>(bytes.size(), end - at)));
            if (auto r = to.append(part); !r) {
                return r;
            }
            at += part.size();
            bytes = bytes.subspan(part.size());
            if (at == end) {
                if (auto r = to.end_addition(); !r) {
                    return r;
                }
                ++g;
                begun = false;
            }
        }
        return {};
    };
    return copy_archive_bytes(from.file, append, progress, stop);
}
} // namespace

std::expected<EncryptSummary, Error>
encrypt_archive_with(const std::filesystem::path &archive, const std::filesystem::path &output,
                     std::string_view new_password, const EncryptOptions &options,
                     const EncryptWith &with, std::stop_token stop) {
    try {
        if (auto r = check_password_length(new_password); !r) {
            return std::unexpected(r.error());
        }
        auto from = open_with_password(archive, options.password);
        if (!from) {
            return std::unexpected(from.error());
        }
        const auto &index = from->file.index;
        if (index.format != format_version_2) {
            return std::unexpected(Error{ErrorCode::unsupported_feature,
                                         "only archives of format version 2 can be encrypted"});
        }
        if (has_recovery(index)) {
            const auto bytes = from->file.size, unfinished = from->file.unfinished;
            const bool locked = from->locked != nullptr;
            const std::optional<std::string> none;
            from = std::unexpected(Error{}); // closed: it is opened again
            const auto r =
                reseal_archive(archive, output, locked ? options.password : none,
                               {new_password, options.padding, with}, options.on_progress, stop);
            if (!r) {
                return std::unexpected(r.error());
            }
            return EncryptSummary{r->archive_bytes, bytes, unfinished};
        }
        auto out = ArchiveOutput::begin(output, std::nullopt, format_version_2);
        if (!out) {
            return std::unexpected(out.error());
        }
        ProgressReporter progress{options.on_progress};
        progress.begin(ProgressPhase::encoding, from->file.size);
        auto to = Encryptor::make([&out](View bytes) { return out->append(bytes); }, new_password,
                                  with.cost, with.random);
        if (!to) {
            return std::unexpected(to.error());
        }
        if (auto r = seal_all(*from, *to, options.padding, progress, stop); !r) {
            return std::unexpected(r.error());
        }
        progress.end();
        progress.begin(ProgressPhase::checking, out->bytes_written());
        // What was written, opened as any reader does, before it gets its name.
        const auto written = open_sealed(
            [&out](std::uint64_t offset, std::uint64_t size) { return out->read(offset, size); },
            out->bytes_written(), new_password);
        if (!written) {
            return std::unexpected(written.error());
        }
        if (written->file.index != index) {
            return std::unexpected(
                damaged("what was written is not the archive that was to be encrypted"));
        }
        if (auto r = out->commit(index, {}, stop); !r) {
            return std::unexpected(r.error());
        }
        progress.end();
        return EncryptSummary{out->bytes_written(), from->file.size, from->file.unfinished};
    } catch (const std::bad_alloc &) {
        return std::unexpected(out_of_memory());
    }
}
} // namespace seedarc::experimental::solid

namespace seedarc::experimental {
std::expected<bool, Error> is_encrypted_archive(const std::filesystem::path &archive) {
    auto file = solid::open_outer(archive);
    if (file) {
        return solid::holds_encrypted(*file);
    }
    // Volumes of an append that was not finished: read only with its marker.
    const auto a = solid::open_any(archive);
    return a ? std::expected<bool, Error>{a->locked != nullptr} : std::unexpected(file.error());
}

std::expected<void, Error> check_archive_password(const std::filesystem::path &archive,
                                                  const std::optional<std::string> &password) {
    const auto a = solid::open_with_password(archive, password);
    return a ? std::expected<void, Error>{} : std::unexpected(a.error());
}

std::expected<EncryptSummary, Error> encrypt_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &output,
                                                     std::string_view new_password,
                                                     const EncryptOptions &options,
                                                     std::stop_token stop) {
    return solid::encrypt_archive_with(archive, output, new_password, options, {}, std::move(stop));
}

std::expected<EncryptSummary, Error> decrypt_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &output,
                                                     const std::optional<std::string> &password,
                                                     const ProgressCallback &on_progress,
                                                     std::stop_token stop) {
    try {
        auto from = solid::open_with_password(archive, password);
        if (!from) {
            return std::unexpected(from.error());
        }
        if (!from->locked) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "the archive is not encrypted"});
        }
        if (auto r = from->locked->archive.check_padding(stop); !r) {
            return std::unexpected(r.error());
        }
        if (solid::has_recovery(from->file.index)) { // the plain archive has recovery data again
            from = std::unexpected(Error{});
            const auto r = solid::reseal_archive(archive, output, password, {}, on_progress, stop);
            if (!r) {
                return std::unexpected(r.error());
            }
            return EncryptSummary{r->archive_bytes, r->archive_bytes, 0};
        }
        auto out = solid::ArchiveOutput::begin(output, std::nullopt, solid::format_version_2);
        if (!out) {
            return std::unexpected(out.error());
        }
        solid::ProgressReporter progress{on_progress};
        progress.begin(ProgressPhase::decoding, from->file.size);
        if (auto r = solid::copy_archive_bytes(
                from->file, [&out](std::span<const std::byte> bytes) { return out->append(bytes); },
                progress, stop);
            !r) {
            return std::unexpected(r.error());
        }
        progress.end();
        progress.begin(ProgressPhase::checking, from->file.size);
        if (auto r = out->commit(from->file.index, {}, stop); !r) {
            return std::unexpected(r.error());
        }
        progress.end();
        return EncryptSummary{out->bytes_written(), from->file.size, 0};
    } catch (const std::bad_alloc &) {
        return std::unexpected(solid::out_of_memory());
    }
}
} // namespace seedarc::experimental
