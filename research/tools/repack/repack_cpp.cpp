// SPDX-License-Identifier: GPL-3.0-or-later
// repack_cpp benc|bdec|pre|post <in> <out>: Brunsli, and the 2018 C++ preflate as a control.
// The same files and output as src/main.rs.
#include <brunsli/decode.h>
#include <brunsli/encode.h>
#if WITH_PREFLATE
#include <preflate.h>
#endif

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <new>
#include <string>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

using Bytes = std::vector<unsigned char>;

static double cpu_seconds() {
#ifdef _WIN32
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    const auto ticks = [](FILETIME t) {
        return double((std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime);
    };
    return (ticks(k) + ticks(u)) * 1e-7;
#else
    return double(std::clock()) / CLOCKS_PER_SEC;
#endif
}

static size_t sink(void *out, const std::uint8_t *data, size_t size) {
    auto &v = *static_cast<Bytes *>(out);
    v.insert(v.end(), data, data + size);
    return size;
}

static std::vector<Bytes> read_blobs(const Bytes &d) {
    std::vector<Bytes> out;
    for (size_t at = 0; at + 4 <= d.size();) {
        const size_t n =
            d[at] | size_t(d[at + 1]) << 8 | size_t(d[at + 2]) << 16 | size_t(d[at + 3]) << 24;
        out.emplace_back(d.begin() + at + 4, d.begin() + at + 4 + n);
        at += 4 + n;
    }
    return out;
}

static void put(Bytes &out, const Bytes &b) {
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<unsigned char>(b.size() >> (8 * i)));
    out.insert(out.end(), b.begin(), b.end());
}

static int run(int argc, char **argv) {
    if (argc != 4)
        return 2;
    const std::string mode = argv[1];
    std::ifstream file(argv[2], std::ios::binary);
    const Bytes in((std::istreambuf_iterator<char>(file)), {});
    const auto blobs = mode == "pre" || mode == "post" ? read_blobs(in) : std::vector<Bytes>{};
    Bytes out;
    bool ok = true;
    const auto wall = std::chrono::steady_clock::now();
    const double cpu = cpu_seconds();
    if (mode == "benc") {
        ok = EncodeBrunsli(in.size(), in.data(), &out, sink) == 1;
    } else if (mode == "bdec") {
        ok = DecodeBrunsli(in.size(), in.data(), &out, sink) == 1;
#if WITH_PREFLATE
    } else if (mode == "pre") {
        for (const auto &s : blobs) {
            Bytes plain, diff;
            const bool good = preflate_decode(plain, diff, s);
            const std::string why = good ? "" : "refused";
            put(out, Bytes(why.begin(), why.end()));
            put(out, good ? plain : Bytes{});
            put(out, good ? diff : Bytes{});
        }
    } else if (mode == "post") {
        for (size_t i = 0; ok && i + 1 < blobs.size(); i += 2) {
            Bytes s;
            ok = preflate_reencode(s, blobs[i + 1], blobs[i]);
            put(out, s);
        }
#endif
    } else {
        return 2;
    }
    const double w = std::chrono::duration<double>(std::chrono::steady_clock::now() - wall).count();
    const double c = cpu_seconds() - cpu;
    if (!ok) {
        std::printf("{\"error\":\"refused\",\"wall\":%.6f,\"cpu\":%.6f}\n", w, c);
        return 3;
    }
    std::ofstream(argv[3], std::ios::binary)
        .write(reinterpret_cast<const char *>(out.data()),
               static_cast<std::streamsize>(out.size()));
    std::printf("{\"wall\":%.6f,\"cpu\":%.6f}\n", w, c);
    return 0;
}

int main(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::bad_alloc &) {
        return 4; // the memory cap of the caller
    }
}
