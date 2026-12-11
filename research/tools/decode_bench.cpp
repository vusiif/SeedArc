// SPDX-License-Identifier: GPL-3.0-or-later
// DES-003 P1 measurement: wall time of solid::visit_files over a whole archive (decode plus the
// CRC32C of every file, nothing written), for a given number of decoding threads.
// usage: seedarc_decode_bench ARCHIVE JOBS [REPS]   -> one JSON line per repetition
#include "solid/decode.hpp"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string_view>

namespace {
bool parse(std::string_view text, std::size_t &out) {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && end == text.data() + text.size();
}
} // namespace

int main(int argc, char **argv) {
    using namespace seedarc::experimental;
    std::size_t jobs = 0;
    std::size_t reps = 1;
    if (argc < 3 || argc > 4 || !parse(argv[2], jobs) || jobs == 0 || (argc == 4 && !parse(argv[3], reps))) {
        std::cerr << "usage: seedarc_decode_bench ARCHIVE JOBS [REPS]\n";
        return 2;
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
