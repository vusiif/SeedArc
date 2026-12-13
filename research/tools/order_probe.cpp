// SPDX-License-Identifier: GPL-3.0-or-later
// Research tool for research/ideas/smallest-order-filter-r0.md: encodes a whole tree as one LZMA2
// stream with the smallest tier's encoder settings (LZMA SDK 26.06, preset 9e, dictionary
// 256 MiB), with the files in a chosen order and, optionally, liblzma's x86 BCJ applied to single
// code files (positions counted from each file's start). Exact duplicate contents are stored once,
// the first in the chosen order. Every run decodes the stream with the product decoder and inverts
// every filtered file; any difference is a failure (exit 1). Measurement only: it writes no
// archive and nothing in the product uses it.
//
//     seedarc_order_probe <root> --order path|ext|name --bcj none|image|code [--label L]
//
// Prints one JSON line.
#include "codec/filter_probe.hpp"
#include "codec/lzma_sdk.hpp"
#include "codec/solid.hpp"
#include "seedarc/crc32c.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;
using namespace seedarc::experimental;

namespace {
enum class Kind { other, image, object };

struct File {
    std::string path; // relative, '/'-separated UTF-8
    std::vector<std::byte> data;
    Kind kind = Kind::other;
};

std::string lower(std::string_view s) {
    std::string out{s};
    for (auto &c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string_view name_of(std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::string ext_of(std::string_view path) {
    const auto name = name_of(path);
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0 ? std::string{} : lower(name.substr(dot + 1));
}

std::uint32_t le(const std::vector<std::byte> &b, std::size_t at, std::size_t n) {
    if (b.size() < at + n) {
        return 0xffffffffU;
    }
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < n; ++i) {
        v |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b[at + i])) << (8 * i);
    }
    return v;
}

bool starts(const std::vector<std::byte> &b, std::string_view magic) {
    return b.size() >= magic.size() && std::memcmp(b.data(), magic.data(), magic.size()) == 0;
}

// The class rules of research/scripts/bin_local_dev_r1.py (x86-64 / i386 only).
Kind classify(const File &f) {
    const auto &b = f.data;
    const auto x86_pe = [](std::uint32_t m) { return m == 0x8664 || m == 0x14c; };
    const auto x86_elf = [](std::uint32_t m) { return m == 62 || m == 3; };
    if (starts(b, "MZ")) {
        const auto off = le(b, 0x3c, 4);
        if (off < b.size() && b.size() - off >= 6 &&
            std::memcmp(b.data() + off, "PE\0\0", 4) == 0) {
            return x86_pe(le(b, off + 4, 2)) ? Kind::image : Kind::other;
        }
        return Kind::other;
    }
    if (starts(b, "\x7f" "ELF") && b.size() >= 20) {
        const auto type = le(b, 16, 2), machine = le(b, 18, 2);
        if (!x86_elf(machine)) {
            return Kind::other;
        }
        return type == 2 || type == 3 ? Kind::image : type == 1 ? Kind::object : Kind::other;
    }
    if (starts(b, "\xcf\xfa\xed\xfe")) {
        return le(b, 4, 4) == 0x01000007 ? Kind::image : Kind::other;
    }
    const auto ext = ext_of(f.path);
    if (starts(b, "!<arch>\n")) {
        return ext == "lib" || ext == "a" || ext == "rlib" ? Kind::object : Kind::other;
    }
    if (ext == "obj") {
        if (x86_pe(le(b, 0, 2)) || (starts(b, std::string_view{"\0\0\xff\xff", 4}) &&
                                    x86_pe(le(b, 6, 2)))) {
            return Kind::object;
        }
    }
    return Kind::other;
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
        // Paths past MAX_PATH (bin-local-dev-r1 has one) open only with the long-path prefix.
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
        f.kind = classify(f);
        files.push_back(std::move(f));
    }
    if (ec) {
        std::fprintf(stderr, "cannot list %s\n", root.string().c_str());
        return std::nullopt;
    }
    return files;
}

int usage() {
    std::fputs("usage: seedarc_order_probe <root> --order path|ext|name --bcj none|image|code "
               "[--label L]\n",
               stderr);
    return 2;
}
} // namespace

int main(int argc, char **argv) {
    std::optional<fs::path> root;
    std::string order = "path", bcj = "none", label;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if ((a == "--order" || a == "--bcj" || a == "--label") && i + 1 < argc) {
            (a == "--order" ? order : a == "--bcj" ? bcj : label) = argv[++i];
        } else if (!a.starts_with("-") && !root) {
            root = fs::path{argv[i]};
        } else {
            return usage();
        }
    }
    if (!root || (order != "path" && order != "ext" && order != "name") ||
        (bcj != "none" && bcj != "image" && bcj != "code")) {
        return usage();
    }
    auto read = read_tree(*root);
    if (!read) {
        return 1;
    }
    auto &files = *read;
    // The product's order first (UTF-8 byte order of the path), then the chosen key; stable.
    std::ranges::sort(files, {}, &File::path);
    if (order == "ext") {
        std::ranges::stable_sort(files, {}, [](const File &f) {
            return std::tuple{ext_of(f.path), lower(name_of(f.path))};
        });
    } else if (order == "name") {
        std::ranges::stable_sort(files, {}, [](const File &f) { return lower(name_of(f.path)); });
    }

    // Exact duplicates: the first in this order stays.
    std::map<std::tuple<std::size_t, std::uint32_t>, std::vector<std::size_t>> seen;
    std::vector<std::size_t> kept;
    std::uint64_t input_bytes = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        input_bytes += files[i].data.size();
        auto &bucket = seen[{files[i].data.size(), crc32c(files[i].data)}];
        const bool dup = std::ranges::any_of(bucket, [&](std::size_t j) { return files[j].data == files[i].data; });
        if (!dup) {
            bucket.push_back(i);
            kept.push_back(i);
        }
    }

    const auto filtered = [&](const File &f) {
        return (bcj == "image" && f.kind == Kind::image) ||
               (bcj == "code" && f.kind != Kind::other);
    };
    std::uint64_t filtered_files = 0, filtered_bytes = 0, image_bytes = 0, object_bytes = 0;
    std::vector<std::byte> stream;
    std::vector<std::pair<std::size_t, std::size_t>> spans; // per kept file: offset, size
    for (const auto i : kept) {
        const auto &f = files[i];
        if (f.kind == Kind::image) {
            image_bytes += f.data.size();
        } else if (f.kind == Kind::object) {
            object_bytes += f.data.size();
        }
        spans.emplace_back(stream.size(), f.data.size());
        if (filtered(f)) {
            auto t = codec::research::bcj_x86_forward(f.data);
            if (!t) {
                std::fprintf(stderr, "%s: %s\n", f.path.c_str(), t.error().message.c_str());
                return 1;
            }
            stream.insert(stream.end(), t->begin(), t->end());
            ++filtered_files;
            filtered_bytes += f.data.size();
        } else {
            stream.insert(stream.end(), f.data.begin(), f.data.end());
        }
    }

    const auto start = std::chrono::steady_clock::now();
    const auto packed = codec::compress_lzma2_sdk(9, true, 256U << 20, stream);
    const double encode_s =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (!packed) {
        std::fprintf(stderr, "encode: %s\n", packed.error().message.c_str());
        return 1;
    }

    // Check: the product decoder gives the stream back, and every filtered file inverts.
    std::vector<std::byte> back(stream.size());
    if (auto d = codec::decompress_solid_codec(codec::solid_lzma2, *packed, back); !d || back != stream) {
        std::fprintf(stderr, "stream round trip failed\n");
        return 1;
    }
    for (std::size_t k = 0; k < kept.size(); ++k) {
        const auto &f = files[kept[k]];
        const std::span<const std::byte> part{back.data() + spans[k].first, spans[k].second};
        if (filtered(f)) {
            const auto inv = codec::research::bcj_x86_inverse(part);
            if (!inv || *inv != f.data) {
                std::fprintf(stderr, "BCJ inverse differs: %s\n", f.path.c_str());
                return 1;
            }
        } else if (!std::ranges::equal(part, f.data)) {
            std::fprintf(stderr, "content differs: %s\n", f.path.c_str());
            return 1;
        }
    }

    std::printf("{\"label\": \"%s\", \"order\": \"%s\", \"bcj\": \"%s\", \"files\": %zu, "
                "\"distinct\": %zu, \"input_bytes\": %llu, \"stream_bytes\": %zu, "
                "\"image_bytes\": %llu, \"object_bytes\": %llu, \"filtered_files\": %llu, "
                "\"filtered_bytes\": %llu, \"encoded_bytes\": %zu, \"encode_s\": %.1f, "
                "\"verified\": true}\n",
                label.c_str(), order.c_str(), bcj.c_str(), files.size(), kept.size(),
                static_cast<unsigned long long>(input_bytes), stream.size(),
                static_cast<unsigned long long>(image_bytes),
                static_cast<unsigned long long>(object_bytes),
                static_cast<unsigned long long>(filtered_files),
                static_cast<unsigned long long>(filtered_bytes), packed->size(), encode_s);
    return 0;
}
