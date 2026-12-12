// SPDX-License-Identifier: GPL-3.0-or-later
// Where extraction time goes (research/experiments/20261212-lzma2-asm-stages-main-001): one archive,
// R repetitions, each measured in stages with the public API plus the frame decoder:
//
//   seedarc_extract_stages ARCHIVE WORK_DIR --jobs N|auto [--reps R]
//
// Per repetition, in this order (warm page cache after the first read):
//   read_s     the archive file read sequentially in 1 MiB pieces;
//   decode_s   every frame read and decoded by codec::decompress_solid_codec on this thread
//              (the product's decoder, one frame at a time), timed per call; crc_s the CRC32C of
//              each decoded frame (the per-file checks cover the same bytes);
//   verify_s   verify_archive with the given jobs;
//   extract_*  extract_archive into WORK_DIR/out with decode_jobs = write_jobs = jobs, split by
//              the progress reports: pre (open, index, pick, staging, directories) until the
//              decoding phase starts; decode_write (decode, check, write the staged files);
//              check (staged files re-read); publish (rename into place) until the call returns.
//              The output is then removed, untimed.
// One JSON line per repetition on stdout; exit 0 only if every call succeeded.
#include "codec/solid.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/decode.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
namespace fs = std::filesystem;
namespace sx = seedarc::experimental;
using Clock = std::chrono::steady_clock;

double since(Clock::time_point t0, Clock::time_point t1) {
    return std::chrono::duration<double>(t1 - t0).count();
}

[[noreturn]] void fail(const std::string &what) {
    std::printf("{\"ok\": false, \"error\": \"%s\"}\n", what.c_str());
    std::exit(1);
}

double read_whole(const fs::path &archive, std::uint64_t &bytes) {
    std::ifstream in(archive, std::ios::binary);
    if (!in) {
        fail("cannot open the archive");
    }
    std::vector<char> buffer(std::size_t{1} << 20);
    bytes = 0;
    const auto t0 = Clock::now();
    while (in.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || in.gcount() > 0) {
        bytes += static_cast<std::uint64_t>(in.gcount());
    }
    return since(t0, Clock::now());
}

struct FrameTimes {
    double decode_s = 0;
    double crc_s = 0;
    std::uint64_t raw = 0;
    std::uint64_t frames = 0;
    std::uint32_t crc_sink = 0; // keeps the CRC calls from being optimized out
};

FrameTimes decode_frames(const fs::path &archive) {
    auto a = sx::solid::open_archive(archive);
    if (!a) {
        fail("open: " + a.error().message);
    }
    std::ifstream in(archive, std::ios::binary);
    FrameTimes t;
    std::vector<std::byte> stored;
    std::vector<std::byte> raw;
    for (const auto &f : a->index.frames) {
        stored.resize(static_cast<std::size_t>(f.stored));
        in.seekg(static_cast<std::streamoff>(f.offset));
        if (!in.read(reinterpret_cast<char *>(stored.data()), static_cast<std::streamsize>(stored.size()))) {
            fail("cannot read a frame");
        }
        raw.resize(static_cast<std::size_t>(f.raw));
        const auto codec = a->index.generation_of(f).recipe.fields.codec;
        const auto t0 = Clock::now();
        if (auto r = sx::codec::decompress_solid_codec(codec, stored, raw); !r) {
            fail("decode: " + r.error().message);
        }
        const auto t1 = Clock::now();
        t.crc_sink ^= sx::crc32c(raw);
        const auto t2 = Clock::now();
        t.decode_s += since(t0, t1);
        t.crc_s += since(t1, t2);
        t.raw += f.raw;
        ++t.frames;
    }
    return t;
}

struct Mark {
    sx::ProgressPhase phase;
    Clock::time_point at;
};
} // namespace

int main(int argc, char **argv) {
    if (argc < 5 || std::string_view{argv[3]} != "--jobs") {
        std::fprintf(stderr, "usage: seedarc_extract_stages ARCHIVE WORK_DIR --jobs N|auto [--reps R]\n");
        return 2;
    }
    const fs::path archive = argv[1];
    const fs::path work = argv[2];
    const std::string_view jobs_text = argv[4];
    const std::size_t jobs = jobs_text == "auto"
                                 ? std::min<std::size_t>(std::max(1U, std::thread::hardware_concurrency()), 8)
                                 : static_cast<std::size_t>(std::stoul(std::string{jobs_text}));
    const int reps = argc >= 7 && std::string_view{argv[5]} == "--reps" ? std::stoi(argv[6]) : 1;
    if (jobs < 1 || reps < 1) {
        fail("bad arguments");
    }
    const auto out = work / "out";
    std::error_code ec;
    if (fs::exists(out, ec)) {
        fail("the output directory exists already");
    }
    for (int rep = 1; rep <= reps; ++rep) {
        std::uint64_t archive_bytes = 0;
        const double read_s = read_whole(archive, archive_bytes);
        const auto frames = decode_frames(archive);

        sx::VerifyOptions vo;
        vo.jobs = jobs;
        const auto v0 = Clock::now();
        const auto verified = sx::verify_archive(archive, vo);
        const double verify_s = since(v0, Clock::now());
        if (!verified) {
            fail("verify: " + verified.error().message);
        }

        std::vector<Mark> marks;
        marks.reserve(4096);
        sx::ExtractOptions eo;
        eo.decode_jobs = jobs;
        eo.write_jobs = jobs;
        eo.on_progress = [&marks](const sx::Progress &p) { marks.push_back({p.phase, Clock::now()}); };
        const auto e0 = Clock::now();
        const auto extracted = sx::extract_archive(archive, out, {}, eo);
        const auto e1 = Clock::now();
        if (!extracted) {
            fail("extract: " + extracted.error().message);
        }
        std::optional<Clock::time_point> dec_first, dec_last, chk_first, chk_last;
        for (const auto &m : marks) {
            auto &first = m.phase == sx::ProgressPhase::decoding ? dec_first : chk_first;
            auto &last = m.phase == sx::ProgressPhase::decoding ? dec_last : chk_last;
            if (!first) {
                first = m.at;
            }
            last = m.at;
        }
        if (!dec_first || !chk_first) {
            fail("missing progress phases");
        }
        fs::remove_all(out, ec);
        if (ec) {
            fail("cannot remove the output: " + ec.message());
        }
        std::printf("{\"ok\": true, \"rep\": %d, \"jobs\": %zu, \"archive_bytes\": %llu, \"frames\": %llu, "
                    "\"raw_bytes\": %llu, \"files\": %llu, \"read_s\": %.4f, \"decode_s\": %.4f, "
                    "\"crc_s\": %.4f, \"verify_s\": %.4f, \"extract_s\": %.4f, \"extract_pre_s\": %.4f, "
                    "\"extract_decode_write_s\": %.4f, \"extract_gap_s\": %.4f, \"extract_check_s\": %.4f, "
                    "\"extract_publish_s\": %.4f, \"crc_sink\": %u}\n",
                    rep, jobs, static_cast<unsigned long long>(archive_bytes),
                    static_cast<unsigned long long>(frames.frames), static_cast<unsigned long long>(frames.raw),
                    static_cast<unsigned long long>(extracted->files), read_s, frames.decode_s, frames.crc_s,
                    verify_s, since(e0, e1), since(e0, *dec_first), since(*dec_first, *dec_last),
                    since(*dec_last, *chk_first), since(*chk_first, *chk_last), since(*chk_last, e1),
                    frames.crc_sink);
        std::fflush(stdout);
    }
    return 0;
}
