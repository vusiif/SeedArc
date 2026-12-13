// SPDX-License-Identifier: GPL-3.0-or-later
// Research tool for research/ideas/lzma2-block-split-r0.md, section 2 item 2: packs with the
// product's own pipeline (grouping, dedup, frames, trailer, write-time checks) but encodes each
// LZMA2 SDK frame in blocks of --block-mib MiB, so the whole-archive bytes of a block split can be
// measured before any seed mapping change. The archives it writes decode with the product
// (`seedarc verify` / `extract`), but their frames do not match the Seed they record: they are
// measurements, never product output.
//
//     seedarc_block_pack <input>... -o <archive> (--recipe R | --tier T) [--block-mib N]
//                        [--block-threads T] [--jobs J]
//
// --block-mib 0 (the default) is the product's own encoding, byte for byte. Prints one JSON line.
#include "seedarc/solid_archive.hpp"
#include "solid/pack.hpp"

#include <chrono>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace seedarc::experimental;

namespace {
std::optional<std::uint64_t> number(std::string_view text) {
    std::uint64_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

int usage() {
    std::fputs("usage: seedarc_block_pack <input>... -o <archive> (--recipe R | --tier T) "
               "[--block-mib N] [--block-threads T] [--jobs J]\n",
               stderr);
    return 2;
}

std::string json_string(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + '"';
}
} // namespace

int main(int argc, char **argv) {
    std::vector<std::filesystem::path> inputs;
    std::optional<std::filesystem::path> output;
    std::string recipe, tier;
    std::uint64_t block_mib = 0, block_threads = 1;
    PackOptions options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        const bool has_value = i + 1 < argc;
        if (a == "-o" && has_value) {
            output = argv[++i];
        } else if (a == "--recipe" && has_value) {
            recipe = argv[++i];
        } else if (a == "--tier" && has_value) {
            tier = argv[++i];
        } else if ((a == "--block-mib" || a == "--block-threads" || a == "--jobs") && has_value) {
            const auto v = number(argv[++i]);
            if (!v) {
                return usage();
            }
            if (a == "--block-mib") {
                block_mib = *v;
            } else if (a == "--block-threads") {
                block_threads = *v;
            } else {
                options.jobs = static_cast<unsigned>(*v);
            }
        } else if (a.starts_with("-")) {
            return usage();
        } else {
            inputs.emplace_back(argv[i]);
        }
    }
    if (inputs.empty() || !output || recipe.empty() == tier.empty() || block_mib > 4096 ||
        block_threads < 1 || block_threads > 16) {
        return usage();
    }
    if (!tier.empty()) {
        const auto t = find_tier(tier);
        if (!t) {
            std::fprintf(stderr, "%s\n", t.error().message.c_str());
            return 2;
        }
        recipe = std::string{t->recipe};
        options.memory_budget_percent = t->memory_budget_percent; // as the CLI does for a tier
    }
    options.recipe = recipe;
    solid::PackHooks hooks;
    hooks.lzma2_block_bytes = block_mib << 20;
    hooks.lzma2_block_threads = static_cast<unsigned>(block_threads);
    const auto start = std::chrono::steady_clock::now();
    const auto r = solid::pack_tree_with(inputs, *output, options, hooks, {});
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (!r) {
        std::fprintf(stderr, "pack failed: %s\n", r.error().message.c_str());
        return 1;
    }
    std::printf("{\"recipe\": %s, \"block_mib\": %llu, \"block_threads\": %llu, \"workers\": %zu, "
                "\"files\": %llu, \"frames\": %llu, \"input_bytes\": %llu, \"archive_bytes\": %llu, "
                "\"wall_s\": %.3f}\n",
                json_string(r->recipe).c_str(), static_cast<unsigned long long>(block_mib),
                static_cast<unsigned long long>(block_threads), r->jobs.workers,
                static_cast<unsigned long long>(r->files), static_cast<unsigned long long>(r->frames),
                static_cast<unsigned long long>(r->input_bytes),
                static_cast<unsigned long long>(r->archive_bytes), wall);
    return 0;
}
