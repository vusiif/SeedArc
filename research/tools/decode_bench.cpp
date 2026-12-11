// SPDX-License-Identifier: GPL-3.0-or-later
// DES-003 measurements, one JSON line per repetition:
//   seedarc_decode_bench ARCHIVE JOBS [REPS]
//     P1: wall time of solid::visit_files over a whole archive (decode plus the CRC32C of every
//     file, nothing written) with JOBS decoding threads.
//   seedarc_decode_bench extract ARCHIVE OUT_DIR DECODE_JOBS WRITE_JOBS [REPS]
//     P2: wall time of extract_archive into OUT_DIR/rN (which must not exist), with the given
//     decoding and writing threads. The extracted trees are left for the caller to remove.
#include "seedarc/solid_archive.hpp"
#include "solid/decode.hpp"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

namespace {
bool parse(std::string_view text, std::size_t &out) {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && end == text.data() + text.size();
}

int usage() {
    std::cerr << "usage: seedarc_decode_bench ARCHIVE JOBS [REPS]\n"
                 "       seedarc_decode_bench extract ARCHIVE OUT_DIR DECODE_JOBS WRITE_JOBS [REPS]\n";
    return 2;
}

int extract(int argc, char **argv) {
    using namespace seedarc::experimental;
    std::size_t decode = 0;
    std::size_t write = 0;
    std::size_t reps = 1;
    if (argc < 6 || argc > 7 || !parse(argv[4], decode) || !parse(argv[5], write) || decode == 0 ||
        write == 0 || (argc == 7 && !parse(argv[6], reps))) {
        return usage();
    }
    const std::filesystem::path out{argv[3]};
    for (std::size_t rep = 1; rep <= reps; ++rep) {
        ExtractOptions options;
        options.decode_jobs = decode;
        options.write_jobs = write;
        const auto start = std::chrono::steady_clock::now();
        const auto got = extract_archive(argv[2], out / ("r" + std::to_string(rep)), {}, options);
        const std::chrono::duration<double> wall = std::chrono::steady_clock::now() - start;
        if (!got) {
            std::cerr << "extract: " << got.error().message << '\n';
            return 1;
        }
        std::cout << "{\"rep\": " << rep << ", \"decode_jobs\": " << decode << ", \"write_jobs\": " << write
                  << ", \"files\": " << got->files << ", \"bytes\": " << got->bytes
                  << ", \"wall_s\": " << wall.count() << "}\n";
    }
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    using namespace seedarc::experimental;
    if (argc >= 2 && std::string_view{argv[1]} == "extract") {
        return extract(argc, argv);
    }
    std::size_t jobs = 0;
    std::size_t reps = 1;
    if (argc < 3 || argc > 4 || !parse(argv[2], jobs) || jobs == 0 || (argc == 4 && !parse(argv[3], reps))) {
        return usage();
    }
    for (std::size_t rep = 1; rep <= reps; ++rep) {
        const auto start = std::chrono::steady_clock::now();
        auto archive = solid::open_archive(argv[1]);
        if (!archive) {
            std::cerr << "open: " << archive.error().message << '\n';
            return 1;
        }
        std::uint64_t bytes = 0;
        std::uint64_t calls = 0;
        solid::DecodeOptions options;
        options.jobs = jobs;
        const auto visited = solid::visit_files(
            *archive,
            [&](const solid::Entry &, std::span<const std::byte> piece, solid::Piece) -> std::expected<void, seedarc::Error> {
                bytes += piece.size();
                ++calls;
                return {};
            },
            {}, {}, {}, options);
        const std::chrono::duration<double> wall = std::chrono::steady_clock::now() - start;
        if (!visited) {
            std::cerr << "visit: " << visited.error().message << '\n';
            return 1;
        }
        std::cout << "{\"rep\": " << rep << ", \"jobs\": " << jobs << ", \"frames\": "
                  << archive->index.frames.size() << ", \"calls\": " << calls << ", \"bytes\": " << bytes
                  << ", \"wall_s\": " << wall.count() << "}\n";
    }
    return 0;
}
