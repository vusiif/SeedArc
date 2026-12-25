// SPDX-License-Identifier: GPL-3.0-or-later
// Encrypted archives (ADR-0034): encrypt and decrypt give back the same bytes; no key
// and random number are used twice; whatever is changed, moved, cut or put in is refused
// (solid_encryption_write_tests.cpp has the commands that write, solid_encryption_outer_tests.cpp
// recovery data and volumes). forge() below writes the format a second time, from the ADR, so
// that archives can be made that are sealed properly and wrong inside.
#include "codec/crypto.hpp"
#include "codec/sha256.hpp"
#include "seedarc/foreign_archive.hpp"
#include "solid/encryption.hpp"
#include "solid/pack.hpp"
#include "solid/volumes.hpp"
#include "solid_test_support.hpp"

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
using solid::EncryptedArchive;
using Bytes = std::vector<std::byte>;
using View = std::span<const std::byte>;
constexpr solid::KeyCost cheap{solid::min_key_memory_kib, 1};
constexpr std::string_view secret = "correct horse \xe7\x94\xb5\xe6\xb1\xa0";
constexpr std::size_t front_bytes = 128;
constexpr std::size_t end_bytes = solid::segment_copy_bytes + solid::end_mark_bytes;

template <class T> std::string message(const std::expected<T, seedarc::Error> &r) {
    return r ? "success" : r.error().message;
}
template <class T>
bool ok(const std::expected<T, seedarc::Error> &r, const std::string &description) {
    check(r.has_value(), description + " (got " + message(r) + ")");
    return r.has_value();
}

// The same "random" numbers in every run, never the same twice in one.
solid::RandomBytes counted(std::uint8_t start) {
    return [next = std::uint32_t{start}
                   << 16](std::span<std::byte> to) mutable -> std::expected<void, seedarc::Error> {
        Bytes seed;
        solid::put(seed, next++, 4);
        const auto digest = codec::sha256({seed});
        std::ranges::copy(std::span{digest}.first(to.size()), to.begin());
        return {};
    };
}

solid::ReadAt reader(const Bytes &bytes) {
    return [&bytes](std::uint64_t offset,
                    std::uint64_t size) -> std::expected<Bytes, seedarc::Error> {
        if (offset > bytes.size() || size > bytes.size() - offset) {
            return std::unexpected(seedarc::Error{ErrorCode::io_error, "outside the test's bytes"});
        }
        const auto part = std::span{bytes}.subspan(static_cast<std::size_t>(offset),
                                                   static_cast<std::size_t>(size));
        return Bytes{part.begin(), part.end()};
    };
}
Bytes load(const fs::path &path) {
    const auto chars = read_all(path);
    const auto bytes = std::as_bytes(std::span{chars});
    return {bytes.begin(), bytes.end()};
}
void save(const fs::path &path, const Bytes &bytes) {
    std::vector<char> out(bytes.size());
    std::ranges::transform(bytes, out.begin(), [](std::byte b) { return static_cast<char>(b); });
    write_all(path, out);
}
Bytes pattern(std::size_t size, std::uint64_t seed) {
    const auto chars = noise(size, seed);
    const auto bytes = std::as_bytes(std::span{chars});
    return {bytes.begin(), bytes.end()};
}

// All of the plain archive, or why not.
std::expected<Bytes, seedarc::Error> open_all(const Bytes &bytes, std::string_view password) {
    auto a = EncryptedArchive::open(reader(bytes), bytes.size());
    if (!a) {
        return std::unexpected(a.error());
    }
    if (auto r = a->unlock(password); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = a->check_padding({}); !r) {
        return std::unexpected(r.error());
    }
    return a->read(0, a->size());
}

struct Part {
    Bytes plain;
    bool padded = false;
};
std::expected<Bytes, seedarc::Error> encrypt_parts(const std::vector<Part> &parts,
                                                   const solid::RandomBytes &random,
                                                   std::size_t piece = 100'000) {
    Bytes out;
    auto e = solid::Encryptor::make(
        [&out](View bytes) -> std::expected<void, seedarc::Error> {
            out.insert(out.end(), bytes.begin(), bytes.end());
            return {};
        },
        secret, cheap, random);
    if (!e) {
        return std::unexpected(e.error());
    }
    for (const auto &p : parts) {
        if (auto r = e->begin_addition(p.padded); !r) {
            return std::unexpected(r.error());
        }
        for (View rest{p.plain}; !rest.empty();) {
            const auto n = std::min(piece, rest.size());
            if (auto r = e->append(rest.first(n)); !r) {
                return std::unexpected(r.error());
            }
            rest = rest.subspan(n);
        }
        if (auto r = e->end_addition(); !r) {
            return std::unexpected(r.error());
        }
    }
    return out;
}

// ---- the format once more ---------------------------------------------------------------------
void add(Bytes &out, View more) { out.insert(out.end(), more.begin(), more.end()); }
void add(Bytes &out, std::string_view tag) { add(out, std::as_bytes(std::span{tag})); }
struct Forged {
    Bytes sealed; // everything that is sealed, padding and its length included
    bool padded = false;
};
Bytes forge(const std::vector<Forged> &parts) {
    Bytes out;
    add(out, solid::header_v2_encrypted());
    Bytes parameters;
    add(parameters, "SARCENC2");
    for (const auto &[value, size] :
         {std::pair{1U, 2}, {1U, 2}, {65536U, 4}, {8192U, 4}, {1U, 4}, {1U, 4}, {0U, 4}}) {
        solid::put(parameters, value, size);
    }
    const std::array<std::byte, 16> salt{std::byte{42}};
    add(parameters, salt);
    const auto master = codec::argon2id(secret, salt, 8192, 1);
    if (!master) {
        return out;
    }
    Bytes text;
    add(text, "SARCCHK2");
    add(text, out);
    add(text, parameters);
    add(parameters, codec::keyed_hash(*master, {text}));
    parameters.resize(92);
    solid::put(parameters, crc32c(parameters), 4);
    add(out, parameters);
    std::array<std::byte, 24> before{};
    for (std::uint32_t i = 0; i < parts.size(); ++i) {
        const auto &part = parts[i];
        const auto head_at = out.size();
        Bytes head;
        add(head, "SARCSEG2");
        solid::put(head, head_at, 8);
        solid::put(head, i, 4);
        solid::put(head, part.padded ? 256 : 0, 2);
        solid::put(head, 0, 8);
        solid::put(head, 0, 2);
        std::array<std::byte, 24> random{};
        random.fill(static_cast<std::byte>(i + 1));
        add(head, random);
        solid::put(head, 0, 4);
        text.clear();
        add(text, "SARCKEY2");
        add(text, head);
        add(text, before);
        before = random;
        const auto key = codec::derive_key(*master, {text});
        if (!key) {
            return out;
        }
        solid::put(head, crc32c(head), 4);
        add(out, head);
        const View sealed{part.sealed};
        for (std::size_t at = 0, n = 0; at < sealed.size(); at += 65536, ++n) {
            const auto block = sealed.subspan(at, std::min<std::size_t>(65536, sealed.size() - at));
            Bytes nonce;
            solid::put(nonce, n, 8);
            solid::put(nonce, at + block.size() == sealed.size() ? 1 : 0, 4);
            Bytes box(block.size() + 16);
            codec::seal(box, block, std::span<const std::byte, 12>{nonce}, *key);
            add(out, box);
        }
        add(out, parameters);
        add(out, head);
        Bytes mark;
        solid::put(mark, out.size(), 8);
        solid::put(mark, head_at, 8);
        solid::put(mark, sealed.size(), 8);
        solid::put(mark, 1, 8);
        solid::put(mark, crc32c(mark), 4);
        add(mark, "SARCENDE");
        add(out, mark);
    }
    return out;
}
Forged with_zeros(Bytes plain, std::uint64_t zeros, std::uint64_t said, bool padded) {
    plain.resize(plain.size() + static_cast<std::size_t>(zeros));
    solid::put(plain, said, 8);
    return {std::move(plain), padded};
}

// ---- without files ------------------------------------------------------------------------------
void padding_tests() {
    using solid::padded_length;
    constexpr std::uint64_t k64 = 65536;
    for (const std::uint64_t few : {std::uint64_t{9}, std::uint64_t{100}, k64 - 1, k64}) {
        check(padded_length(few) == k64, "padding: up to 64 KiB");
    }
    check(padded_length(k64 + 1) == k64 + 2048 && padded_length(k64 + 2048) == k64 + 2048 &&
              padded_length(k64 + 2049) == k64 + 4096,
          "padding: the first steps above 64 KiB");
    constexpr auto gib = std::uint64_t{1} << 30;
    check(padded_length(gib) == gib && padded_length(gib + 1) == gib + (gib >> 5) &&
              padded_length(2 * gib - 1) == 2 * gib,
          "padding: 32 MiB steps from 1 GiB on");
    for (std::uint64_t n = k64 + 1, step = 1; n < (std::uint64_t{1} << 50); n += step, step *= 2) {
        const auto p = padded_length(n);
        check(p >= n && p - n <= n / 32 + 1 && padded_length(p) == p,
              "padding: little, and none on top of itself");
    }
}

void block_tests() {
    const std::array<std::size_t, 14> sizes{1,     2,     65519, 65520, 65527,  65528,  65529,
                                            65536, 65537, 67575, 67577, 131064, 131065, 300'000};
    for (const auto size : sizes) {
        for (const bool padded : {false, true}) {
            const auto name =
                "blocks: " + std::to_string(size) + (padded ? " bytes, padded" : " bytes");
            const std::vector<Part> parts{{pattern(size, 1), padded},
                                          {pattern(size + 7, 2), !padded}};
            const auto bytes = encrypt_parts(parts, counted(1), size % 3 == 0 ? 1000 : 65536);
            if (!ok(bytes, name)) {
                continue;
            }
            std::uint64_t expected = front_bytes;
            for (const auto &p : parts) {
                const auto n = std::uint64_t{p.plain.size()} + 8;
                const auto sealed = p.padded ? solid::padded_length(n) : n;
                expected += 268 + sealed + ((sealed + 65535) / 65536) * 16;
            }
            check(bytes->size() == expected, name + ": the size the ADR gives");
            auto whole = parts[0].plain;
            add(whole, parts[1].plain);
            const auto back = open_all(*bytes, secret);
            check(back && *back == whole, name + ": the same again (" + message(back) + ")");
            auto a = EncryptedArchive::open(reader(*bytes), bytes->size());
            if (!a || !a->unlock(secret)) {
                continue;
            }
            for (std::size_t i = 0; i < 40; ++i) {
                const auto from = (i * 48'271) % whole.size();
                const auto n = std::min((i * i * 97) % 140'000 + 1, whole.size() - from);
                const auto part = a->read(from, n);
                check(part && std::ranges::equal(*part, std::span{whole}.subspan(from, n)),
                      name + ": any range");
            }
            check(!a->read(whole.size(), 1) && !a->read(1, whole.size()) &&
                      a->read(whole.size(), 0),
                  name + ": nothing outside");
        }
    }
}

void vector_tests() {
    // Whoever changes these bytes changes the format.
    const std::vector<Part> parts{{pattern(70'000, 3), false}, {pattern(500, 4), true}};
    const auto bytes = encrypt_parts(parts, counted(7));
    if (ok(bytes, "fixed vector: written")) {
        std::string hex;
        for (const auto b : codec::sha256({*bytes})) {
            constexpr std::string_view digits = "0123456789abcdef";
            hex += digits[std::to_integer<unsigned>(b) >> 4];
            hex += digits[std::to_integer<unsigned>(b) & 15];
        }
        check(hex == "c8cbaea74bc06552b1d96a4b40eb3b60e38a718bee0a38575e9be09ee2df7ece",
              "fixed vector: SHA-256 is " + hex);
    }
    // The second writing of the format gives the same when it is given the same.
    Bytes plain = pattern(70'000, 3);
    const auto forged = forge({with_zeros(plain, 0, 0, false),
                               with_zeros(pattern(500, 4), 65536 - 508, 65536 - 508, true)});
    add(plain, parts[1].plain);
    const auto back = open_all(forged, secret);
    check(back && *back == plain, "forge: read like any other (" + message(back) + ")");
}

void random_tests() {
    std::set<Bytes> seen;
    std::size_t taken = 0;
    const auto recorded = [&](std::span<std::byte> to) -> std::expected<void, seedarc::Error> {
        auto r = codec::random_bytes(to);
        seen.emplace(to.begin(), to.end());
        ++taken;
        return r;
    };
    const std::vector<Part> parts(3, Part{pattern(100, 5), false});
    const auto one = encrypt_parts(parts, recorded);
    const auto two = encrypt_parts(parts, recorded);
    check(one && two && taken == 8 && seen.size() == taken,
          "random: a new salt for each archive and a new R for each addition");
    if (one && two) {
        // The same contents three times in two archives: no sealed bytes may agree.
        std::set<Bytes> sealed;
        for (const auto *archive : {&*one, &*two}) {
            const auto a = EncryptedArchive::open(reader(*archive), archive->size());
            for (std::size_t i = 0; a && i < a->segments().size(); ++i) {
                const auto at = static_cast<std::ptrdiff_t>(a->segments()[i].head_at + 64);
                sealed.emplace(archive->begin() + at, archive->begin() + at + 108);
            }
        }
        check(sealed.size() == 6, "random: the same contents never look the same");
    }
    for (int good = 0; good < 2; ++good) {
        const auto failing =
            [left = good](std::span<std::byte> to) mutable -> std::expected<void, seedarc::Error> {
            if (left-- == 0) {
                return std::unexpected(seedarc::Error{ErrorCode::io_error, "no random numbers"});
            }
            return codec::random_bytes(to);
        };
        check_code(encrypt_parts(parts, failing), ErrorCode::io_error,
                   "random: without random numbers nothing is encrypted");
    }
    // After a failed write the block's number is used up: nothing is sealed twice.
    std::vector<Bytes> attempts;
    bool fail = false;
    auto e = solid::Encryptor::make(
        [&](View bytes) -> std::expected<void, seedarc::Error> {
            attempts.emplace_back(bytes.begin(), bytes.end());
            if (fail) {
                return std::unexpected(seedarc::Error{ErrorCode::io_error, "disk full"});
            }
            return {};
        },
        secret, cheap, counted(9));
    if (ok(e, "random: encryptor") && ok(e->begin_addition(false), "random: addition")) {
        attempts.clear();
        const auto block = pattern(65536, 6);
        fail = true;
        for (int i = 0; i < 6; ++i) {
            (void)e->append(block);
        }
        std::set<Bytes> different(attempts.begin(), attempts.end());
        check(attempts.size() >= 3 && different.size() == attempts.size(),
              "random: a block number is never used again, also after an error");
    }
}

void password_tests() {
    // The GUI cannot pass a password for these archives yet: it must not take this for a foreign
    // archive's question and ask in vain.
    static_assert(seedarc::password_needed != foreign_password_needed);
    const auto bytes = encrypt_parts({{pattern(100, 8), false}}, counted(2));
    if (!ok(bytes, "password: written")) {
        return;
    }
    const auto wrong = open_all(*bytes, "correct horse");
    check(!wrong && wrong.error().code == ErrorCode::invalid_argument &&
              wrong.error().message == seedarc::wrong_password,
          "password: a wrong one is called that (" + message(wrong) + ")");
    for (const auto &bad : {std::string{}, std::string(1025, 'x')}) {
        check_code(open_all(*bytes, bad), ErrorCode::invalid_argument, "password: 1 to 1024 bytes");
    }
    check(solid::check_password_length(std::string(1024, 'x')).has_value(), "password: 1024 bytes");
    // Costs outside the limits are refused before any password is looked at.
    const auto with_cost = [&](std::uint32_t memory, std::uint32_t passes) {
        auto changed = *bytes;
        Bytes fields;
        solid::put(fields, memory, 4);
        solid::put(fields, passes, 4);
        std::ranges::copy(fields, changed.begin() + 32 + 16);
        Bytes sum;
        solid::put(sum, crc32c(std::span{changed}.subspan(32, 92)), 4);
        std::ranges::copy(sum, changed.begin() + 124);
        return EncryptedArchive::open(reader(changed), changed.size());
    };
    for (const auto &[memory, passes] : {std::pair{8191U, 1U},
                                         {1024U * 1024 + 1, 1U},
                                         {0xffffffffU, 1U},
                                         {8192U, 0U},
                                         {8192U, 11U}}) {
        check_code(with_cost(memory, passes), ErrorCode::resource_limit, "password: cost limits");
    }
}

// Sums made to fit again after a change to addition i of an archive: head, copy and end mark.
void mend_sums(Bytes &b, std::size_t head_at, std::size_t mark_at) {
    const auto sum = [&](std::size_t from, std::size_t size) {
        Bytes s;
        solid::put(s, crc32c(std::span{b}.subspan(from, size)), 4);
        std::ranges::copy(s, b.begin() + static_cast<std::ptrdiff_t>(from + size));
    };
    sum(32, 92);
    sum(head_at, 60);
    const auto copy = static_cast<std::ptrdiff_t>(mark_at - 160);
    std::copy_n(b.begin() + 32, 96, b.begin() + copy);
    std::copy_n(b.begin() + static_cast<std::ptrdiff_t>(head_at), 64, b.begin() + copy + 96);
    sum(mark_at, 32);
}

void tamper_tests() {
    const auto first = pattern(200, 10);
    const auto second = pattern(150, 11);
    const auto bytes = encrypt_parts({{first, false}, {second, false}}, counted(3));
    if (!ok(bytes, "tamper: written")) {
        return;
    }
    for (std::size_t i = 0; i < bytes->size(); ++i) {
        auto changed = *bytes;
        changed[i] ^= std::byte{1};
        check(!open_all(changed, secret), "tamper: byte " + std::to_string(i));
    }
    const auto one_end = front_bytes + 64 + 208 + 16 + end_bytes;
    const auto whole = open_all(*bytes, secret);
    check(whole && whole->size() == 350, "tamper: untouched it opens");
    // Every shorter length, except the archive as it was before the last addition: no reader can
    // tell that from an old copy.
    for (std::size_t n = 0; n < bytes->size(); ++n) {
        const auto cut =
            open_all({bytes->begin(), bytes->begin() + static_cast<std::ptrdiff_t>(n)}, secret);
        check(n == one_end ? cut && *cut == first : !cut, "tamper: cut to " + std::to_string(n));
    }
    // With all checksums right again only the keys can tell.
    const auto mark = bytes->size() - 44;
    for (std::size_t i = 0; i < 60; ++i) {
        auto changed = *bytes;
        changed[one_end + i] ^= std::byte{1};
        mend_sums(changed, one_end, mark);
        check(!open_all(changed, secret), "tamper: head byte " + std::to_string(i));
    }
    for (std::size_t i = 0; i < 92; ++i) {
        const auto single = encrypt_parts({{first, false}}, counted(3));
        if (single) {
            auto changed = *single;
            changed[32 + i] ^= std::byte{1};
            mend_sums(changed, front_bytes, changed.size() - 44);
            check(!open_all(changed, secret), "tamper: parameter byte " + std::to_string(i));
        }
    }
    // Additions of another archive with the same password and salt, at the same place.
    const auto salt_then = [](std::uint8_t start) -> solid::RandomBytes {
        return [begun = false, other = counted(start)](
                   std::span<std::byte> to) mutable -> std::expected<void, seedarc::Error> {
            if (!begun) {
                begun = true;
                std::ranges::fill(to, std::byte{5});
                return {};
            }
            return other(to);
        };
    };
    const auto a = encrypt_parts({{first, false}, {second, false}}, salt_then(20));
    const auto b = encrypt_parts({{first, false}, {second, false}}, salt_then(30));
    if (ok(a, "tamper: a") && ok(b, "tamper: b")) {
        const auto at = static_cast<std::ptrdiff_t>(one_end);
        Bytes mixed{a->begin(), a->begin() + at};
        mixed.insert(mixed.end(), b->begin() + at, b->end());
        check(!open_all(mixed, secret), "tamper: an addition of another archive");
        Bytes twice = *a;
        twice.insert(twice.end(), a->begin() + at, a->end());
        check(!open_all(twice, secret), "tamper: an addition twice");
        Bytes without{a->begin(), a->begin() + front_bytes};
        without.insert(without.end(), a->begin() + at, a->end());
        check(!open_all(without, secret), "tamper: the first addition left out");
        Bytes swapped{a->begin(), a->begin() + front_bytes};
        swapped.insert(swapped.end(), a->begin() + at, a->end());
        swapped.insert(swapped.end(), a->begin() + front_bytes, a->begin() + at);
        check(!open_all(swapped, secret), "tamper: additions the other way round");
    }
    // Blocks of one addition: exchanged, repeated, the last one dropped.
    const auto large = encrypt_parts({{pattern(200'000, 12), false}}, counted(4));
    if (ok(large, "tamper: blocks")) {
        constexpr std::ptrdiff_t stride = 65552;
        const auto from = large->begin() + front_bytes + 64;
        auto changed = *large;
        const auto to = changed.begin() + front_bytes + 64;
        std::copy(from, from + stride, to + stride);
        std::copy(from + stride, from + 2 * stride, to);
        check(!open_all(changed, secret), "tamper: blocks exchanged");
        changed = *large;
        std::copy(from, from + stride, changed.begin() + front_bytes + 64 + stride);
        check(!open_all(changed, secret), "tamper: a block twice");
        // Three whole blocks said to be all: the third was not sealed as the last one.
        Bytes shorter{large->begin(), from + 3 * stride};
        shorter.insert(shorter.end(), large->end() - static_cast<std::ptrdiff_t>(end_bytes),
                       large->end());
        const auto end = shorter.size() - 44;
        Bytes fields;
        solid::put(fields, end, 8);
        solid::put(fields, front_bytes, 8);
        solid::put(fields, 3 * 65536, 8);
        std::ranges::copy(fields, shorter.begin() + static_cast<std::ptrdiff_t>(end));
        mend_sums(shorter, front_bytes, end);
        const auto r = open_all(shorter, secret);
        check(!r && r.error().code == ErrorCode::integrity_error,
              "tamper: the last block dropped (" + message(r) + ")");
    }
}

void forged_padding_tests() {
    const auto plain = pattern(1000, 13);
    constexpr std::uint64_t right = 65536 - 1008;
    const auto refused = [&](const Forged &part, const std::string &what) {
        check_code(open_all(forge({part}), secret), ErrorCode::malformed_archive,
                   "forged padding: " + what);
    };
    check(open_all(forge({with_zeros(plain, right, right, true)}), secret) == plain,
          "forged padding: the right one");
    refused(with_zeros(plain, 1, 1, false), "zeros where there should be none");
    refused(with_zeros(plain, right, right, false), "padding not announced");
    refused(with_zeros(plain, 0, 0, true), "announced but missing");
    refused(with_zeros(plain, right + 1, right + 1, true), "a length off the steps");
    refused(with_zeros(plain, 65536 + 2048 - 1008, 65536 + 2048 - 1008, true), "a step too far");
    refused(with_zeros(plain, right, 65528, true), "nothing but padding");
    refused(with_zeros(plain, right, ~std::uint64_t{0}, true), "more than there is");
    refused(with_zeros({}, 0, 0, false), "an empty addition");
    auto dirty = with_zeros(plain, right, right, true);
    dirty.sealed[30'000] = std::byte{1};
    refused(dirty, "not zeros");
}

// ---- with files ---------------------------------------------------------------------------------
const solid::EncryptWith with_cheap{cheap, codec::random_bytes};

std::expected<EncryptSummary, seedarc::Error> encrypt(const fs::path &from, const fs::path &to,
                                                      std::string_view password = secret,
                                                      const EncryptOptions &options = {}) {
    return solid::encrypt_archive_with(from, to, password, options, with_cheap, {});
}
PackOptions options_2(std::string recipe) {
    auto o = pack_options(std::move(recipe), 1);
    o.format = 2;
    return o;
}
constexpr const char *zstd = "solid/zstd-1/g1-r0/frame-16MiB";

// Encrypted, with and without padding, and back.
void check_round_trip(const fs::path &archive, const fs::path &dir, const std::string &name) {
    const auto original = read_all(archive);
    for (const bool padding : {false, true}) {
        const auto what = name + (padding ? ", padded" : "");
        const auto locked = dir / "locked.sarc";
        const auto back = dir / "back.sarc";
        EncryptOptions o;
        o.padding = padding;
        const auto e = encrypt(archive, locked, secret, o);
        if (ok(e, what + ": encrypt")) {
            check(e->plain_bytes == original.size() && e->archive_bytes == fs::file_size(locked),
                  what + ": the sizes told");
            const auto d = decrypt_archive(locked, back, std::string{secret});
            check(ok(d, what + ": decrypt") && read_all(back) == original,
                  what + ": decrypted it is the same archive");
        }
        fs::remove(locked);
        fs::remove(back);
    }
}

void round_trip_tests(const fs::path &work) {
    const auto dir = work / "round";
    make_tree(dir / "in");
    write_all(dir / "more" / "one.txt", text("one more ", 5000));
    write_all(dir / "last" / "two.bin", noise(200'000, 14));
    fs::create_directories(dir / "nothing");
    for (const auto &t : tiers()) {
        const auto archive = dir / (std::string{t.name} + ".sarc");
        if (ok(pack_tree(dir / "in", archive, options_2(std::string{t.recipe})), "tier: pack")) {
            check_round_trip(archive, dir, "tier " + std::string{t.name});
        }
    }
    auto o = options_2(zstd);
    o.allow_empty = true;
    if (ok(pack_tree(dir / "nothing", dir / "empty.sarc", o), "empty: pack")) {
        check_round_trip(dir / "empty.sarc", dir, "empty archive");
    }
    for (const bool tables : {false, true}) {
        o = options_2(zstd);
        o.front_tables = tables;
        o.note = "a note nobody should see";
        const auto name = std::string{tables ? "with" : "without"} + " front tables";
        const auto archive = dir / (tables ? "t1.sarc" : "t0.sarc");
        const auto grown = dir / (tables ? "g1.sarc" : "g0.sarc");
        const auto more = dir / (tables ? "h1.sarc" : "h0.sarc");
        if (ok(pack_tree(dir / "in", archive, o), name + ": pack") &&
            ok(append_tree(archive, dir / "more", grown, o), name + ": append") &&
            ok(append_tree(grown, dir / "last", more, o), name + ": append again")) {
            check_round_trip(more, dir, "three additions " + name);
        }
    }
    // Volumes are read as the one archive they hold.
    o.volume_size = min_volume_bytes;
    const auto sliced = dir / "volumes" / "v.sarc";
    fs::create_directories(sliced.parent_path());
    if (ok(slice_archive(dir / "h1.sarc", sliced, min_volume_bytes), "volumes: slice") &&
        ok(encrypt(volume_path(sliced, 2), dir / "from-volumes.sarc"), "volumes: encrypt") &&
        ok(decrypt_archive(dir / "from-volumes.sarc", dir / "joined.sarc", std::string{secret}),
           "volumes: decrypt")) {
        check(read_all(dir / "joined.sarc") == read_all(dir / "h1.sarc"),
              "volumes: the archive they hold");
    }
}

bool holds(const std::vector<char> &bytes, View what) {
    const auto all = std::as_bytes(std::span{bytes});
    return std::ranges::search(all, what).begin() != all.end();
}

void command_tests(const fs::path &work) {
    const auto dir = work / "commands";
    make_tree(dir / "in");
    const auto plain = dir / "plain.sarc";
    const auto locked = dir / "locked.sarc";
    auto o = options_2(zstd);
    o.note = "a note nobody should see";
    o.front_tables = true;
    if (!ok(pack_tree(dir / "in", plain, o), "commands: pack") ||
        !ok(encrypt(plain, locked), "commands: encrypt")) {
        return;
    }
    const auto before = read_all(locked);
    const auto a = solid::open_archive(plain);
    if (ok(a, "commands: open")) {
        check(!holds(before, a->index.additions[0].fingerprint) &&
                  !holds(before, a->index.facts[0].sha256) &&
                  !holds(before, std::as_bytes(std::span{std::string_view{"SARCIDX2"}})),
              "secrecy: neither fingerprint nor frame hash nor index can be seen");
    }
    check(is_encrypted_archive(locked) == true && is_encrypted_archive(plain) == false,
          "commands: encrypted or not");
    check(check_archive_password(locked, std::string{secret}).has_value() &&
              check_archive_password(plain, std::nullopt).has_value(),
          "commands: the password checked");
    const auto none = check_archive_password(locked, std::nullopt);
    check(!none && none.error().message == seedarc::password_needed, "commands: a password needed");

    // Without a password: the file and its directory stay as they are.
    const auto refuses = [&](const auto &r, const std::string &what) {
        check_code(r, ErrorCode::unsupported_feature, "refused: " + what);
    };
    const auto out = dir / "out.sarc";
    const auto asks = [&](const auto &r, const std::string &what) {
        check(!r && r.error().code == ErrorCode::invalid_argument &&
                  r.error().message == seedarc::password_needed,
              "asks for the password: " + what + " (" + message(r) + ")");
    };
    asks(describe_archive(locked), "describe");
    asks(list_archive(locked), "list");
    asks(verify_archive(locked), "verify");
    asks(extract_archive(locked, dir / "x"), "extract");
    asks(salvage_archive(locked, dir / "x", {}), "salvage");
    check_code(repair_archive(locked, out), ErrorCode::invalid_argument,
               "refused: repairing without recovery data");
    check(read_all(locked) == before && !fs::exists(out) && !fs::exists(dir / "x") &&
              !fs::exists(volume_path(out, 1)) && !leftovers(dir),
          "refused: nothing written, nothing changed");

    // What cannot be encrypted or decrypted.
    auto old = pack_options(zstd, 1);
    if (ok(pack_tree(dir / "in", dir / "v1.sarc", old), "refused: version 1")) {
        refuses(encrypt(dir / "v1.sarc", out), "encrypting version 1");
    }
    check_code(decrypt_archive(plain, out, std::string{secret}), ErrorCode::invalid_argument,
               "refused: decrypting what is not encrypted");
    check_code(decrypt_archive(locked, out, std::string{"wrong"}), ErrorCode::invalid_argument,
               "refused: the wrong password");
    check_code(encrypt(plain, out, ""), ErrorCode::invalid_argument, "refused: no password");
    check_code(encrypt(plain, locked), ErrorCode::output_conflict, "refused: the output is there");
    std::stop_source stop;
    stop.request_stop();
    check_code(solid::encrypt_archive_with(plain, out, secret, {}, with_cheap, stop.get_token()),
               ErrorCode::cancelled, "cancelled: encrypt");
    check_code(decrypt_archive(locked, out, std::string{secret}, {}, stop.get_token()),
               ErrorCode::cancelled, "cancelled: decrypt");
    auto damaged = read_all(plain);
    damaged[static_cast<std::size_t>(a ? a->index.frames[0].offset : 0) + 10] ^= 1;
    write_all(dir / "damaged.sarc", damaged);
    check_code(encrypt(dir / "damaged.sarc", out), ErrorCode::integrity_error,
               "refused: a damaged frame");
    check(!fs::exists(out) && !leftovers(dir), "refused: nothing left behind");

    // A new password; padding stays unless said otherwise.
    EncryptOptions padded;
    padded.padding = true;
    EncryptOptions change;
    change.password = std::string{secret};
    EncryptOptions bare = change;
    bare.padding = false;
    if (ok(encrypt(plain, dir / "p.sarc", secret, padded), "new password: padded") &&
        ok(encrypt(dir / "p.sarc", dir / "q.sarc", "other", change), "new password: changed") &&
        ok(encrypt(dir / "p.sarc", dir / "r.sarc", "other", bare), "new password: bare") &&
        ok(decrypt_archive(dir / "q.sarc", dir / "s.sarc", std::string{"other"}),
           "new password: decrypt")) {
        check(read_all(dir / "s.sarc") == read_all(plain), "new password: the same archive");
        check(fs::file_size(dir / "q.sarc") == fs::file_size(dir / "p.sarc") &&
                  fs::file_size(dir / "r.sarc") == fs::file_size(locked),
              "new password: padding as before, or as asked");
        check(!check_archive_password(dir / "q.sarc", std::string{secret}),
              "new password: the old one is no use");
    }
    check_code(encrypt(dir / "p.sarc", out, "other"), ErrorCode::invalid_argument,
               "new password: not without the old one");
}

using Tree = std::map<std::string, std::vector<char>>;
Tree tree_of(const fs::path &root) {
    Tree out;
    for (const auto &e : fs::recursive_directory_iterator(root)) {
        out[solid::utf8(fs::relative(e.path(), root))] =
            e.is_directory() ? std::vector<char>{} : read_all(e.path());
    }
    return out;
}

// pack_tree with a password: byte for byte what encrypt makes of the archive without one.
void pack_tests(const fs::path &work) {
    const auto dir = work / "pack";
    make_tree(dir / "in");
    write_all(dir / "in" / "large.bin", noise(3'000'000, 21)); // a frame over several pieces
    fs::create_directories(dir / "nothing");
    const std::vector<fs::path> full{dir / "in"};
    const std::vector<fs::path> empty{dir / "nothing"};
    const auto both = [&](const std::vector<fs::path> &in, PackOptions o, const std::string &name) {
        o.format = 2;
        const auto plain = dir / "plain.sarc";
        const auto once = dir / "once.sarc";
        const auto later = dir / "later.sarc";
        const auto expected = pack_tree(in, plain, o);
        ok(expected, name + ": without a password");
        for (const bool padding : {false, true}) {
            o.password = std::string{secret};
            o.padding = padding;
            solid::PackHooks hooks;
            hooks.encrypt = {cheap, counted(40)};
            const auto made = solid::pack_tree_with(in, once, o, hooks, {});
            EncryptOptions e;
            e.padding = padding;
            if (expected && ok(made, name + ": with one") &&
                ok(solid::encrypt_archive_with(plain, later, secret, e, {cheap, counted(40)}, {}),
                   name + ": encrypted later")) {
                check(read_all(once) == read_all(later), name + ": the same bytes either way");
                check(made->archive_bytes == fs::file_size(once) && made->files == expected->files,
                      name + ": the summary");
            }
            fs::remove(once);
            fs::remove(later);
        }
        fs::remove(plain);
    };
    for (const auto &t : tiers()) {
        both(full, options_2(std::string{t.recipe}), "pack " + std::string{t.name});
    }
    auto o = options_2(zstd);
    o.front_tables = true;
    o.note = "a note nobody should see";
    o.jobs = 4;
    both(full, o, "pack with front tables");
    o = options_2(zstd);
    o.allow_empty = true;
    both(empty, o, "pack nothing");

    // Refused, and nothing left behind.
    const auto out = dir / "out.sarc";
    const auto refused = [&](const PackOptions &options, ErrorCode code, const std::string &what) {
        check_code(pack_tree(dir / "in", out, options), code, "pack refused: " + what);
    };
    o = options_2(zstd);
    o.padding = true;
    refused(o, ErrorCode::invalid_argument, "padding alone");
    o.padding = false;
    o.password = "";
    refused(o, ErrorCode::invalid_argument, "an empty password");
    o.password = std::string{secret};
    o.format = 1;
    refused(o, ErrorCode::invalid_argument, "version 1");
    o.format = 2;
    const auto plain = dir / "plain.sarc";
    if (ok(pack_tree(dir / "in", plain, options_2(zstd)), "pack: plain")) {
        const auto before = read_all(plain);
        check_code(append_tree(plain, dir / "in", out, o), ErrorCode::invalid_argument,
                   "pack refused: append");
        check_code(append_in_place(plain, full, o), ErrorCode::invalid_argument,
                   "pack refused: append in place");
        check_code(consolidate_archive(plain, out, o), ErrorCode::invalid_argument,
                   "pack refused: consolidate");
        check(read_all(plain) == before, "pack refused: the archive unchanged");
    }
    for (int good = 0; good < 2; ++good) {
        solid::PackHooks hooks;
        hooks.encrypt = {
            cheap,
            [left = good](std::span<std::byte> to) mutable -> std::expected<void, seedarc::Error> {
                if (left-- == 0) {
                    return std::unexpected(
                        seedarc::Error{ErrorCode::io_error, "no random numbers"});
                }
                return codec::random_bytes(to);
            }};
        check_code(solid::pack_tree_with(full, out, o, hooks, {}), ErrorCode::io_error,
                   "pack refused: no random numbers");
    }
    check(!fs::exists(out) && !fs::exists(volume_path(out, 1)) && !leftovers(dir),
          "pack refused: nothing left behind");
}

// describe, list, verify and extract tell of an encrypted archive what they tell of the plain one.
void read_tests(const fs::path &work) {
    const auto dir = work / "read";
    make_tree(dir / "in");
    write_all(dir / "in" / "large.bin", noise(700'000, 22));
    write_all(dir / "more" / "one.txt", text("one more ", 5000));
    const auto one = dir / "one.sarc";
    const auto plain = dir / "plain.sarc";
    const auto locked = dir / "locked.sarc";
    auto o = options_2(zstd);
    o.front_tables = true;
    o.note = "a note";
    EncryptOptions padded;
    padded.padding = true;
    if (!ok(pack_tree(dir / "in", one, o), "read: pack") ||
        !ok(append_tree(one, dir / "more", plain, o), "read: append") ||
        !ok(encrypt(plain, locked, secret, padded), "read: encrypt")) {
        return;
    }
    const std::string password{secret};
    const auto d = describe_archive(locked, password);
    const auto p = describe_archive(plain);
    if (ok(d, "read: describe") && ok(p, "read: describe plain")) {
        check(d->encrypted && !p->encrypted && d->archive_bytes == fs::file_size(locked) &&
                  d->decrypted_bytes == p->archive_bytes && d->files == p->files &&
                  d->frames == p->frames && d->generations.size() == 2,
              "read: describe says the same, and that it is encrypted");
        for (std::size_t i = 0; i < d->generations.size() && i < p->generations.size(); ++i) {
            const auto &a = d->generations[i];
            const auto &b = p->generations[i];
            check(a.content_fingerprint == b.content_fingerprint && a.note == b.note &&
                      a.front_tables == b.front_tables && a.padded && !b.padded,
                  "read: describe, each generation");
        }
    }
    const auto l = list_archive(locked, password);
    const auto q = list_archive(plain);
    check(l && q && l->files.size() == q->files.size() &&
              std::ranges::equal(l->files, q->files,
                                 [](const ListedFile &a, const ListedFile &b) {
                                     return a.path == b.path && a.size == b.size &&
                                            a.modified == b.modified;
                                 }) &&
              l->empty_directories == q->empty_directories,
          "read: list");
    for (const std::size_t jobs : {1, 4}) {
        const auto name = " with " + std::to_string(jobs) + " threads";
        VerifyOptions v;
        v.password = password;
        v.jobs = jobs;
        const auto r = verify_archive(locked, v);
        ok(r, "read: verify" + name);
        check(r && p && r->files == p->files, "read: verify, every file" + name);
        ExtractOptions x;
        x.password = password;
        x.decode_jobs = x.write_jobs = jobs;
        std::uint64_t told = 0;
        x.on_plan = [&](std::uint64_t, std::uint64_t size) { told = size; };
        if (ok(extract_archive(locked, dir / "a", {}, x), "read: extract" + name) &&
            ok(extract_archive(plain, dir / "b"), "read: extract plain")) {
            check(tree_of(dir / "a") == tree_of(dir / "b"), "read: the same files" + name);
            check(told == fs::file_size(locked), "read: the size told is the file's");
        }
        fs::remove_all(dir / "a");
        fs::remove_all(dir / "b");
        const std::vector<std::string> some{"large.bin", "one.txt"};
        if (ok(extract_archive(locked, dir / "a", some, x), "read: extract two" + name)) {
            check(tree_of(dir / "a").size() == 2, "read: only the two" + name);
        }
        fs::remove_all(dir / "a");
        // Wrong, and not needed.
        v.password = x.password = "wrong";
        for (const auto &e : {verify_archive(locked, v).error_or(seedarc::Error{}),
                              extract_archive(locked, dir / "a", {}, x).error_or(seedarc::Error{}),
                              describe_archive(locked, "wrong").error_or(seedarc::Error{}),
                              list_archive(locked, "wrong").error_or(seedarc::Error{})}) {
            check(e.code == ErrorCode::invalid_argument && e.message == seedarc::wrong_password,
                  "read: a wrong password (" + e.message + ")");
        }
        check(!fs::exists(dir / "a"), "read: nothing extracted with a wrong password");
        ok(verify_archive(plain, v), "read: a password for a plain archive is ignored");
    }
    // One bit of the ciphertext anywhere: verify sees it, extract publishes nothing.
    const auto bytes = load(locked);
    for (std::size_t i = 0; i < 40; ++i) {
        auto changed = bytes;
        changed[(i * 2'654'435'761U) % changed.size()] ^= std::byte{4};
        save(dir / "changed.sarc", changed);
        VerifyOptions v;
        v.password = password;
        ExtractOptions x;
        x.password = password;
        check(!verify_archive(dir / "changed.sarc", v), "read: verify sees a changed bit");
        const auto r = extract_archive(dir / "changed.sarc", dir / "a", {}, x);
        check(r.has_value() == fs::exists(dir / "a"), "read: extracted whole or not at all");
        if (r) { // a bit in padding or in a front table, which extract does not read
            ok(extract_archive(plain, dir / "b"), "read: extract plain");
            check(tree_of(dir / "a") == tree_of(dir / "b"), "read: never other bytes");
        }
        fs::remove_all(dir / "a");
        fs::remove_all(dir / "b");
    }
    check(!leftovers(dir), "read: nothing left behind");
    // Padding that is not zeros: only verify looks at it.
    auto content = load(plain);
    const auto border = static_cast<std::ptrdiff_t>(fs::file_size(one));
    const Bytes tail{content.begin() + border, content.end()};
    const auto zeros = solid::padded_length(tail.size() + 8) - tail.size() - 8;
    auto dirty = with_zeros(tail, zeros, zeros, true);
    dirty.sealed[tail.size() + 1] = std::byte{1};
    content.resize(static_cast<std::size_t>(border));
    save(dir / "dirty.sarc", forge({with_zeros(content, 0, 0, false), dirty}));
    VerifyOptions v;
    v.password = password;
    check_code(verify_archive(dir / "dirty.sarc", v), ErrorCode::malformed_archive,
               "read: verify checks the padding");
}

// Sealed properly, but what is inside is not what belongs there.
void forged_inside_tests(const fs::path &work) {
    const auto dir = work / "forged";
    make_tree(dir / "in");
    write_all(dir / "more" / "one.txt", text("one more ", 50));
    const auto one = dir / "one.sarc";
    const auto two = dir / "two.sarc";
    const auto old = dir / "v1.sarc";
    const auto o = options_2(zstd);
    if (!ok(pack_tree(dir / "in", one, o), "forged: pack") ||
        !ok(append_tree(one, dir / "more", two, o), "forged: append") ||
        !ok(pack_tree(dir / "in", old, pack_options(zstd, 1)), "forged: version 1")) {
        return;
    }
    const auto whole = load(two);
    const auto border = static_cast<std::ptrdiff_t>(fs::file_size(one));
    int n = 0;
    const auto opened = [&](const std::vector<Bytes> &parts) {
        std::vector<Forged> sealed;
        for (const auto &p : parts) {
            sealed.push_back(with_zeros(p, 0, 0, false));
        }
        const auto file = dir / ("f" + std::to_string(n++) + ".sarc");
        save(file, forge(sealed));
        const auto r = decrypt_archive(file, dir / "out.sarc", std::string{secret});
        check(r.has_value() == fs::exists(dir / "out.sarc"), "forged: an output only on success");
        fs::remove(dir / "out.sarc");
        return r;
    };
    const Bytes head{whole.begin(), whole.begin() + border};
    const Bytes tail{whole.begin() + border, whole.end()};
    ok(opened({head, tail}), "forged: as it should be");
    check_code(opened({whole}), ErrorCode::malformed_archive, "forged: two additions as one");
    check_code(opened({{whole.begin(), whole.begin() + border - 1},
                       {whole.begin() + border - 1, whole.end()}}),
               ErrorCode::malformed_archive, "forged: cut in the wrong place");
    check_code(opened({load(old)}), ErrorCode::malformed_archive, "forged: version 1 inside");
    check_code(opened({load(dir / "f0.sarc")}), ErrorCode::unsupported_feature,
               "forged: encrypted twice");
    auto spoiled = head;
    spoiled[static_cast<std::size_t>(border) - 60] ^= std::byte{1};
    check(!opened({spoiled, tail}), "forged: the archive inside is checked like any other");
}
} // namespace

void encryption_tests(const fs::path &work) {
    padding_tests();
    block_tests();
    vector_tests();
    random_tests();
    password_tests();
    tamper_tests();
    forged_padding_tests();
    round_trip_tests(work);
    command_tests(work);
    pack_tests(work);
    read_tests(work);
    forged_inside_tests(work);
}
#endif
} // namespace solid_test
