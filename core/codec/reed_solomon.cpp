// SPDX-License-Identifier: GPL-3.0-or-later
#include "codec/reed_solomon.hpp"

#include <algorithm>
#include <array>
#include <utility>

#if defined(__x86_64__) || defined(_M_X64)
#define SEEDARC_GF_SSSE3 1
#include <tmmintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#endif

namespace seedarc::experimental::codec {
namespace {
struct Tables {
    std::array<std::uint8_t, 510> power{}; // twice, so that two logarithms can be added
    std::array<std::uint8_t, 256> logarithm{};
};
constexpr Tables make_tables() {
    Tables t;
    unsigned x = 1;
    for (std::size_t i = 0; i < 255; ++i) {
        t.power[i] = t.power[i + 255] = static_cast<std::uint8_t>(x);
        t.logarithm[x] = static_cast<std::uint8_t>(i);
        x <<= 1;
        x ^= (x & 0x100) != 0 ? 0x11D : 0;
    }
    return t;
}
constexpr Tables tables = make_tables();

std::uint8_t inverse(std::uint8_t a) noexcept { // a != 0
    return tables.power[std::size_t{255} - tables.logarithm[a]];
}

void add_by_table(std::byte *out, const std::byte *in, std::uint8_t factor,
                  std::size_t size) noexcept {
    std::array<std::byte, 256> product{};
    for (std::size_t i = 0; i < product.size(); ++i) {
        product[i] = std::byte{gf_multiply(factor, static_cast<std::uint8_t>(i))};
    }
    for (std::size_t i = 0; i < size; ++i) {
        out[i] ^= product[std::to_integer<std::uint8_t>(in[i])];
    }
}

#ifdef SEEDARC_GF_SSSE3
bool has_ssse3() noexcept {
#ifdef _MSC_VER
    std::array<int, 4> info{};
    __cpuid(info.data(), 1);
    return (info[2] & (1 << 9)) != 0;
#else
    return __builtin_cpu_supports("ssse3") != 0;
#endif
}

// The product of a byte is that of its low half xor that of its high half: two lookups of 16.
// Returns how many bytes were done, a multiple of 16.
#ifndef _MSC_VER
__attribute__((target("ssse3")))
#endif
std::size_t add_by_halves(std::byte *out, const std::byte *in, std::uint8_t factor,
                          std::size_t size) noexcept {
    alignas(16) std::array<std::uint8_t, 16> low{}, high{};
    for (std::size_t i = 0; i < 16; ++i) {
        low[i] = gf_multiply(factor, static_cast<std::uint8_t>(i));
        high[i] = gf_multiply(factor, static_cast<std::uint8_t>(i << 4));
    }
    const auto lows = _mm_load_si128(reinterpret_cast<const __m128i *>(low.data()));
    const auto highs = _mm_load_si128(reinterpret_cast<const __m128i *>(high.data()));
    const auto half = _mm_set1_epi8(15);
    std::size_t i = 0;
    for (; size - i >= 16; i += 16) {
        const auto x = _mm_loadu_si128(reinterpret_cast<const __m128i *>(in + i));
        const auto y =
            _mm_xor_si128(_mm_shuffle_epi8(lows, _mm_and_si128(x, half)),
                          _mm_shuffle_epi8(highs, _mm_and_si128(_mm_srli_epi16(x, 4), half)));
        auto *to = reinterpret_cast<__m128i *>(out + i);
        _mm_storeu_si128(to, _mm_xor_si128(y, _mm_loadu_si128(to)));
    }
    return i;
}
#endif
} // namespace

std::uint8_t gf_multiply(std::uint8_t a, std::uint8_t b) noexcept {
    return a == 0 || b == 0 ? std::uint8_t{0}
                            : tables.power[std::size_t{tables.logarithm[a]} + tables.logarithm[b]];
}

std::uint8_t cauchy(unsigned k, unsigned r, unsigned c) noexcept {
    return inverse(static_cast<std::uint8_t>((k + r) ^ c)); // never 0: k + r >= k > c
}

void gf_add_scaled(std::span<std::byte> out, std::span<const std::byte> in, std::uint8_t factor,
                   GfWay way) noexcept {
    const auto size = std::min(out.size(), in.size());
    std::size_t done = 0;
#ifdef SEEDARC_GF_SSSE3
    static const bool ssse3 = has_ssse3();
    if (way == GfWay::fastest && ssse3) {
        done = add_by_halves(out.data(), in.data(), factor, size);
    }
#else
    (void)way;
#endif
    if (done < size) {
        add_by_table(out.data() + done, in.data() + done, factor, size - done);
    }
}

std::optional<std::vector<std::uint8_t>> cauchy_inverse(unsigned k,
                                                        std::span<const std::uint16_t> rows,
                                                        std::span<const std::uint16_t> lost) {
    const auto n = rows.size();
    if (lost.size() != n) {
        return std::nullopt;
    }
    // Gauss-Jordan on [matrix | identity]. Every square part of a Cauchy matrix can be inverted.
    std::vector<std::uint8_t> left(n * n), right(n * n);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            left[i * n + j] = cauchy(k, rows[i], lost[j]);
        }
        right[i * n + i] = 1;
    }
    for (std::size_t i = 0; i < n; ++i) {
        std::size_t pivot = i;
        while (pivot < n && left[pivot * n + i] == 0) {
            ++pivot;
        }
        if (pivot == n) {
            return std::nullopt; // a row or shard given twice
        }
        for (std::size_t c = 0; pivot != i && c < n; ++c) {
            std::swap(left[i * n + c], left[pivot * n + c]);
            std::swap(right[i * n + c], right[pivot * n + c]);
        }
        const auto scale = inverse(left[i * n + i]);
        for (std::size_t c = 0; c < n; ++c) {
            left[i * n + c] = gf_multiply(left[i * n + c], scale);
            right[i * n + c] = gf_multiply(right[i * n + c], scale);
        }
        for (std::size_t j = 0; j < n; ++j) {
            const auto factor = left[j * n + i];
            if (j == i || factor == 0) {
                continue;
            }
            for (std::size_t c = 0; c < n; ++c) {
                left[j * n + c] ^= gf_multiply(factor, left[i * n + c]);
                right[j * n + c] ^= gf_multiply(factor, right[i * n + c]);
            }
        }
    }
    return right;
}
} // namespace seedarc::experimental::codec
