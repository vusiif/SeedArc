// SPDX-License-Identifier: GPL-3.0-or-later
// LZMA2 bench for research/experiments/20261212-lzma2-mt-india-main-001 (7-Zip gap items 1 and 2).
// Not part of the build: the task script compiles it with the vendored SDK encoder subset, the
// SDK 26.06 decoder files (LzmaDec, Lzma2Dec, Lzma2DecMt) and the pinned liblzma.
//
//   lzma2_bench encode IN OUT --dict-mib D --block-mib B|0 --threads T [--limit BYTES]
//       Encodes the first LIMIT bytes of IN (all when absent) with the settings of
//       core/codec/lzma_sdk.cpp (preset 9e, match finder in its own thread), except that the input
//       is cut into blocks of B MiB (0 = one solid block, as production) encoded by T block
//       threads. OUT = one LZMA2 properties byte, then the raw LZMA2 stream.
//   lzma2_bench decode IN ORIGINAL --impl liblzma|sdk|sdkmt [--threads T] [--limit BYTES]
//       Decodes IN (as written by encode) and compares the result with ORIGINAL's first LIMIT
//       bytes. liblzma = lzma_raw_buffer_decode as production; sdk = Lzma2Dec_DecodeToBuf;
//       sdkmt = Lzma2DecMt_Decode with T threads.
//
// Prints one JSON line; wall_s covers only the codec call. Exit 0 on success, 1 on any failure.
#include <lzma.h>

extern "C" {
#include "Alloc.h"
#include "Lzma2Dec.h"
#include "Lzma2DecMt.h"
#include "Lzma2Enc.h"
}

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

[[noreturn]] void fail(const std::string &what) {
    std::printf("{\"ok\": false, \"error\": \"%s\"}\n", what.c_str());
    std::exit(1);
}

std::vector<unsigned char> read_file(const char *path, std::uint64_t limit) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        fail(std::string("cannot open ") + path);
    }
    auto size = static_cast<std::uint64_t>(in.tellg());
    if (limit != 0 && limit < size) {
        size = limit;
    }
    std::vector<unsigned char> data(static_cast<std::size_t>(size));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(size))) {
        fail(std::string("cannot read ") + path);
    }
    return data;
}

std::string arg(int argc, char **argv, std::string_view name, const char *fallback) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (name == argv[i]) {
            return argv[i + 1];
        }
    }
    if (fallback == nullptr) {
        fail("missing " + std::string(name));
    }
    return fallback;
}

double seconds(Clock::time_point t0) {
    return std::chrono::duration<double>(Clock::now() - t0).count();
}

int encode(int argc, char **argv) {
    const std::uint64_t limit = std::stoull(arg(argc, argv, "--limit", "0"));
    const auto input = read_file(argv[2], limit);
    const std::uint32_t dict = static_cast<std::uint32_t>(std::stoul(arg(argc, argv, "--dict-mib", nullptr))) << 20;
    const std::uint64_t block = std::stoull(arg(argc, argv, "--block-mib", nullptr)) << 20;
    const int threads = std::stoi(arg(argc, argv, "--threads", nullptr));
    if (input.empty() || threads < 1 || threads > 8) {
        fail("bad arguments");
    }

    // Same mapping as compress_lzma2_sdk: liblzma's preset 9e, the dictionary capped at the input.
    lzma_options_lzma options{};
    if (lzma_lzma_preset(&options, 9U | LZMA_PRESET_EXTREME) != 0) {
        fail("preset");
    }
    options.dict_size = dict;
    if (options.dict_size > input.size()) {
        options.dict_size = static_cast<std::uint32_t>(
            input.size() < LZMA_DICT_SIZE_MIN ? LZMA_DICT_SIZE_MIN : input.size());
    }
    const bool bt = options.mf == LZMA_MF_BT2 || options.mf == LZMA_MF_BT3 || options.mf == LZMA_MF_BT4;
    CLzma2EncProps props;
    Lzma2EncProps_Init(&props);
    props.lzmaProps.level = 9;
    props.lzmaProps.dictSize = options.dict_size;
    props.lzmaProps.lc = static_cast<int>(options.lc);
    props.lzmaProps.lp = static_cast<int>(options.lp);
    props.lzmaProps.pb = static_cast<int>(options.pb);
    props.lzmaProps.algo = options.mode == LZMA_MODE_FAST ? 0 : 1;
    props.lzmaProps.fb = static_cast<int>(options.nice_len);
    props.lzmaProps.btMode = bt ? 1 : 0;
    props.lzmaProps.numHashBytes = static_cast<int>(options.mf & 0x0F);
    props.lzmaProps.mc = options.depth != 0 ? options.depth
                                            : (bt ? 16 + options.nice_len / 2 : 4 + options.nice_len / 4);
    props.lzmaProps.numThreads = 2;
    props.lzmaProps.reduceSize = input.size();
    props.blockSize = block == 0 ? LZMA2_ENC_PROPS_BLOCK_SIZE_SOLID : block;
    props.numBlockThreads_Max = threads;
    props.numBlockThreads_Reduced = threads;
    props.numTotalThreads = threads * 2;

    CLzma2EncHandle enc = Lzma2Enc_Create(&g_Alloc, &g_BigAlloc);
    if (enc == nullptr || Lzma2Enc_SetProps(enc, &props) != SZ_OK) {
        fail("encoder setup");
    }
    Lzma2Enc_SetDataSize(enc, input.size());
    const unsigned char prop = Lzma2Enc_WriteProperties(enc);
    std::vector<unsigned char> out(lzma_block_buffer_bound(input.size()) + (std::size_t{1} << 20));
    std::size_t written = out.size();
    const auto t0 = Clock::now();
    const SRes res = Lzma2Enc_Encode2(enc, nullptr, out.data(), &written, nullptr, input.data(),
                                      input.size(), nullptr);
    const double wall = seconds(t0);
    Lzma2Enc_Destroy(enc);
    if (res != SZ_OK || written > out.size()) {
        fail("encode code " + std::to_string(res));
    }
    std::ofstream file(argv[3], std::ios::binary | std::ios::trunc);
    file.put(static_cast<char>(prop));
    file.write(reinterpret_cast<const char *>(out.data()), static_cast<std::streamsize>(written));
    if (!file) {
        fail("cannot write output");
    }
    std::printf("{\"ok\": true, \"raw_bytes\": %zu, \"stream_bytes\": %zu, \"prop\": %u, "
                "\"dict_bytes\": %u, \"wall_s\": %.4f}\n",
                input.size(), written, prop, options.dict_size, wall);
    return 0;
}

struct MemIn {
    ISeqInStream vt;
    const unsigned char *data;
    std::size_t left;
};
struct MemOut {
    ISeqOutStream vt;
    unsigned char *data;
    std::size_t cap;
    std::size_t used;
};

SRes mem_read(ISeqInStreamPtr p, void *buf, size_t *size) {
    auto *s = reinterpret_cast<MemIn *>(const_cast<ISeqInStream *>(p));
    const std::size_t n = *size < s->left ? *size : s->left;
    std::memcpy(buf, s->data, n);
    s->data += n;
    s->left -= n;
    *size = n;
    return SZ_OK;
}

size_t mem_write(ISeqOutStreamPtr p, const void *buf, size_t size) {
    auto *s = reinterpret_cast<MemOut *>(const_cast<ISeqOutStream *>(p));
    if (size > s->cap - s->used) {
        return 0;
    }
    std::memcpy(s->data + s->used, buf, size);
    s->used += size;
    return size;
}

int decode(int argc, char **argv) {
    const std::uint64_t limit = std::stoull(arg(argc, argv, "--limit", "0"));
    const auto packed = read_file(argv[2], 0);
    const auto original = read_file(argv[3], limit);
    const std::string impl = arg(argc, argv, "--impl", nullptr);
    const int threads = std::stoi(arg(argc, argv, "--threads", "1"));
    if (packed.size() < 2) {
        fail("short input");
    }
    const unsigned char prop = packed[0];
    const unsigned char *src = packed.data() + 1;
    const std::size_t src_len = packed.size() - 1;
    std::vector<unsigned char> out(original.size());
    std::size_t out_len = 0;
    int is_mt = 0;
    double wall = 0;

    if (impl == "liblzma") {
        if (prop > 40) {
            fail("bad prop");
        }
        lzma_options_lzma options{};
        options.dict_size = prop == 40 ? UINT32_MAX : (2U | (prop & 1U)) << (prop / 2 + 11);
        const lzma_filter filters[2] = {{LZMA_FILTER_LZMA2, &options}, {LZMA_VLI_UNKNOWN, nullptr}};
        std::size_t in_pos = 0;
        const auto t0 = Clock::now();
        const lzma_ret r = lzma_raw_buffer_decode(filters, nullptr, src, &in_pos, src_len, out.data(),
                                                  &out_len, out.size());
        wall = seconds(t0);
        if (r != LZMA_OK && r != LZMA_STREAM_END) {
            fail("liblzma code " + std::to_string(r));
        }
    } else if (impl == "sdk") {
        CLzma2Dec dec;
        Lzma2Dec_CONSTRUCT(&dec)
        if (Lzma2Dec_Allocate(&dec, prop, &g_Alloc) != SZ_OK) {
            fail("sdk allocate");
        }
        Lzma2Dec_Init(&dec);
        SizeT dest_len = out.size();
        SizeT in_len = src_len;
        ELzmaStatus status{};
        const auto t0 = Clock::now();
        const SRes r = Lzma2Dec_DecodeToBuf(&dec, out.data(), &dest_len, src, &in_len, LZMA_FINISH_END, &status);
        wall = seconds(t0);
        Lzma2Dec_Free(&dec, &g_Alloc);
        if (r != SZ_OK || status != LZMA_STATUS_FINISHED_WITH_MARK) {
            fail("sdk code " + std::to_string(r) + " status " + std::to_string(status));
        }
        out_len = dest_len;
    } else if (impl == "sdkmt") {
        CLzma2DecMtProps props;
        Lzma2DecMtProps_Init(&props);
        props.numThreads = static_cast<unsigned>(threads);
        CLzma2DecMtHandle dec = Lzma2DecMt_Create(&g_AlignedAlloc, &g_BigAlloc);
        if (dec == nullptr) {
            fail("sdkmt create");
        }
        MemIn in{{mem_read}, src, src_len};
        MemOut sink{{mem_write}, out.data(), out.size(), 0};
        const UInt64 size = out.size();
        UInt64 in_processed = 0;
        const auto t0 = Clock::now();
        const SRes r = Lzma2DecMt_Decode(dec, prop, &props, &sink.vt, &size, 1, &in.vt, &in_processed, &is_mt,
                                         nullptr);
        wall = seconds(t0);
        Lzma2DecMt_Destroy(dec);
        if (r != SZ_OK) {
            fail("sdkmt code " + std::to_string(r));
        }
        out_len = sink.used;
    } else {
        fail("unknown impl");
    }
    if (out_len != original.size() || std::memcmp(out.data(), original.data(), out_len) != 0) {
        fail("decoded bytes differ");
    }
    std::printf("{\"ok\": true, \"impl\": \"%s\", \"threads\": %d, \"is_mt\": %d, \"raw_bytes\": %zu, "
                "\"wall_s\": %.4f}\n",
                impl.c_str(), threads, is_mt, out_len, wall);
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    if (argc >= 4 && std::string_view(argv[1]) == "encode") {
        return encode(argc, argv);
    }
    if (argc >= 4 && std::string_view(argv[1]) == "decode") {
        return decode(argc, argv);
    }
    std::fprintf(stderr, "usage: see the comment at the top of lzma2_bench.cpp\n");
    return 2;
}
