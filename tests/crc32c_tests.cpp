// SPDX-License-Identifier: GPL-3.0-or-later
// CRC32C: standard vectors, the bitwise definition, incremental updates. (Moved out of the M3
// header tests when the M3 container was removed on 2026-12-02; docs/core-port-plan.md 9.1.)
#include "seedarc/archive.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <utility>
#include <vector>

namespace {
using namespace seedarc::experimental;

int failures = 0;

void check(bool condition, const char *description) {
    if (!condition) {
        std::cerr << "FAIL: " << description << '\n';
        ++failures;
    }
}

// The bitwise definition the table implementation must match (DEV-046).
std::uint32_t crc32c_bitwise(std::span<const std::byte> bytes) {
    std::uint32_t crc = 0xffffffffU;
    for (const auto value : bytes) {
        crc ^= std::to_integer<std::uint32_t>(value);
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1U) != 0 ? 0x82f63b78U : 0U);
        }
    }
    return ~crc;
}

void test_crc_matches_bitwise() {
    std::vector<std::byte> data(4096 + 7);
    std::uint64_t x = 0x9e3779b97f4a7c15ULL; // fixed xorshift64 stream: deterministic
    for (auto &b : data) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        b = static_cast<std::byte>(x & 0xffU);
    }
    const std::span<const std::byte> all{data};
    bool same = true;
    // Every start offset 0-7 (alignment) and every length 0-300, plus long tails.
    for (std::size_t start = 0; start < 8; ++start) {
        for (std::size_t length = 0; length <= 300; ++length) {
            same = same &&
                   crc32c(all.subspan(start, length)) == crc32c_bitwise(all.subspan(start, length));
        }
        same = same && crc32c(all.subspan(start, 4096)) == crc32c_bitwise(all.subspan(start, 4096));
    }
    check(same, "CRC32C equals the bitwise definition for all offsets and lengths");
    // Incremental updates split anywhere give the one-shot value.
    const auto whole = crc32c(all.first(1000));
    bool split = true;
    for (std::size_t cut = 0; cut <= 1000; ++cut) {
        Crc32c crc;
        crc.update(all.first(cut));
        crc.update(all.subspan(cut, 1000 - cut));
        split = split && crc.value() == whole;
    }
    Crc32c bytewise;
    for (std::size_t i = 0; i < 1000; ++i) {
        bytewise.update(all.subspan(i, 1));
    }
    check(split && bytewise.value() == whole, "CRC32C incremental updates match one shot");
    // P6: combining the CRC32C of two pieces gives the CRC32C of both, for every split.
    bool combined = true;
    for (std::size_t cut = 0; cut <= 1000; ++cut) {
        const auto a = crc32c(all.first(cut)), b = crc32c(all.subspan(cut, 1000 - cut));
        combined = combined && crc32c_combine(a, b, 1000 - cut) == whole;
    }
    // Three pieces folded left to right, as the large-file segments are; together they are the
    // whole buffer (4 103 bytes).
    const auto three = crc32c_combine(crc32c_combine(crc32c(all.first(300)), crc32c(all.subspan(300, 3000)), 3000),
                                      crc32c(all.subspan(3300, 803)), 803);
    check(combined && three == crc32c(all), "CRC32C combine matches one shot");
    // Long pieces without the data: concatenation is associative, so (A B) C and A (B C) must
    // agree for lengths past 2^32 and up to the top bit of the length (all of the x^(2^k) table).
    bool associative = true;
    const std::uint32_t a = 0x12345678U, b = 0x9abcdef0U, c = 0x0f1e2d3cU;
    for (const auto &[lb, lc] : {std::pair<std::uint64_t, std::uint64_t>{std::uint64_t{5} << 32, 3},
                                 {std::uint64_t{1} << 62, std::uint64_t{1} << 63},
                                 {(std::uint64_t{1} << 63) - 1, 1},
                                 {123456789012345ULL, 987654321098ULL}}) {
        associative = associative && crc32c_combine(crc32c_combine(a, b, lb), c, lc) ==
                                         crc32c_combine(a, crc32c_combine(b, c, lc), lb + lc);
    }
    check(associative, "CRC32C combine is associative for long lengths");
}

void test_crc_vectors() {
    constexpr std::array text{std::byte{'1'}, std::byte{'2'}, std::byte{'3'},
                              std::byte{'4'}, std::byte{'5'}, std::byte{'6'},
                              std::byte{'7'}, std::byte{'8'}, std::byte{'9'}};
    check(crc32c(text) == 0xe3069283U, "CRC32C standard check vector");
    check(crc32c({}) == 0, "CRC32C empty input");
    // RFC 3720 B.4 vectors: 32 zero bytes and 32 0xff bytes.
    std::array<std::byte, 32> fill{};
    check(crc32c(fill) == 0x8a9136aaU, "CRC32C 32 zero bytes");
    fill.fill(std::byte{0xff});
    check(crc32c(fill) == 0x62a8ab43U, "CRC32C 32 0xff bytes");
}
} // namespace

int main() {
    test_crc_vectors();
    test_crc_matches_bitwise();
    return failures == 0 ? 0 : 1;
}
