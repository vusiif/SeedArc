// Throughput of SeedArc's bitwise CRC32C (copied loop from core/archive.cpp) vs a table version.
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

static std::uint32_t bitwise(const unsigned char *p, std::size_t n) {
    std::uint32_t crc = 0xffffffffU;
    for (std::size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1U) != 0 ? 0x82f63b78U : 0U);
        }
    }
    return crc ^ 0xffffffffU;
}

static std::array<std::array<std::uint32_t, 256>, 8> make_tables() {
    std::array<std::array<std::uint32_t, 256>, 8> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ ((c & 1U) ? 0x82f63b78U : 0U);
        t[0][i] = c;
    }
    for (std::uint32_t i = 0; i < 256; ++i)
        for (int s = 1; s < 8; ++s) t[s][i] = (t[s - 1][i] >> 8) ^ t[0][t[s - 1][i] & 0xff];
    return t;
}
static const auto T = make_tables();

static std::uint32_t slice8(const unsigned char *p, std::size_t n) {
    std::uint32_t crc = 0xffffffffU;
    while (n >= 8) {
        std::uint32_t lo = crc ^ (p[0] | p[1] << 8 | p[2] << 16 | std::uint32_t(p[3]) << 24);
        std::uint32_t hi = p[4] | p[5] << 8 | p[6] << 16 | std::uint32_t(p[7]) << 24;
        crc = T[7][lo & 0xff] ^ T[6][(lo >> 8) & 0xff] ^ T[5][(lo >> 16) & 0xff] ^ T[4][lo >> 24] ^
              T[3][hi & 0xff] ^ T[2][(hi >> 8) & 0xff] ^ T[1][(hi >> 16) & 0xff] ^ T[0][hi >> 24];
        p += 8;
        n -= 8;
    }
    while (n--) crc = (crc >> 8) ^ T[0][(crc ^ *p++) & 0xff];
    return crc ^ 0xffffffffU;
}

int main() {
    std::vector<unsigned char> buf(256u << 20);
    std::uint64_t x = 0x9e3779b97f4a7c15ULL;
    for (auto &b : buf) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; b = static_cast<unsigned char>(x); }
    for (auto [name, f] : {std::pair{"bitwise", &bitwise}, std::pair{"slice8", &slice8}}) {
        auto t0 = std::chrono::steady_clock::now();
        auto c = f(buf.data(), buf.size());
        double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%-8s crc=%08x  %.3f s  %.0f MB/s\n", name, c, s, buf.size() / s / 1e6);
    }
}
