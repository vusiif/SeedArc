// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The CLI's command line (moved out of main.cpp unchanged, review 2026-12-14 batch 4).
#include "seedarc/solid_archive.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::cli {
namespace fs = std::filesystem;

// Command line arguments stay in the native encoding so that non-ASCII paths survive.
using Argument = fs::path::string_type;

bool is(const Argument &argument, std::string_view text);
// For echoing user input in messages; anything outside printable ASCII becomes '?'.
std::string printable(const Argument &argument);
// Tier names and recipes are ASCII; anything else cannot match one.
std::optional<std::string> ascii(const Argument &argument);
std::optional<std::uint64_t> parse_unsigned(const Argument &text);

struct Operands {
    std::vector<fs::path> positional;
    std::optional<fs::path> output;
    std::optional<Argument> tier;
    std::optional<Argument> recipe;
    std::optional<Argument> format;   // compress only
    std::optional<fs::path> into;     // append only
    bool in_place = false;            // append only, instead of -o
    std::optional<bool> front_tables; // compress, append, consolidate; format version 2
    std::optional<seedarc::experimental::SmallBlocks> small_blocks; // as front_tables
    std::optional<std::string> note;          // the same three commands and version: UTF-8
    std::optional<std::int64_t> added_time;   // as note: nanoseconds since 1970-01-01 UTC
    bool added_time_now = false;              // --added-time now
    bool added_time_off = false;              // --added-time off (snapshot, remove --log)
    bool log = false;                         // remove --log (format version 2 plain)
    bool only_log = false;                    // strip --only-log (format version 2 plain)
    bool allow_empty = false;                 // compress, snapshot; format version 2
    bool check_content = false;               // snapshot only; the default, said aloud
    bool trust_times = false;                 // snapshot only
    bool allow_mass_delete = false;           // snapshot only
    bool keep_latest = false;                 // consolidate (history archives)
    std::optional<std::uint32_t> keep_last;   // consolidate (history archives)
    bool drop_history = false;                // consolidate --keep-latest (history archives)
    std::optional<std::uint64_t> volume_size; // whatever writes an archive; format version 2
    std::optional<seedarc::experimental::Recovery> recovery; // as volume_size
    std::optional<Argument> name_encoding; // list and extract of archives of other programs
    bool jobs_given = false;
    std::optional<unsigned> jobs; // given but unset: auto
    std::optional<std::uint64_t> memory_budget;
    std::optional<std::uint64_t> max_files;
    bool exact_times = false;
    bool no_recheck = false;                               // extract only
    bool salvage = false;                                  // extract only
    bool password_stdin = false;                           // whatever asks for a password
    std::optional<bool> pad;                               // encrypt only
    bool encrypt = false;                                  // compress into zip or 7z
    bool encrypt_names = false;                            // compress into 7z, with --encrypt
    std::optional<std::uint64_t> max_output;               // extract only
    std::optional<std::uint32_t> at;                       // list, extract (history archives)
    std::optional<std::vector<std::uint32_t>> generations; // split only
    bool check_only = false;                               // splice, split, remove, repair
    bool json = false;                                     // splice, split and remove
    seedarc::experimental::Constraints constraints;
};

// "now", or a UTC time as list prints it, 2020-01-02T03:04:05Z with up to nine decimals:
// nanoseconds since 1970-01-01 UTC, years 1678 to 2261.
std::optional<std::int64_t> parse_utc(const Argument &text);
// Bytes: "65536", or with K, M, G or T (times 1024 each).
std::optional<std::uint64_t> parse_size(const Argument &text);
// "5%", "2v" or "off".
std::optional<seedarc::experimental::Recovery> parse_recovery(const Argument &text);
// "0,2,5": generation numbers, comma separated, each at most a u32.
std::optional<std::vector<std::uint32_t>> parse_generations(const Argument &text);
// The options and operands after the command (arguments[2] on); `error` says why on nullopt.
std::optional<Operands> parse_operands(const std::vector<Argument> &arguments, std::string &error);
} // namespace seedarc::cli
