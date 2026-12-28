// SPDX-License-Identifier: GPL-3.0-or-later
// Research only (research/ideas/photo-egg-r0.md, step 2): what Brunsli needs to pack one JPEG,
// computed from the file before the large allocations, next to what the process really took.
//   brunsli_mem api|tight <in.jpg> <out>        pack; "api" sizes the output as EncodeBrunsli does,
//                                               "tight" gives it only the size of the JPEG
//   brunsli_mem cut <in.jpg> <out> <bytes>     pack into a buffer of that size
//   brunsli_mem dec <in.brn> <out> <raw size>   restore
#include <brunsli/brunsli_decode.h>
#include <brunsli/brunsli_encode.h>
#include <brunsli/decode.h>
#include <brunsli/jpeg_data_reader.h>
#include <c/enc/state.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <new>
#include <string>
#include <vector>
#define NOMINMAX
#include <psapi.h>
#include <windows.h>

using Bytes = std::vector<std::uint8_t>;
using U = std::uint64_t;

static size_t sink(void *out, const std::uint8_t *data, size_t size) {
    auto &v = *static_cast<Bytes *>(out);
    if (size > v.capacity() - v.size())
        return 0; // more than the size on record
    v.insert(v.end(), data, data + size);
    return size;
}

static PROCESS_MEMORY_COUNTERS memory() {
    PROCESS_MEMORY_COUNTERS m{};
    m.cb = sizeof m;
    GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m);
    return m;
}

static int run(int argc, char **argv) {
    const std::string mode = argc > 3 ? argv[1] : "";
    Bytes in;
    {
        std::ifstream f(argv[2], std::ios::binary | std::ios::ate);
        in.resize(static_cast<size_t>(f.tellg()));
        f.seekg(0);
        f.read(reinterpret_cast<char *>(in.data()), static_cast<std::streamsize>(in.size()));
    }
    Bytes out;
    U blocks = 0, sampled = 0, nonzero = 0, words = 0, buffer = 0, parts = 0;
    bool ok = false;
    const auto start = std::chrono::steady_clock::now();
    if (mode == "dec" && argc == 5) {
        out.reserve(std::strtoull(argv[4], nullptr, 10));
        ok = DecodeBrunsli(in.size(), in.data(), &out, sink) == 1;
    } else if (mode == "api" || mode == "tight" || (mode == "cut" && argc == 5)) {
        brunsli::JPEGData jpg;
        if (brunsli::ReadJpeg(in.data(), in.size(), brunsli::JPEG_READ_ALL, &jpg)) {
            parts = jpg.components.size();
            for (const auto &c : jpg.components) {
                const U n = c.num_blocks;
                U nz = 0, some = 0;
                for (U b = 0; b < n; ++b) {
                    U k = 0;
                    for (int i = 1; i < 64; ++i)
                        k += c.coeffs[b * 64 + i] != 0;
                    nz += k;
                    if (b % 5 == 0)
                        some += k + (c.coeffs[b * 64] != 0); // as SampleNumNonZeros counts
                }
                blocks += n;
                nonzero += nz;
                const U guess = n < 1024 ? 64 * n : some * 5;
                sampled += guess;
                words += 2 * guess + 1024 + 3 * n;
            }
            buffer = mode == "cut"     ? std::strtoull(argv[4], nullptr, 10)
                     : mode == "tight" ? in.size()
                                       : brunsli::GetMaximumBrunsliEncodedSize(jpg);
            out.resize(buffer);
            size_t n = out.size();
            ok = brunsli::BrunsliEncodeJpeg(jpg, out.data(), &n);
            out.resize(ok ? n : 0);
        }
    } else {
        return 2;
    }
    const double wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const auto m = memory();
    if (ok)
        std::ofstream(argv[3], std::ios::binary)
            .write(reinterpret_cast<const char *>(out.data()),
                   static_cast<std::streamsize>(out.size()));
    std::printf("{\"ok\":%s,\"wall\":%.4f,\"commit\":%llu,\"resident\":%llu,\"parts\":%llu,"
                "\"blocks\":%llu,\"sampled\":%llu,"
                "\"nonzero\":%llu,\"words\":%llu,\"buffer\":%llu,\"histogram\":%zu}\n",
                ok ? "true" : "false", wall, U(m.PeakPagefileUsage), U(m.PeakWorkingSetSize), parts,
                blocks, sampled, nonzero, words, buffer, sizeof(brunsli::internal::enc::Histogram));
    return ok ? 0 : 3;
}

int main(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::bad_alloc &) {
        return 4; // the memory cap of the caller
    }
}
