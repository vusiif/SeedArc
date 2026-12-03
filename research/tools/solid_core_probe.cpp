// SPDX-License-Identifier: GPL-3.0-or-later
// Port plan P2: a thin driver over libseedarc's solid archive API (seedarc/solid_archive.hpp), so
// research.core_identity can compare core's bytes with the research tool's recipe-pack before the
// CLI (P3) exists. Research and test use only; prints one JSON line per command.
//
//   seedarc_solid_core_probe pack RECIPE|tier:NAME INPUT_DIR OUT [--jobs N|auto] [--memory-budget B]
//   seedarc_solid_core_probe describe ARCHIVE
//   seedarc_solid_core_probe verify ARCHIVE
//
// Exit codes: 0 success, 2 bad arguments, recipe or tier (nothing written), 1 any other failure.
#include "seedarc/solid_archive.hpp"

#include <charconv>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#endif

namespace {
using namespace seedarc::experimental;
namespace fs = std::filesystem;

int fail(const seedarc::Error &e) {
    std::cerr << e.message << '\n';
    return e.code == seedarc::ErrorCode::invalid_argument ? 2 : 1;
}

std::string json_string(std::string_view value) {
    std::string out = "\"";
    for (const auto raw : value) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += raw;
        } else if (c < 32) {
            constexpr char hex[] = "0123456789abcdef";
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            out += raw;
        }
    }
    return out + "\"";
}

std::optional<std::uint64_t> number(std::string_view text) {
    std::uint64_t v = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    return ec == std::errc{} && end == text.data() + text.size() && !text.empty()
               ? std::optional{v}
               : std::nullopt;
}

int run(const std::vector<std::string> &args, const std::vector<fs::path> &paths) {
    const auto usage = [] {
        std::cerr << "usage: seedarc_solid_core_probe pack RECIPE|tier:NAME INPUT_DIR OUT "
                     "[--jobs N|auto] [--memory-budget B] | describe ARCHIVE | verify ARCHIVE\n";
        return 2;
    };
    if (args.size() == 3 && args[1] == "describe") {
        const auto d = describe_archive(paths[2]);
        if (!d) {
            return fail(d.error());
        }
        std::cout << "{\"archive_bytes\":" << d->archive_bytes << ",\"files\":" << d->files
                  << ",\"recipe\":" << json_string(d->recipe) << ",\"recipe_seed\":" << d->recipe_seed
                  << ",\"frames\":" << d->frames << ",\"max_frame_raw_bytes\":" << d->max_frame_raw_bytes
                  << ",\"raw_bytes\":" << d->raw_bytes << ",\"alias_files\":" << d->alias_files
                  << ",\"alias_bytes\":" << d->alias_bytes
                  << ",\"trailer_stored_bytes\":" << d->trailer_stored_bytes
                  << ",\"trailer_raw_bytes\":" << d->trailer_raw_bytes << "}\n";
        return std::cout ? 0 : 1;
    }
    if (args.size() == 3 && args[1] == "verify") {
        const auto v = verify_archive(paths[2]);
        if (!v) {
            return fail(v.error());
        }
        std::cout << "{\"files\":" << v->files << ",\"bytes\":" << v->bytes << ",\"frames\":" << v->frames
                  << "}\n";
        return std::cout ? 0 : 1;
    }
    if (args.size() < 5 || args[1] != "pack") {
        return usage();
    }
    PackOptions options;
    std::string tier_name;
    if (args[2].starts_with("tier:")) {
        const auto tier = find_tier(std::string_view{args[2]}.substr(5));
        if (!tier) {
            return fail(tier.error());
        }
        tier_name = tier->name;
        options.recipe = tier->recipe;
        options.memory_budget_percent = tier->memory_budget_percent;
    } else {
        options.recipe = args[2];
    }
    for (std::size_t i = 5; i < args.size(); i += 2) {
        if (i + 1 >= args.size()) {
            return usage();
        }
        if (args[i] == "--jobs") {
            if (args[i + 1] == "auto") {
                options.jobs.reset();
            } else if (const auto n = number(args[i + 1]); n && *n <= 1000) {
                options.jobs = static_cast<unsigned>(*n);
            } else {
                return usage();
            }
        } else if (args[i] == "--memory-budget") {
            const auto n = number(args[i + 1]);
            if (!n) {
                return usage();
            }
            options.memory_budget = *n;
        } else {
            return usage();
        }
    }
    const auto packed = pack_tree(paths[3], paths[4], options);
    if (!packed) {
        return fail(packed.error());
    }
    const auto &j = packed->jobs;
    std::cout << "{\"tier\":" << (tier_name.empty() ? std::string{"null"} : json_string(tier_name))
              << ",\"recipe\":" << json_string(packed->recipe) << ",\"recipe_seed\":" << packed->recipe_seed
              << ",\"files\":" << packed->files << ",\"input_bytes\":" << packed->input_bytes
              << ",\"archive_bytes\":" << packed->archive_bytes << ",\"frames\":" << packed->frames
              << ",\"max_frame_raw_bytes\":" << packed->max_frame_raw_bytes
              << ",\"jobs\":{\"automatic\":" << (j.automatic ? "true" : "false")
              << ",\"workers\":" << j.workers << ",\"limited_by\":" << json_string(j.limited_by)
              << ",\"budget_bytes\":" << j.budget_bytes << ",\"resident_bytes\":" << j.resident_bytes
              << ",\"per_worker_bytes\":" << j.per_worker_bytes
              << ",\"hardware_cores\":" << j.hardware_cores << ",\"cores\":" << j.cores
              << ",\"window\":" << j.window << "}}\n";
    return std::cout ? 0 : 1;
}
} // namespace

int main(int argc, char **argv) {
    std::vector<std::string> args;
    std::vector<fs::path> paths;
#ifdef _WIN32
    // Wide arguments: paths and names outside the ANSI code page survive.
    int count = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == nullptr) {
        return 1;
    }
    for (int i = 0; i < count; ++i) {
        paths.emplace_back(wide[i]);
        const auto u = paths.back().u8string();
        args.emplace_back(reinterpret_cast<const char *>(u.data()), u.size());
    }
    LocalFree(wide);
    (void)argc, (void)argv;
#else
    for (int i = 0; i < argc; ++i) {
        args.emplace_back(argv[i]);
        paths.emplace_back(argv[i]);
    }
#endif
    return run(args, paths);
}
