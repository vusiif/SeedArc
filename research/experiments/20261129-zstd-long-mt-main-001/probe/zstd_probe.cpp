// SPDX-License-Identifier: GPL-3.0-or-later
// DEV-055 spike: Zstd with long windows and multithreading on one solid-frame stand-in.
//
//   zstd_probe LIST LEVEL WINDOW_LOG LDM WORKERS JOB_MIB OVERLAP_LOG
//
// LIST: one file path per line, concatenated in that order (the same stand-in as DEV-054).
// LEVEL 1-22; WINDOW_LOG 10-31; LDM 0 = zstd's automatic choice (on for btopt+ with a window of
// 2^27 or more), 1 = on, 2 = off; WORKERS 0 = single-threaded API, N >= 1 = ZSTD_c_nbWorkers;
// JOB_MIB 0 = zstd's default job size, else ZSTD_c_jobSize in MiB; OVERLAP_LOG -1 = default,
// else ZSTD_c_overlapLog 0-9. The frame records the content size and no checksum, as
// SeedArc's solid frames. The output is decoded with windowLogMax = WINDOW_LOG and compared with
// the input byte for byte. Prints one JSON line. Research only; not built by the project CMake.
#include <zstd.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

[[noreturn]] void fail(const std::string &what) {
    std::cerr << "zstd_probe: " << what << '\n';
    std::exit(1);
}

long long number(const char *text) {
    char *end = nullptr;
    const auto v = std::strtoll(text, &end, 10);
    if (end == text || *end != '\0') {
        fail(std::string("not a number: ") + text);
    }
    return v;
}

void check(std::size_t code, const char *what) {
    if (ZSTD_isError(code)) {
        fail(std::string(what) + ": " + ZSTD_getErrorName(code));
    }
}

std::vector<char> load(const char *list) {
    std::ifstream names(list);
    std::vector<char> all;
    for (std::string path; std::getline(names, path);) {
        if (path.empty()) {
            continue;
        }
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            fail("cannot open " + path);
        }
        all.insert(all.end(), std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        if (all.size() > (std::uint64_t{1} << 30)) {
            fail("input above 1 GiB");
        }
    }
    if (all.empty()) {
        fail("empty input");
    }
    return all;
}

// FNV-1a 64 is enough to tell outputs apart here; the files are also compared by size.
std::string fnv(const std::vector<char> &data) {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (const auto c : data) {
        h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ULL;
    }
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(h));
    return text;
}

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

} // namespace

int main(int argc, char **argv) {
    if (argc != 8) {
        fail("usage: zstd_probe LIST LEVEL WINDOW_LOG LDM WORKERS JOB_MIB OVERLAP_LOG");
    }
    const auto in = load(argv[1]);
    const int level = static_cast<int>(number(argv[2]));
    const int window = static_cast<int>(number(argv[3]));
    const int ldm = static_cast<int>(number(argv[4]));
    const int workers = static_cast<int>(number(argv[5]));
    const auto job = number(argv[6]);
    const int overlap = static_cast<int>(number(argv[7]));
    ZSTD_CCtx *cctx = ZSTD_createCCtx();
    if (!cctx) {
        fail("ZSTD_createCCtx");
    }
    check(ZSTD_CCtx_setParameter(cctx, ZSTD_c_compressionLevel, level), "level");
    check(ZSTD_CCtx_setParameter(cctx, ZSTD_c_windowLog, window), "windowLog");
    check(ZSTD_CCtx_setParameter(cctx, ZSTD_c_checksumFlag, 0), "checksum");
    check(ZSTD_CCtx_setParameter(cctx, ZSTD_c_contentSizeFlag, 1), "contentSize");
    check(ZSTD_CCtx_setParameter(cctx, ZSTD_c_enableLongDistanceMatching, ldm), "ldm");
    check(ZSTD_CCtx_setParameter(cctx, ZSTD_c_nbWorkers, workers), "nbWorkers");
    if (job > 0) {
        check(ZSTD_CCtx_setParameter(cctx, ZSTD_c_jobSize, static_cast<int>(job << 20)), "jobSize");
    }
    if (overlap >= 0) {
        check(ZSTD_CCtx_setParameter(cctx, ZSTD_c_overlapLog, overlap), "overlapLog");
    }
    std::vector<char> out(ZSTD_compressBound(in.size()));
    const auto t0 = Clock::now();
    const auto size = ZSTD_compress2(cctx, out.data(), out.size(), in.data(), in.size());
    const auto encode_ms = ms_since(t0);
    check(size, "compress");
    out.resize(size);
    ZSTD_freeCCtx(cctx);

    ZSTD_DCtx *dctx = ZSTD_createDCtx();
    check(ZSTD_DCtx_setParameter(dctx, ZSTD_d_windowLogMax, window), "windowLogMax");
    std::vector<char> back(in.size());
    const auto t1 = Clock::now();
    const auto got = ZSTD_decompressDCtx(dctx, back.data(), back.size(), out.data(), out.size());
    const auto decode_ms = ms_since(t1);
    ZSTD_freeDCtx(dctx);
    const bool ok = !ZSTD_isError(got) && got == in.size() && back == in;
    std::cout << "{\"mode\":\"zstd " << level << " wlog" << window << " ldm" << ldm << " w" << workers << " job"
              << job << " ov" << overlap << "\",\"level\":" << level << ",\"window_log\":" << window
              << ",\"ldm\":" << ldm << ",\"workers\":" << workers << ",\"job_mib\":" << job
              << ",\"overlap_log\":" << overlap << ",\"input_bytes\":" << in.size() << ",\"input_fnv\":\""
              << fnv(in) << "\",\"output_bytes\":" << out.size() << ",\"output_fnv\":\"" << fnv(out)
              << "\",\"encode_ms\":" << static_cast<long long>(encode_ms)
              << ",\"decode_ms\":" << static_cast<long long>(decode_ms) << ",\"round_trip\":" << (ok ? "true" : "false")
              << ",\"zstd\":\"" << ZSTD_versionString() << "\"}\n";
    return ok ? 0 : 3;
}
