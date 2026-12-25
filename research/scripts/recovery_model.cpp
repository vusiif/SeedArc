// SPDX-License-Identifier: GPL-3.0-or-later
// A model of ADR-0033: Reed-Solomon over GF(2^8) with a Cauchy matrix. Checks that every pattern of
// at most m lost shards is repaired exactly and measures the speed, one thread.
//   g++ -std=c++23 -O2 recovery_model.cpp -o recovery_model && ./recovery_model
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <immintrin.h>
#include <numeric>
#include <random>
#include <vector>
using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;
static Byte exps[510], logs[256];
static Byte mul(Byte a, Byte b) { return a && b ? exps[logs[a] + logs[b]] : 0; }
static Byte inv(Byte a) { return exps[255 - logs[a]]; }

using AddMul = void (*)(Byte *, const Byte *, Byte, std::size_t); // out ^= c * in
static void scalar(Byte *out, const Byte *in, Byte c, std::size_t n) {
    Byte t[256];
    for (int i = 0; i < 256; ++i) t[i] = mul(c, static_cast<Byte>(i));
    for (std::size_t i = 0; i < n; ++i) out[i] ^= t[in[i]];
}
static void nibbles(Byte c, Byte *lo, Byte *hi) {
    for (int i = 0; i < 16; ++i) lo[i] = mul(c, Byte(i)), hi[i] = mul(c, Byte(i << 4));
}
__attribute__((target("ssse3"))) static void ssse3(Byte *out, const Byte *in, Byte c, std::size_t n) {
    alignas(16) Byte l[16], h[16];
    nibbles(c, l, h);
    const auto lo = _mm_load_si128((__m128i *)l), hi = _mm_load_si128((__m128i *)h);
    const auto low = _mm_set1_epi8(15);
    for (std::size_t i = 0; i < n; i += 16) {
        const auto x = _mm_loadu_si128((const __m128i *)(in + i));
        const auto y = _mm_xor_si128(_mm_shuffle_epi8(lo, _mm_and_si128(x, low)),
                                     _mm_shuffle_epi8(hi, _mm_and_si128(_mm_srli_epi16(x, 4), low)));
        _mm_storeu_si128((__m128i *)(out + i), _mm_xor_si128(y, _mm_loadu_si128((__m128i *)(out + i))));
    }
}
__attribute__((target("avx2"))) static void avx2(Byte *out, const Byte *in, Byte c, std::size_t n) {
    alignas(16) Byte l[16], h[16];
    nibbles(c, l, h);
    const auto lo = _mm256_broadcastsi128_si256(_mm_load_si128((__m128i *)l));
    const auto hi = _mm256_broadcastsi128_si256(_mm_load_si128((__m128i *)h));
    const auto low = _mm256_set1_epi8(15);
    for (std::size_t i = 0; i < n; i += 32) {
        const auto x = _mm256_loadu_si256((const __m256i *)(in + i));
        const auto y =
            _mm256_xor_si256(_mm256_shuffle_epi8(lo, _mm256_and_si256(x, low)),
                             _mm256_shuffle_epi8(hi, _mm256_and_si256(_mm256_srli_epi16(x, 4), low)));
        _mm256_storeu_si256((__m256i *)(out + i),
                            _mm256_xor_si256(y, _mm256_loadu_si256((__m256i *)(out + i))));
    }
}
// Parity row r, data column c: 1 / (x_r + y_c) with x_r = k + r and y_c = c, all different.
static Byte cell(int k, int r, int c) { return inv(Byte((k + r) ^ c)); }

static void encode(const std::vector<Bytes> &data, std::vector<Bytes> &parity, AddMul f) {
    const int k = int(data.size()), m = int(parity.size());
    const auto n = data[0].size();
    constexpr std::size_t strip = 4096; // stays in the first-level cache
    for (std::size_t at = 0; at < n; at += strip)
        for (int c = 0; c < k; ++c)
            for (int r = 0; r < m; ++r)
                f(parity[r].data() + at, data[c].data() + at, cell(k, r, c), std::min(strip, n - at));
}
// Rebuilds the data shards marked lost from any parity shards that are there.
static bool repair(std::vector<Bytes> &shards, const std::vector<char> &lost, int k, AddMul f) {
    std::vector<int> gone, rows;
    for (int i = 0; i < k; ++i) if (lost[i]) gone.push_back(i);
    for (int i = k; i < int(shards.size()) && rows.size() < gone.size(); ++i) if (!lost[i]) rows.push_back(i - k);
    const int e = int(gone.size());
    if (int(rows.size()) < e) return false;
    const auto n = shards[0].size();
    std::vector<Bytes> a(e, Bytes(2 * e)), rest(e);
    for (int i = 0; i < e; ++i) {
        rest[i] = shards[k + rows[i]];
        for (int c = 0; c < k; ++c) if (!lost[c]) f(rest[i].data(), shards[c].data(), cell(k, rows[i], c), n);
        for (int j = 0; j < e; ++j) a[i][j] = cell(k, rows[i], gone[j]);
        a[i][e + i] = 1;
    }
    for (int i = 0; i < e; ++i) {
        int p = i;
        while (p < e && !a[p][i]) ++p;
        if (p == e) return false;
        std::swap(a[i], a[p]);
        const Byte s = inv(a[i][i]);
        for (auto &x : a[i]) x = mul(x, s);
        for (int j = 0; j < e; ++j)
            if (const Byte q = a[j][i]; j != i && q) for (int c = 0; c < 2 * e; ++c) a[j][c] ^= mul(q, a[i][c]);
    }
    for (int j = 0; j < e; ++j) {
        std::ranges::fill(shards[gone[j]], Byte(0));
        for (int i = 0; i < e; ++i) f(shards[gone[j]].data(), rest[i].data(), a[j][e + i], n);
    }
    return true;
}
template <class F> static double seconds(F f) {
    const auto t = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}
int main() {
    int x = 1;
    for (int i = 0; i < 255; ++i) {
        exps[i] = exps[i + 255] = Byte(x);
        logs[x] = Byte(i);
        x <<= 1;
        if (x & 256) x ^= 0x11d;
    }
    std::mt19937_64 rng(20261225);
    const auto random = [&](std::vector<Bytes> &v) { for (auto &s : v) for (auto &b : s) b = Byte(rng()); };
    long tries = 0, refused = 0;
    const std::pair<const char *, AddMul> ways[] = {{"scalar", scalar}, {"ssse3", ssse3}, {"avx2", avx2}};
    for (int round = 0; round < 20000; ++round) {
        const int k = 1 + int(rng() % 254), m = 1 + int(rng() % (255 - k + 1));
        std::vector<Bytes> s(k, Bytes(32)), p(m, Bytes(32));
        random(s);
        encode(s, p, ways[round % 3].second);
        s.insert(s.end(), p.begin(), p.end());
        const auto whole = s;
        std::vector<int> order(k + m);
        std::iota(order.begin(), order.end(), 0);
        std::shuffle(order.begin(), order.end(), rng);
        const bool more = round % 10 == 9; // one more than can be repaired
        const int gone = more ? m + 1 : (round % 2 ? m : 1 + int(rng() % m));
        std::vector<char> lost(k + m);
        for (int i = 0; i < std::min(gone, k + m); ++i) lost[order[i]] = 1, std::ranges::fill(s[order[i]], Byte(0xee));
        const bool ok = repair(s, lost, k, ways[(round + 1) % 3].second);
        if (more) { refused += !ok; if (ok) { std::puts("REPAIRED TOO MANY"); return 1; } continue; }
        ++tries;
        if (!ok || !std::equal(s.begin(), s.begin() + k, whole.begin())) { std::puts("WRONG"); return 1; }
    }
    std::printf("repaired exactly: %ld of %ld; one too many refused: %ld\n", tries, tries, refused);
    std::puts("percent k m way encode_MBps repair_worst_MBps");
    for (const auto &[percent, k, m] : {std::tuple{1, 252, 3}, {3, 247, 8}, {5, 243, 13}, {10, 232, 24}, {20, 213, 43}, {50, 170, 85}, {100, 128, 128}})
        for (const auto &[name, f] : ways) {
            constexpr std::size_t size = 1 << 18;
            std::vector<Bytes> s(k, Bytes(size)), p(m, Bytes(size));
            random(s);
            std::vector<double> e, d;
            for (int i = 0; i < 15; ++i) {
                for (auto &q : p) std::ranges::fill(q, Byte(0));
                e.push_back(seconds([&] { encode(s, p, f); }));
                if (f == scalar && i == 2) break;
            }
            auto all = s;
            all.insert(all.end(), p.begin(), p.end());
            std::vector<char> lost(k + m);
            for (int i = 0; i < m && i < k; ++i) lost[i] = 1;
            for (int i = 0; f != scalar && i < 7; ++i) d.push_back(seconds([&] { if (!repair(all, lost, k, f)) std::exit(1); }));
            const double mb = double(k) * size / 1e6;
            std::printf("%d %d %d %s %.0f %.0f\n", percent, k, m, name, mb / *std::ranges::min_element(e), d.empty() ? 0 : mb / *std::ranges::min_element(d));
        }
}
