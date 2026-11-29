// SPDX-License-Identifier: GPL-3.0-or-later
// DEV-054 spike: LZMA SDK (7-Zip, public domain) LZMA2 encoder next to liblzma on one buffer.
//
//   lzma_sdk_probe LIST xz LEVEL EXTREME DICT
//   lzma_sdk_probe LIST sdk LEVEL FB MC DICT MF_THREADS BLOCK BLOCK_THREADS
//
// LIST: one file path per line; the files are concatenated in that order into one buffer (the
// stand-in for one solid frame). xz: liblzma raw LZMA2 with lzma_lzma_preset(LEVEL | EXTREME) and
// dict_size = DICT, as SeedArc's compress_solid_codec. sdk: Lzma2Enc with level, fb, mc, BT4,
// 4 hash bytes, lc3 lp0 pb2, dictSize = DICT, numThreads = MF_THREADS (1, or 2: match finder
// in its own thread), blockSize = BLOCK (0 = solid stream; otherwise LZMA2 restarts every BLOCK
// bytes) and numBlockThreads = BLOCK_THREADS. Either output is decoded with liblzma's raw LZMA2
// decoder, as SeedArc reads a frame, and compared with the input byte for byte.
// Prints one JSON line. Research only; not built by the project CMake (needs the SDK sources).
#include <lzma.h>

extern "C" {
#include "Alloc.h"
#include "Lzma2Enc.h"
#include "Sha256.h"
}

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

[[noreturn]] void fail(const std::string &what) {
    std::cerr << "lzma_sdk_probe: " << what << '\n';
    std::exit(1);
}

std::uint64_t number(const char *text) {
    char *end = nullptr;
    const auto v = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0') {
        fail(std::string("not a number: ") + text);
    }
    return v;
}

std::string sha256(const std::vector<std::uint8_t> &data) {
    CSha256 ctx;
    Sha256_Init(&ctx);
    Sha256_Update(&ctx, data.data(), data.size());
    std::uint8_t digest[SHA256_DIGEST_SIZE];
    Sha256_Final(&ctx, digest);
    std::string hex;
    for (const auto b : digest) {
        char two[3];
        std::snprintf(two, sizeof two, "%02x", b);
        hex += two;
    }
    return hex;
}

std::vector<std::uint8_t> load(const char *list) {
    std::ifstream names(list);
    std::vector<std::uint8_t> all;
    for (std::string path; std::getline(names, path);) {
        if (path.empty()) {
            continue;
        }
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            fail("cannot open " + path);
        }
        const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        all.insert(all.end(), bytes.begin(), bytes.end());
        if (all.size() > (std::uint64_t{1} << 30)) {
            fail("input above 1 GiB");
        }
    }
    if (all.empty()) {
        fail("empty input");
    }
    return all;
}

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

std::vector<std::uint8_t> encode_xz(const std::vector<std::uint8_t> &in, std::uint32_t level, bool extreme,
                                    std::uint32_t dict) {
    lzma_options_lzma options{};
    if (lzma_lzma_preset(&options, level | (extreme ? LZMA_PRESET_EXTREME : 0U)) != 0) {
        fail("bad preset");
    }
    options.dict_size = std::min<std::uint64_t>(dict, std::max<std::uint64_t>(in.size(), LZMA_DICT_SIZE_MIN));
    const lzma_filter filters[2] = {{LZMA_FILTER_LZMA2, &options}, {LZMA_VLI_UNKNOWN, nullptr}};
    std::vector<std::uint8_t> out(lzma_block_buffer_bound(in.size()));
    std::size_t written = 0;
    if (lzma_raw_buffer_encode(filters, nullptr, in.data(), in.size(), out.data(), &written, out.size()) != LZMA_OK) {
        fail("liblzma encode failed");
    }
    out.resize(written);
    return out;
}

std::vector<std::uint8_t> encode_sdk(const std::vector<std::uint8_t> &in, int level, int fb, std::uint32_t mc,
                                     std::uint32_t dict, int mf_threads, std::uint64_t block, int block_threads) {
    CLzma2EncProps props;
    Lzma2EncProps_Init(&props);
    props.lzmaProps.level = level;
    props.lzmaProps.dictSize = dict;
    props.lzmaProps.lc = 3;
    props.lzmaProps.lp = 0;
    props.lzmaProps.pb = 2;
    props.lzmaProps.algo = 1;
    props.lzmaProps.fb = fb;
    props.lzmaProps.btMode = 1;
    props.lzmaProps.numHashBytes = 4;
    props.lzmaProps.mc = mc;
    props.lzmaProps.numThreads = mf_threads;
    props.lzmaProps.reduceSize = in.size();
    props.blockSize = block == 0 ? LZMA2_ENC_PROPS_BLOCK_SIZE_SOLID : block;
    props.numBlockThreads_Max = block_threads;
    props.numBlockThreads_Reduced = block_threads;
    props.numTotalThreads = mf_threads * block_threads;
    const auto enc = Lzma2Enc_Create(&g_Alloc, &g_BigAlloc);
    if (!enc) {
        fail("Lzma2Enc_Create");
    }
    if (Lzma2Enc_SetProps(enc, &props) != SZ_OK) {
        fail("Lzma2Enc_SetProps");
    }
    Lzma2Enc_SetDataSize(enc, in.size());
    std::vector<std::uint8_t> out(lzma_block_buffer_bound(in.size()) + (1U << 20));
    std::size_t size = out.size();
    const auto res = Lzma2Enc_Encode2(enc, nullptr, out.data(), &size, nullptr, in.data(), in.size(), nullptr);
    Lzma2Enc_Destroy(enc);
    if (res != SZ_OK) {
        fail("Lzma2Enc_Encode2: " + std::to_string(res));
    }
    out.resize(size);
    return out;
}

bool decode_matches(const std::vector<std::uint8_t> &frame, const std::vector<std::uint8_t> &in) {
    lzma_options_lzma options{};
    options.dict_size = static_cast<std::uint32_t>(std::max<std::uint64_t>(in.size(), LZMA_DICT_SIZE_MIN));
    const lzma_filter filters[2] = {{LZMA_FILTER_LZMA2, &options}, {LZMA_VLI_UNKNOWN, nullptr}};
    std::vector<std::uint8_t> out(in.size());
    std::size_t consumed = 0, produced = 0;
    const auto r = lzma_raw_buffer_decode(filters, nullptr, frame.data(), &consumed, frame.size(), out.data(),
                                          &produced, out.size());
    return r == LZMA_OK && consumed == frame.size() && produced == in.size() && out == in;
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 3) {
        fail("usage: see the header comment");
    }
    const std::string mode = argv[2];
    const auto in = load(argv[1]);
    std::vector<std::uint8_t> out;
    std::string label;
    const auto t0 = Clock::now();
    if (mode == "xz" && argc == 6) {
        out = encode_xz(in, static_cast<std::uint32_t>(number(argv[3])), number(argv[4]) != 0,
                        static_cast<std::uint32_t>(number(argv[5])));
        label = std::string("xz ") + argv[3] + (number(argv[4]) ? "e" : "") + " dict " + argv[5];
    } else if (mode == "sdk" && argc == 10) {
        out = encode_sdk(in, static_cast<int>(number(argv[3])), static_cast<int>(number(argv[4])),
                         static_cast<std::uint32_t>(number(argv[5])), static_cast<std::uint32_t>(number(argv[6])),
                         static_cast<int>(number(argv[7])), number(argv[8]), static_cast<int>(number(argv[9])));
        label = std::string("sdk l") + argv[3] + " fb" + argv[4] + " mc" + argv[5] + " dict " + argv[6] + " mf" +
                argv[7] + " block " + argv[8] + " x" + argv[9];
    } else {
        fail("bad arguments");
    }
    const auto encode_ms = ms_since(t0);
    // Optional: keep the raw LZMA2 stream for a chunk-by-chunk comparison (LZMA_PROBE_OUT=FILE).
    if (const char *keep = std::getenv("LZMA_PROBE_OUT"); keep != nullptr && *keep != '\0') {
        std::ofstream file(keep, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(out.data()), static_cast<std::streamsize>(out.size()));
        if (!file) {
            fail(std::string("cannot write ") + keep);
        }
    }
    const auto t1 = Clock::now();
    const bool ok = decode_matches(out, in);
    const auto decode_ms = ms_since(t1);
    std::cout << "{\"mode\":\"" << label << "\",\"input_bytes\":" << in.size() << ",\"input_sha256\":\""
              << sha256(in) << "\",\"output_bytes\":" << out.size() << ",\"output_sha256\":\"" << sha256(out)
              << "\",\"encode_ms\":" << static_cast<std::uint64_t>(encode_ms)
              << ",\"decode_ms\":" << static_cast<std::uint64_t>(decode_ms)
              << ",\"liblzma_round_trip\":" << (ok ? "true" : "false") << "}\n";
    return ok ? 0 : 3;
}
