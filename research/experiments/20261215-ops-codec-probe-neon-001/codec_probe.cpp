// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone research probe for research/experiments/20261215-ops-codec-probe-neon-001
// (offline-param-search Route B: out-of-space LZMA2 SDK parameters lc/lp/pb, fb/mc, hc4/hc5).
//
// Zero changes to core/ or format v1: links against libseedarc + seedarc_lzma_sdk_c, lays out
// frames identically to core/solid/layout.cpp (one-group UTF-8 order, whole-file dedup, split
// large files, per-file ADR-0019 x86 BCJ via codec::x86_filter_*), encodes each frame with custom
// CLzma2EncProps, and verifies EVERY frame byte-for-byte with product codec::decompress_solid_codec
// plus x86 inverse verification.
//
// Usage:
//   ops_codec_probe <tree_dir> --frame-mib 32|256 --dict-mib 64|128
//       --lc 3 --lp 0 --pb 2 --algo 1 --bt 1 --hb 4 --fb 273 --mc 512
//       [--x86 1|0] [--dedup 1|0] [--jobs 4] [--label NAME]
//   ops_codec_probe <tree_dir> --self-check [--jobs 4]
#include "codec/lzma_sdk.hpp"
#include "codec/solid.hpp"
#include "codec/x86_filter.hpp"
#include "seedarc/crc32c.hpp"

#include <lzma.h>

extern "C" {
#include "Alloc.h"
#include "Lzma2Enc.h"
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace seedarc::experimental;

namespace {
constexpr std::uint64_t MiB = 1ULL << 20;
constexpr int match_finder_threads = 2; // matches core/codec/lzma_sdk.cpp

struct File {
    std::string path;
    std::vector<std::byte> data;
    std::uint32_t crc = 0;
};

struct Piece {
    std::size_t file = 0;
    std::size_t offset = 0;
    std::size_t size = 0;
    bool split = false;
};

struct Frame {
    std::vector<Piece> pieces;
    std::uint64_t raw_bytes = 0;
};

struct LzmaParams {
    int lc = 3;
    int lp = 0;
    int pb = 2;
    int algo = 1;
    int bt_mode = 1;
    int hash_bytes = 4;
    int fb = 273;
    std::uint32_t mc = 512;
    std::uint32_t dict_size = 64U << 20;
};

struct EncoderDeleter {
    void operator()(CLzma2Enc *p) const noexcept { Lzma2Enc_Destroy(p); }
};

std::optional<std::vector<File>> read_tree(const fs::path &root) {
    std::vector<File> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto st = it->symlink_status(ec);
        if (ec || !fs::is_regular_file(st)) {
            continue;
        }
        const auto rel = it->path().lexically_relative(root).generic_u8string();
        File f;
        f.path.assign(reinterpret_cast<const char *>(rel.data()), rel.size());
#ifdef _WIN32
        const fs::path open_path{L"\\\\?\\" + fs::absolute(it->path()).lexically_normal().native()};
#else
        const fs::path &open_path = it->path();
#endif
        std::ifstream in(open_path, std::ios::binary);
        const auto size = it->file_size(ec);
        if (ec || !in) {
            std::fprintf(stderr, "cannot read %s\n", f.path.c_str());
            return std::nullopt;
        }
        f.data.resize(static_cast<std::size_t>(size));
        if (size > 0) {
            in.read(reinterpret_cast<char *>(f.data.data()), static_cast<std::streamsize>(size));
            if (!in) {
                std::fprintf(stderr, "short read %s\n", f.path.c_str());
                return std::nullopt;
            }
        }
        files.push_back(std::move(f));
    }
    if (ec) {
        std::fprintf(stderr, "cannot list %s\n", root.string().c_str());
        return std::nullopt;
    }
    std::ranges::sort(files, {}, &File::path);
    return files;
}

struct LayoutResult {
    std::vector<Frame> frames;
    std::uint64_t total_raw_bytes = 0;
    std::uint64_t dedup_saved_bytes = 0;
};

// Matches core/solid/layout.cpp single-group (g1-r0) layout semantics identically.
LayoutResult build_layout(std::vector<File> &files, std::uint64_t limit, bool dedup) {
    LayoutResult res;
    std::vector<bool> is_alias(files.size(), false);
    if (dedup) {
        std::map<std::size_t, std::size_t> size_counts;
        for (const auto &f : files) {
            if (!f.data.empty()) {
                ++size_counts[f.data.size()];
            }
        }
        std::map<std::pair<std::size_t, std::uint32_t>, std::vector<std::size_t>> by_key;
        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto sz = files[i].data.size();
            if (sz > 0 && size_counts[sz] > 1) {
                files[i].crc = crc32c(files[i].data);
                by_key[{sz, files[i].crc}].push_back(i);
            }
        }
        for (const auto &[key, members] : by_key) {
            if (members.size() <= 1) {
                continue;
            }
            std::vector<std::size_t> firsts{members.front()};
            for (std::size_t m = 1; m < members.size(); ++m) {
                const auto i = members[m];
                bool matched = false;
                for (const auto j : firsts) {
                    if (files[j].data == files[i].data) {
                        is_alias[i] = true;
                        res.dedup_saved_bytes += files[i].data.size();
                        matched = true;
                        break;
                    }
                }
                if (!matched) {
                    firsts.push_back(i);
                }
            }
        }
    }

    bool open = false;
    std::uint64_t budget = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto sz = static_cast<std::uint64_t>(files[i].data.size());
        res.total_raw_bytes += sz;
        if (sz > limit) {
            open = false;
            if (is_alias[i]) {
                continue;
            }
            for (std::uint64_t at = 0; at < sz; at += limit) {
                const auto piece_sz = static_cast<std::size_t>(std::min(limit, sz - at));
                Frame fr;
                fr.pieces.push_back({i, static_cast<std::size_t>(at), piece_sz, true});
                fr.raw_bytes = piece_sz;
                res.frames.push_back(std::move(fr));
            }
            continue;
        }
        if (!open || sz > limit - budget) {
            res.frames.push_back({});
            open = true;
            budget = 0;
        }
        budget += sz;
        if (is_alias[i]) {
            continue;
        }
        auto &fr = res.frames.back();
        fr.pieces.push_back({i, 0, static_cast<std::size_t>(sz), false});
        fr.raw_bytes += sz;
    }
    return res;
}

std::expected<std::vector<std::byte>, std::string>
encode_custom_lzma2(const LzmaParams &p, std::span<const std::byte> input) {
    if (input.empty() || input.size() > codec::max_solid_bytes) {
        return std::unexpected("invalid frame input size");
    }
    if (p.lc < 0 || p.lc > 8 || p.lp < 0 || p.lp > 4 || p.lc + p.lp > 4 || p.pb < 0 || p.pb > 4 ||
        (p.algo != 0 && p.algo != 1) || (p.bt_mode != 0 && p.bt_mode != 1) ||
        p.hash_bytes < 2 || p.hash_bytes > 5 || p.fb < 5 || p.fb > 273 || p.mc < 1) {
        return std::unexpected("invalid LZMA2 parameter values");
    }
    const auto cap = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(input.size(), LZMA_DICT_SIZE_MIN, codec::max_solid_bytes));
    const auto dict = std::min(p.dict_size, cap);

    CLzma2EncProps props;
    Lzma2EncProps_Init(&props);
    props.lzmaProps.level = 9;
    props.lzmaProps.dictSize = dict;
    props.lzmaProps.lc = p.lc;
    props.lzmaProps.lp = p.lp;
    props.lzmaProps.pb = p.pb;
    props.lzmaProps.algo = p.algo;
    props.lzmaProps.fb = p.fb;
    props.lzmaProps.btMode = p.bt_mode;
    props.lzmaProps.numHashBytes = p.hash_bytes;
    props.lzmaProps.mc = p.mc;
    props.lzmaProps.numThreads = match_finder_threads;
    props.lzmaProps.reduceSize = input.size();
    props.blockSize = LZMA2_ENC_PROPS_BLOCK_SIZE_SOLID;
    props.numBlockThreads_Max = 1;
    props.numBlockThreads_Reduced = 1;
    props.numTotalThreads = match_finder_threads;

    std::unique_ptr<CLzma2Enc, EncoderDeleter> encoder{Lzma2Enc_Create(&g_Alloc, &g_BigAlloc)};
    if (!encoder) {
        return std::unexpected("Lzma2Enc_Create out of memory");
    }
    if (const auto r = Lzma2Enc_SetProps(encoder.get(), &props); r != SZ_OK) {
        return std::unexpected("Lzma2Enc_SetProps rejected params: code " + std::to_string(r));
    }
    Lzma2Enc_SetDataSize(encoder.get(), input.size());
    std::vector<std::byte> out(lzma_block_buffer_bound(input.size()) + (std::size_t{1} << 20));
    std::size_t written = out.size();
    const auto res = Lzma2Enc_Encode2(
        encoder.get(), nullptr, reinterpret_cast<Byte *>(out.data()), &written, nullptr,
        reinterpret_cast<const Byte *>(input.data()), input.size(), nullptr);
    encoder.reset();
    if (res != SZ_OK || written > out.size()) {
        return std::unexpected("Lzma2Enc_Encode2 failed: code " + std::to_string(res));
    }
    out.resize(written);
    out.shrink_to_fit();
    return out;
}

struct PreparedFrame {
    std::vector<std::byte> joined;
    std::size_t x86_files = 0;
    std::uint64_t x86_bytes = 0;
    std::vector<std::pair<std::size_t, std::size_t>> filtered_ranges; // offset, size inside joined
};

PreparedFrame prepare_frame(const Frame &fr, const std::vector<File> &files, bool x86) {
    PreparedFrame pf;
    pf.joined.reserve(static_cast<std::size_t>(std::max<std::uint64_t>(fr.raw_bytes, 1)));
    for (const auto &pc : fr.pieces) {
        const auto at = pf.joined.size();
        const auto &src = files[pc.file].data;
        if (pc.size > 0) {
            pf.joined.insert(pf.joined.end(), src.begin() + static_cast<std::ptrdiff_t>(pc.offset),
                             src.begin() + static_cast<std::ptrdiff_t>(pc.offset + pc.size));
        }
        if (x86 && !pc.split) {
            auto view = std::span{pf.joined}.subspan(at, pc.size);
            if (codec::x86_filter_applies(view)) {
                codec::x86_filter_encode(view);
                ++pf.x86_files;
                pf.x86_bytes += pc.size;
                pf.filtered_ranges.emplace_back(at, pc.size);
            }
        }
    }
    if (pf.joined.empty()) {
        pf.joined.push_back(std::byte{0});
    }
    return pf;
}

bool verify_inverse_x86(const Frame &fr, const std::vector<File> &files,
                        std::vector<std::byte> &decoded,
                        const std::vector<std::pair<std::size_t, std::size_t>> &filtered_ranges) {
    for (const auto &[off, sz] : filtered_ranges) {
        codec::x86_filter_decode(std::span{decoded}.subspan(off, sz));
    }
    std::size_t pos = 0;
    for (const auto &pc : fr.pieces) {
        if (pc.size > 0) {
            const auto &src = files[pc.file].data;
            if (std::memcmp(decoded.data() + pos, src.data() + pc.offset, pc.size) != 0) {
                return false;
            }
        }
        pos += pc.size;
    }
    return true;
}

int run_self_check(const fs::path &root, std::size_t jobs) {
    auto files = read_tree(root);
    if (!files || files->empty()) {
        std::fprintf(stderr, "self-check: empty or unreadable tree\n");
        return 1;
    }
    struct Case {
        const char *name;
        std::uint64_t frame_limit;
        std::uint32_t level;
        bool extreme;
        std::uint32_t dict;
        LzmaParams custom;
    };
    const std::vector<Case> cases{
        {"medium-9e-32MiB", 32 * MiB, 9, true, 0,
         LzmaParams{3, 0, 2, 1, 1, 4, 273, 512, 64U << 20}},
        {"level9-32MiB", 32 * MiB, 9, false, 0,
         LzmaParams{3, 0, 2, 1, 1, 4, 64, 48, 64U << 20}},
        {"smaller-9e-256MiB-d128", 256 * MiB, 9, true, 128U << 20,
         LzmaParams{3, 0, 2, 1, 1, 4, 273, 512, 128U << 20}},
    };

    for (const auto &c : cases) {
        auto layout = build_layout(*files, c.frame_limit, true);
        std::atomic<std::size_t> next{0};
        std::atomic<bool> failed{false};
        std::atomic<std::uint64_t> checked_bytes{0};
        const auto workers = std::max<std::size_t>(1, std::min(jobs, layout.frames.size()));
        {
            std::vector<std::jthread> pool;
            for (std::size_t w = 0; w < workers; ++w) {
                pool.emplace_back([&] {
                    for (;;) {
                        const auto f = next.fetch_add(1);
                        if (f >= layout.frames.size() || failed.load()) {
                            return;
                        }
                        auto pf = prepare_frame(layout.frames[f], *files, true);
                        auto prod = codec::compress_lzma2_sdk(c.level, c.extreme, c.dict, pf.joined);
                        auto cust = encode_custom_lzma2(c.custom, pf.joined);
                        if (!prod || !cust || *prod != *cust) {
                            std::fprintf(stderr, "self-check MISMATCH on %s frame %zu\n", c.name, f);
                            failed.store(true);
                            return;
                        }
                        std::vector<std::byte> dec(pf.joined.size());
                        if (auto d = codec::decompress_solid_codec(codec::solid_lzma2, *cust, dec);
                            !d || dec != pf.joined ||
                            !verify_inverse_x86(layout.frames[f], *files, dec, pf.filtered_ranges)) {
                            std::fprintf(stderr, "self-check DECODE FAIL on %s frame %zu\n", c.name,
                                         f);
                            failed.store(true);
                            return;
                        }
                        checked_bytes.fetch_add(cust->size());
                    }
                });
            }
        }
        if (failed.load()) {
            return 1;
        }
        std::printf("{\"self_check\":\"%s\",\"frames\":%zu,\"compressed_frame_bytes\":%llu,\"ok\":true}\n",
                    c.name, layout.frames.size(),
                    static_cast<unsigned long long>(checked_bytes.load()));
    }
    return 0;
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
        if (ch == '"' || ch == '\\') {
            out.push_back('\\');
        }
        out.push_back(ch);
    }
    return out;
}
} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: ops_codec_probe <tree_dir> [options]\n");
        return 2;
    }
    const fs::path root{argv[1]};
    bool self_check = false;
    std::uint64_t frame_mib = 32;
    std::uint64_t dict_mib = 64;
    LzmaParams params;
    bool x86 = true;
    bool dedup = true;
    std::size_t jobs = 4;
    std::string label = "run";

    for (int i = 2; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        auto need = [&](const char *flag) -> const char * {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", flag);
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--self-check") {
            self_check = true;
        } else if (arg == "--frame-mib") {
            frame_mib = std::stoull(need("--frame-mib"));
        } else if (arg == "--dict-mib") {
            dict_mib = std::stoull(need("--dict-mib"));
        } else if (arg == "--lc") {
            params.lc = std::stoi(need("--lc"));
        } else if (arg == "--lp") {
            params.lp = std::stoi(need("--lp"));
        } else if (arg == "--pb") {
            params.pb = std::stoi(need("--pb"));
        } else if (arg == "--algo") {
            params.algo = std::stoi(need("--algo"));
        } else if (arg == "--bt") {
            params.bt_mode = std::stoi(need("--bt"));
        } else if (arg == "--hb") {
            params.hash_bytes = std::stoi(need("--hb"));
        } else if (arg == "--fb") {
            params.fb = std::stoi(need("--fb"));
        } else if (arg == "--mc") {
            params.mc = static_cast<std::uint32_t>(std::stoul(need("--mc")));
        } else if (arg == "--x86") {
            x86 = std::stoi(need("--x86")) != 0;
        } else if (arg == "--dedup") {
            dedup = std::stoi(need("--dedup")) != 0;
        } else if (arg == "--jobs") {
            jobs = static_cast<std::size_t>(std::stoull(need("--jobs")));
        } else if (arg == "--label") {
            label = need("--label");
        } else {
            std::fprintf(stderr, "unknown option: %s\n", argv[i]);
            return 2;
        }
    }

    if (jobs < 1 || jobs > 16) {
        std::fprintf(stderr, "jobs must be 1..16\n");
        return 2;
    }
    if (self_check) {
        return run_self_check(root, jobs);
    }

    params.dict_size = static_cast<std::uint32_t>(dict_mib * MiB);
    const auto t_total0 = std::chrono::steady_clock::now();

    auto files = read_tree(root);
    if (!files) {
        return 1;
    }
    auto layout = build_layout(*files, frame_mib * MiB, dedup);
    const auto frame_count = layout.frames.size();

    // Prepare frames (concatenate + x86 filter) before timed encode section.
    std::vector<PreparedFrame> prepared(frame_count);
    std::size_t x86_files = 0;
    std::uint64_t x86_bytes = 0;
    for (std::size_t f = 0; f < frame_count; ++f) {
        prepared[f] = prepare_frame(layout.frames[f], *files, x86);
        x86_files += prepared[f].x86_files;
        x86_bytes += prepared[f].x86_bytes;
    }

    // Parallel frame encode (timed).
    std::vector<std::vector<std::byte>> encoded(frame_count);
    std::atomic<std::size_t> next_enc{0};
    std::atomic<bool> enc_failed{false};
    const auto workers = std::max<std::size_t>(1, std::min(jobs, frame_count));

    const auto t_enc0 = std::chrono::steady_clock::now();
    {
        std::vector<std::jthread> pool;
        for (std::size_t w = 0; w < workers; ++w) {
            pool.emplace_back([&] {
                for (;;) {
                    const auto f = next_enc.fetch_add(1);
                    if (f >= frame_count || enc_failed.load()) {
                        return;
                    }
                    auto out = encode_custom_lzma2(params, prepared[f].joined);
                    if (!out) {
                        std::fprintf(stderr, "encode frame %zu failed: %s\n", f,
                                     out.error().c_str());
                        enc_failed.store(true);
                        return;
                    }
                    encoded[f] = std::move(*out);
                }
            });
        }
    }
    const auto t_enc1 = std::chrono::steady_clock::now();
    if (enc_failed.load()) {
        return 1;
    }

    // Parallel frame decode + byte-for-byte + inverse x86 verify via product decoder.
    std::atomic<std::size_t> next_dec{0};
    std::atomic<bool> dec_failed{false};
    const auto t_dec0 = std::chrono::steady_clock::now();
    {
        std::vector<std::jthread> pool;
        for (std::size_t w = 0; w < workers; ++w) {
            pool.emplace_back([&] {
                for (;;) {
                    const auto f = next_dec.fetch_add(1);
                    if (f >= frame_count || dec_failed.load()) {
                        return;
                    }
                    std::vector<std::byte> dec(prepared[f].joined.size());
                    auto d = codec::decompress_solid_codec(codec::solid_lzma2, encoded[f], dec);
                    if (!d) {
                        std::fprintf(stderr, "decode frame %zu failed: %s\n", f,
                                     d.error().message.c_str());
                        dec_failed.store(true);
                        return;
                    }
                    if (dec != prepared[f].joined) {
                        std::fprintf(stderr, "decode mismatch on frame %zu\n", f);
                        dec_failed.store(true);
                        return;
                    }
                    if (!verify_inverse_x86(layout.frames[f], *files, dec,
                                            prepared[f].filtered_ranges)) {
                        std::fprintf(stderr, "x86 inverse mismatch on frame %zu\n", f);
                        dec_failed.store(true);
                        return;
                    }
                }
            });
        }
    }
    const auto t_dec1 = std::chrono::steady_clock::now();
    if (dec_failed.load()) {
        return 1;
    }

    std::uint64_t comp_bytes = 0;
    std::uint32_t combined_crc = 0;
    for (std::size_t f = 0; f < frame_count; ++f) {
        comp_bytes += encoded[f].size();
        const auto fcrc = crc32c(encoded[f]);
        combined_crc = f == 0 ? fcrc : crc32c_combine(combined_crc, fcrc, encoded[f].size());
    }

    const auto t_total1 = std::chrono::steady_clock::now();
    const double enc_s = std::chrono::duration<double>(t_enc1 - t_enc0).count();
    const double dec_s = std::chrono::duration<double>(t_dec1 - t_dec0).count();
    const double tot_s = std::chrono::duration<double>(t_total1 - t_total0).count();

    std::printf(
        "{\"label\":\"%s\",\"frames\":%zu,\"files\":%zu,\"raw_bytes\":%llu,"
        "\"dedup_saved_bytes\":%llu,\"x86_filtered_files\":%zu,\"x86_filtered_bytes\":%llu,"
        "\"compressed_frame_bytes\":%llu,\"frames_crc32c\":\"%08x\","
        "\"encode_wall_s\":%.4f,\"decode_wall_s\":%.4f,\"total_wall_s\":%.4f,\"ok\":true}\n",
        json_escape(label).c_str(), frame_count, files->size(),
        static_cast<unsigned long long>(layout.total_raw_bytes),
        static_cast<unsigned long long>(layout.dedup_saved_bytes), x86_files,
        static_cast<unsigned long long>(x86_bytes), static_cast<unsigned long long>(comp_bytes),
        combined_crc, enc_s, dec_s, tot_s);
    return 0;
}
