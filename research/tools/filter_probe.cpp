// SPDX-License-Identifier: GPL-3.0-or-later
// Research tool for ADR-0019's pre-adoption measurement: the frame bytes a tier's recipe gives on a
// tree, with or without the accepted per-file x86 BCJ rule, laid out exactly as the product lays out
// a one-group recipe (core/solid/layout.cpp: files in UTF-8 path order; with dedup an exact copy of
// an earlier non-empty file is an alias that still counts toward the open frame's budget; a file
// larger than the frame limit closes the open frame and takes limit-sized frames of its own; an
// all-empty frame holds one zero byte) and encoded with the product's own frame encoders.
//
// The rule (ADR-0019 decisions 1-3): a file that is not split, larger than 4096 bytes, whose first
// 4096 bytes classify as an x86 image (PE / ELF executable or shared object / thin Mach-O x86-64,
// with the PE header inside those 4096 bytes) keeps them unchanged and has [4096, size) run through
// lzma_bcj_x86_encode with start offset 4096. Aliases are not stored, so they are not filtered.
//
// Every run decodes every frame with the product decoder, compares it with what was encoded, and
// inverts every filtered file and compares it with the original; any difference exits 1.
//
//     seedarc_filter_probe <root> --tier T --filter none|x86 [--threads N] [--label L]
//
// Prints one JSON line. Measurement only: it writes no archive.
#include "codec/filter_probe.hpp"
#include "codec/lzma_sdk.hpp"
#include "codec/solid.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/recipe.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace seedarc::experimental;

namespace {
constexpr std::size_t head_bytes = 4096;

struct File {
    std::string path;
    std::vector<std::byte> data;
};

struct Piece { // a stored file, or one limit-sized segment of a split file
    std::size_t file;
    std::size_t offset; // within the file
    std::size_t size;
    bool filtered;
};

struct Frame {
    std::vector<Piece> pieces;
};

std::uint32_t le(std::span<const std::byte> b, std::size_t at, std::size_t n) {
    if (b.size() < at + n) {
        return 0xffffffffU;
    }
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < n; ++i) {
        v |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b[at + i])) << (8 * i);
    }
    return v;
}

bool starts(std::span<const std::byte> b, std::string_view magic) {
    return b.size() >= magic.size() && std::memcmp(b.data(), magic.data(), magic.size()) == 0;
}

// ADR-0019 decision 1: the class of the first 4096 bytes only.
bool x86_image(std::span<const std::byte> head) {
    const auto x86_pe = [](std::uint32_t m) { return m == 0x8664 || m == 0x14c; };
    if (starts(head, "MZ")) {
        const auto off = le(head, 0x3c, 4);
        return off <= head.size() - 6 && std::memcmp(head.data() + off, "PE\0\0", 4) == 0 &&
               x86_pe(le(head, off + 4, 2));
    }
    if (starts(head, "\x7f" "ELF") && head.size() >= 20) {
        const auto type = le(head, 16, 2), machine = le(head, 18, 2);
        return (type == 2 || type == 3) && (machine == 62 || machine == 3);
    }
    return starts(head, "\xcf\xfa\xed\xfe") && le(head, 4, 4) == 0x01000007;
}

std::optional<std::vector<File>> read_tree(const fs::path &root) {
    std::vector<File> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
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
        in.read(reinterpret_cast<char *>(f.data.data()), static_cast<std::streamsize>(size));
        if (!in && size > 0) {
            std::fprintf(stderr, "short read %s\n", f.path.c_str());
            return std::nullopt;
        }
        files.push_back(std::move(f));
    }
    if (ec) {
        std::fprintf(stderr, "cannot list %s\n", root.string().c_str());
        return std::nullopt;
    }
    return files;
}

std::expected<std::vector<std::byte>, seedarc::Error> encode(const solid::RecipeFields &f,
                                                    std::span<const std::byte> joined) {
    if (f.encoder == solid::encoder_sdk) {
        return codec::compress_lzma2_sdk(f.level, f.extreme, solid::dict_size(f), joined);
    }
    return codec::compress_solid_codec(f.codec, f.level, joined, f.extreme, solid::dict_size(f));
}

int usage() {
    std::fputs("usage: seedarc_filter_probe <root> --tier T --filter none|x86 [--threads N] "
               "[--label L]\n",
               stderr);
    return 2;
}
} // namespace

int main(int argc, char **argv) {
    std::optional<fs::path> root;
    std::string tier, filter = "none", label;
    unsigned threads = 1;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if ((a == "--tier" || a == "--filter" || a == "--label") && i + 1 < argc) {
            (a == "--tier" ? tier : a == "--filter" ? filter : label) = argv[++i];
        } else if (a == "--threads" && i + 1 < argc) {
            threads = static_cast<unsigned>(std::clamp(std::atoi(argv[++i]), 1, 16));
        } else if (!a.starts_with("-") && !root) {
            root = fs::path{argv[i]};
        } else {
            return usage();
        }
    }
    if (!root || tier.empty() || (filter != "none" && filter != "x86")) {
        return usage();
    }
    const auto t = find_tier(tier);
    if (!t) {
        std::fprintf(stderr, "%s\n", t.error().message.c_str());
        return 2;
    }
    const auto recipe = solid::parse_recipe(t->recipe);
    if (!recipe || recipe->plan.k != 1) {
        std::fputs("the tier's recipe is not a one-group recipe\n", stderr);
        return 2;
    }
    const auto &fields = recipe->fields;
    const auto limit = solid::frame_limit(fields);

    auto read = read_tree(*root);
    if (!read) {
        return 1;
    }
    auto &files = *read;
    std::ranges::sort(files, {}, &File::path);

    // Layout, as plan_frames does for one group.
    std::map<std::pair<std::size_t, std::uint32_t>, std::vector<std::size_t>> firsts;
    std::vector<Frame> frames;
    bool open = false;
    std::uint64_t budget = 0, input_bytes = 0, filtered_files = 0, filtered_bytes = 0, aliases = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto &d = files[i].data;
        const auto size = d.size();
        input_bytes += size;
        bool alias = false;
        if (fields.dedup && size > 0) {
            auto &bucket = firsts[{size, crc32c(d)}];
            alias = std::ranges::any_of(bucket, [&](std::size_t j) { return files[j].data == d; });
            if (!alias) {
                bucket.push_back(i);
            }
        }
        if (size > limit) {
            open = false;
            aliases += alias;
            if (!alias) {
                for (std::size_t at = 0; at < size; at += limit) {
                    frames.push_back({{Piece{i, at, std::min<std::size_t>(limit, size - at), false}}});
                }
            }
            continue;
        }
        if (!open || size > limit - budget) {
            frames.emplace_back();
            open = true;
            budget = 0;
        }
        budget += size;
        if (alias) {
            ++aliases;
            continue;
        }
        const bool filt = filter == "x86" && size > head_bytes &&
                          x86_image(std::span{d}.first(head_bytes));
        frames.back().pieces.push_back({i, 0, size, filt});
        if (filt) {
            ++filtered_files;
            filtered_bytes += size - head_bytes;
        }
    }

    // Joined frame contents (filtered where the rule says so), then encode in parallel.
    std::vector<std::vector<std::byte>> joined(frames.size());
    double filter_s = 0;
    for (std::size_t k = 0; k < frames.size(); ++k) {
        auto &out = joined[k];
        for (const auto &p : frames[k].pieces) {
            const auto *src = files[p.file].data.data() + p.offset;
            const auto at = out.size();
            out.insert(out.end(), src, src + p.size);
            if (p.filtered) {
                const auto t0 = std::chrono::steady_clock::now();
                codec::research::bcj_x86_encode_in_place(
                    head_bytes, std::span{out}.subspan(at + head_bytes, p.size - head_bytes));
                filter_s += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            }
        }
        if (out.empty()) {
            out.push_back(std::byte{0});
        }
    }
    std::vector<std::expected<std::vector<std::byte>, seedarc::Error>> encoded(
        frames.size(), std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "not encoded"}));
    std::atomic<std::size_t> next{0};
    const auto start = std::chrono::steady_clock::now();
    {
        std::vector<std::jthread> pool;
        for (unsigned w = 0; w < std::min<std::size_t>(threads, frames.size()); ++w) {
            pool.emplace_back([&] {
                for (auto k = next++; k < frames.size(); k = next++) {
                    encoded[k] = encode(fields, joined[k]);
                }
            });
        }
    }
    const double encode_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    std::uint64_t frame_bytes = 0;
    for (std::size_t k = 0; k < frames.size(); ++k) {
        if (!encoded[k]) {
            std::fprintf(stderr, "frame %zu: %s\n", k, encoded[k].error().message.c_str());
            return 1;
        }
        frame_bytes += encoded[k]->size();
        std::vector<std::byte> back(joined[k].size());
        if (auto d = codec::decompress_solid_codec(fields.codec, *encoded[k], back); !d || back != joined[k]) {
            std::fprintf(stderr, "frame %zu round trip failed\n", k);
            return 1;
        }
        std::size_t at = 0;
        for (const auto &p : frames[k].pieces) {
            std::vector<std::byte> part(back.begin() + static_cast<std::ptrdiff_t>(at),
                                        back.begin() + static_cast<std::ptrdiff_t>(at + p.size));
            if (p.filtered) {
                codec::research::bcj_x86_decode_in_place(head_bytes,
                                                         std::span{part}.subspan(head_bytes));
            }
            if (!std::ranges::equal(part, std::span{files[p.file].data}.subspan(p.offset, p.size))) {
                std::fprintf(stderr, "content differs: %s\n", files[p.file].path.c_str());
                return 1;
            }
            at += p.size;
        }
    }

    std::printf("{\"label\": \"%s\", \"tier\": \"%s\", \"recipe\": \"%s\", \"filter\": \"%s\", "
                "\"files\": %zu, \"aliases\": %llu, \"input_bytes\": %llu, \"frames\": %zu, "
                "\"filtered_files\": %llu, \"filtered_bytes\": %llu, \"frame_bytes\": %llu, "
                "\"filter_s\": %.3f, \"encode_s\": %.1f, \"threads\": %u, \"verified\": true}\n",
                label.c_str(), tier.c_str(), std::string{t->recipe}.c_str(), filter.c_str(),
                files.size(), static_cast<unsigned long long>(aliases),
                static_cast<unsigned long long>(input_bytes), frames.size(),
                static_cast<unsigned long long>(filtered_files),
                static_cast<unsigned long long>(filtered_bytes),
                static_cast<unsigned long long>(frame_bytes), filter_s, encode_s, threads);
    return 0;
}
