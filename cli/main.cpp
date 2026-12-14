// SPDX-License-Identifier: GPL-3.0-or-later
// seedarc: compress / describe / verify / extract on the solid recipe format (port plan P3,
// docs/core-port-plan.md section 3.3); append, consolidate and extraction of selected paths (P7,
// ADR-0016); splice and split (ADR-0020). Format version 1 is frozen (ADR-0017); the program
// itself is still alpha.
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "seedarc/version.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <io.h>
#include <shellapi.h>
#else
#include <csignal>
#include <ctime>

#include <signal.h>
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using seedarc::Error;
using seedarc::ErrorCode;

constexpr std::string_view help =
    "SeedArc - experimental compression project (alpha)\n"
    "Usage:\n"
    "  seedarc compress <input>... -o <archive> [--tier <name> [constraints] | --recipe <recipe>]\n"
    "                   [--jobs N|auto] [--memory-budget <bytes>] [--max-files N] [--exact-times]\n"
    "  seedarc append <archive> <input>... -o <new-archive>\n"
    "                 [--tier <name> [constraints] | --recipe <recipe>]\n"
    "                 [--jobs N|auto] [--memory-budget <bytes>] [--max-files N] [--exact-times]\n"
    "  seedarc consolidate <archive> -o <new-archive> [--tier <name> [constraints] | --recipe "
    "<recipe>]\n"
    "                      [--jobs N|auto] [--memory-budget <bytes>] [--max-files N]\n"
    "  seedarc splice <archive> <archive>... -o <new-archive> [--check] [--json]\n"
    "                 [--jobs N|auto] [--memory-budget <bytes>]\n"
    "  seedarc split <archive> --generations <i,j,...> -o <new-archive> [--check] [--json]\n"
    "                [--jobs N|auto] [--memory-budget <bytes>]\n"
    "  seedarc describe <archive>\n"
    "  seedarc list <archive>\n"
    "  seedarc verify <archive> [--jobs N|auto] [--memory-budget <bytes>]\n"
    "  seedarc extract <archive> -o <new-directory> [--max-output <bytes>] [--no-recheck]\n"
    "                  [--jobs N|auto] [--memory-budget <bytes>] [<path>...]\n"
    "  seedarc --help | --version\n"
    "Operands after -- are never taken as options (paths that begin with '-').\n"
    "\n"
    "Tiers: smallest, smaller, medium (default), faster, fastest. A recipe is the canonical\n"
    "recipe text or its 0x Seed value; a tier only names a recipe, and the archive records the\n"
    "recipe. --jobs and --memory-budget change how fast it runs, never the archive bytes.\n"
    "A recipe ending in /x86 (every tier's does) filters x86 executables and shared libraries\n"
    "file by file before compressing; such archives need SeedArc with seed mapping revision 5.\n"
    "\n"
    "Constraints change the tier's recipe by fixed rules (the same on every machine) and print\n"
    "what they changed; if they cannot all be met, nothing is packed:\n"
    "  --fast-decode              Zstandard instead of LZMA2 (medium only; smallest and smaller\n"
    "                             have no fast-decode version)\n"
    "  --max-extract <bytes>      decode at most this much to extract one file (frame size)\n"
    "  --max-decode-memory <bytes>  memory to decode one frame (frame size)\n"
    "  --max-pack-memory <bytes>  memory of the packing process with one worker (dictionary,\n"
    "                             then frame size); also bounds the workers' memory budget\n"
    "\n"
    "Archive format version 1 is frozen: later versions of SeedArc keep reading it. SeedArc is\n"
    "still alpha software; keep other copies of data you cannot lose.\n"
    "\n"
    "An <input> is a file or a directory. One directory alone is packed as its contents (the\n"
    "paths below it); a single file, or each of several inputs, is stored under its own name\n"
    "(a directory's files below name/). Two inputs with the same name, or names differing only in\n"
    "case, are refused. Regular files are packed with their modification times, and so are\n"
    "empty directories; symbolic links and junctions are refused. Files larger than a frame\n"
    "are split over frames of their own. --max-files (default 2000000, at most 4000000)\n"
    "bounds the files and empty directories packed. Modification times are recorded rounded down\n"
    "to 100 ns, as NTFS keeps them, so the same files copied between Windows and Linux pack to "
    "the\n"
    "same bytes; --exact-times keeps every nanosecond the file system gives instead (consolidate\n"
    "always keeps the times the archive records). Every frame is decoded and checked while the\n"
    "archive is written. describe prints the recipe and sizes as JSON; list prints every file\n"
    "and empty directory (see below); verify decodes the\n"
    "whole archive and needs no source directory. Outputs are never overwritten: the archive\n"
    "and the extraction directory must not exist yet. Work happens in a temporary named\n"
    ".seedarc-<hex>.tmp next to the output; one may remain only if the process is killed.\n"
    "\n"
    "append writes a new archive: the old one's contents as they are plus a new generation\n"
    "with the files of the inputs, named as compress names them; paths already in the archive\n"
    "are refused. Without --tier or --recipe the new generation uses the last generation's\n"
    "recipe. consolidate\n"
    "repacks every generation into one (by default with the last generation's recipe); it\n"
    "extracts into a temporary directory next to the new archive first, so it needs free space\n"
    "for the whole tree there. extract with paths writes only those files and folders (archive\n"
    "paths, as list prints them; a folder means everything below it). describe prints the bytes\n"
    "extracting everything writes (expanded_bytes; copies of the same file count each time).\n"
    "extract warns when it would write at least 1 GiB and more than 1000 times the archive's\n"
    "size; --max-output refuses, before anything is written, when the selection is larger.\n"
    "extract and verify decode frames on --jobs threads (default auto: the processor's\n"
    "threads, at most 8), and extract also writes and checks files on that many; the files and\n"
    "any error reported do not depend on it. --memory-budget bounds the frames decoded at once\n"
    "(default with more than one thread: half of the memory). Before the new directory gets\n"
    "its name, extract re-reads every file it wrote and compares it with the archive's\n"
    "checksum; --no-recheck skips that re-read (faster). The decoded data is still checked\n"
    "before it is written, and the names, sizes and links of the files written still are.\n"
    "\n"
    "splice joins archives into a new one: every generation of each, in the order given, with\n"
    "their compressed data copied as it is (nothing is recompressed). A path in two archives, or\n"
    "two paths differing only in case, are refused. split writes the chosen generations of an\n"
    "archive (numbers as describe gives them, any of them, in any order) into a new archive, the\n"
    "same way; choosing every generation gives the same archive again. Recorded empty\n"
    "directories stay when every generation is chosen; otherwise only those below a top-level\n"
    "folder that holds a chosen file. Both decode and check every frame they copy. --check only\n"
    "reads the indexes and reports every problem found (writing nothing); --json prints the\n"
    "result, or the check, as JSON.\n"
    "\n"
    "list reads only the index, never the compressed data. One line per file, tab separated:\n"
    "size, modification time (UTC), generation, frames, the bytes decoded to extract that file\n"
    "alone, alias (stored once under an earlier file with the same bytes) and the path; then one\n"
    "line per recorded empty directory, its path ending in /.\n"
    "\n"
    "Exit codes: 0 success, 1 damaged or invalid archive, 2 usage error, 3 not implemented,\n"
    "4 cancelled, 5 I/O, conflict, limit, unsupported or path error.\n"
    "Planned commands (not implemented): search, benchmark\n";

// Command line arguments stay in the native encoding so that non-ASCII paths survive.
using Argument = fs::path::string_type;

bool is(const Argument &argument, std::string_view text) {
    return std::ranges::equal(argument, text, [](Argument::value_type left, char right) {
        return left == static_cast<Argument::value_type>(static_cast<unsigned char>(right));
    });
}

// For echoing user input in messages; anything outside printable ASCII becomes '?'.
std::string printable(const Argument &argument) {
    std::string text;
    for (const auto c : argument) {
        text += c >= 0x20 && c < 0x7f ? static_cast<char>(c) : '?';
    }
    return text;
}

// Tier names and recipes are ASCII; anything else cannot match one.
std::optional<std::string> ascii(const Argument &argument) {
    std::string text;
    for (const auto c : argument) {
        if (c < 0x20 || c >= 0x7f) {
            return std::nullopt;
        }
        text += static_cast<char>(c);
    }
    return text;
}

std::optional<std::uint64_t> parse_unsigned(const Argument &text) {
    if (text.empty() || text.size() > 20) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    for (const auto c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const auto digit = static_cast<std::uint64_t>(c - '0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) {
            return std::nullopt;
        }
        value = value * 10 + digit;
    }
    return value;
}

int exit_code(ErrorCode code) {
    switch (code) {
    case ErrorCode::malformed_archive:
    case ErrorCode::integrity_error:
    case ErrorCode::arithmetic_overflow:
        return 1;
    case ErrorCode::invalid_argument:
        return 2;
    case ErrorCode::not_implemented:
        return 3;
    case ErrorCode::cancelled:
        return 4;
    case ErrorCode::unsupported_feature:
    case ErrorCode::resource_limit:
    case ErrorCode::unsafe_path:
    case ErrorCode::io_error:
    case ErrorCode::output_conflict:
        return 5;
    }
    return 5;
}

// The code point of the UTF-8 sequence starting at text[i] if it is one a terminal acts on or
// that reorders or breaks the visible line: C0 and DEL, C1 (U+0080..U+009F, 8-bit CSI and OSC
// among them), the bidirectional marks, embeddings, overrides and isolates (U+061C, U+200E,
// U+200F, U+202A..U+202E, U+2066..U+2069) and the line and paragraph separators (U+2028,
// U+2029); with its length in bytes. Archive paths may hold all but C0 and DEL (ADR-0005).
std::optional<std::pair<char32_t, std::size_t>> control_at(std::string_view text, std::size_t i) {
    const auto b = [&](std::size_t k) { return static_cast<unsigned char>(text[i + k]); };
    const auto c = b(0);
    if (c < 0x20 || c == 0x7f) {
        return std::pair{static_cast<char32_t>(c), std::size_t{1}};
    }
    if (c == 0xc2 && i + 1 < text.size() && b(1) >= 0x80 && b(1) <= 0x9f) {
        return std::pair{static_cast<char32_t>(b(1)), std::size_t{2}};
    }
    if (c == 0xd8 && i + 1 < text.size() && b(1) == 0x9c) {
        return std::pair{char32_t{0x061c}, std::size_t{2}};
    }
    if ((c == 0xe2) && i + 2 < text.size() && (b(1) == 0x80 || b(1) == 0x81)) {
        const auto cp = static_cast<char32_t>(0x2000 + ((b(1) & 0x3f) << 6) + (b(2) & 0x3f));
        if (cp == 0x200e || cp == 0x200f || (cp >= 0x2028 && cp <= 0x202e) ||
            (cp >= 0x2066 && cp <= 0x2069)) {
            return std::pair{cp, std::size_t{3}};
        }
    }
    return std::nullopt;
}

// Text for a person's terminal: every control_at code point shown as <U+XXXX> (review
// 2026-12-14 R20: an archive path could move the cursor, set the window title or reorder what
// is shown). Everything else is unchanged.
std::string terminal_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        if (const auto control = control_at(text, i)) {
            constexpr char hex[] = "0123456789ABCDEF";
            out += "<U+";
            for (int shift = 12; shift >= 0; shift -= 4) {
                out += hex[(control->first >> shift) & 15];
            }
            out += '>';
            i += control->second;
        } else {
            out += text[i++];
        }
    }
    return out;
}

bool stdout_is_terminal() {
#ifdef _WIN32
    return _isatty(_fileno(stdout)) != 0;
#else
    return ::isatty(STDOUT_FILENO) != 0;
#endif
}

int report_error(const Error &error) {
    std::cerr << "seedarc: " << terminal_text(error.message) << '\n';
    return exit_code(error.code);
}

int usage_error(std::string message) {
    return report_error({ErrorCode::invalid_argument, std::move(message)});
}

std::stop_source &cancellation() {
    static std::stop_source source;
    return source;
}

#ifdef _WIN32
BOOL WINAPI on_console_event(DWORD) {
    cancellation().request_stop(); // the running operation cleans up and exits with code 4
    return TRUE;
}

// Ctrl+C / Ctrl+Break / closing the console request cancellation while a command runs. The
// handler is removed when the command ends, before the static stop_source can be destroyed
// (REV-002 3.2 item 6).
class CancelOnConsoleEvent {
  public:
    CancelOnConsoleEvent() : installed_(SetConsoleCtrlHandler(on_console_event, TRUE) != FALSE) {}
    CancelOnConsoleEvent(const CancelOnConsoleEvent &) = delete;
    CancelOnConsoleEvent &operator=(const CancelOnConsoleEvent &) = delete;
    ~CancelOnConsoleEvent() {
        if (installed_) {
            SetConsoleCtrlHandler(on_console_event, FALSE);
        }
    }

  private:
    bool installed_;
};
#else
// SIGINT / SIGTERM / SIGHUP request cancellation (the operation cleans up and exits with code
// 4), as Ctrl+C does on Windows. The signals are blocked and received by a dedicated thread with
// sigtimedwait, so no work happens in a signal handler (request_stop is not async-signal-safe).
// The signals are blocked before any worker thread starts, so the workers inherit the mask.
// SIGUSR2 is blocked too and only wakes the waiter when the command ends: without it the waiter
// noticed the end only after its sigtimedwait timed out, and every command waited up to that
// timeout (100 ms) before exiting (perceived-speed-r1 smoke test, 2026-12-10).
class CancelOnSignal {
  public:
    CancelOnSignal() {
        sigemptyset(&signals_);
        sigaddset(&signals_, SIGINT);
        sigaddset(&signals_, SIGTERM);
        sigaddset(&signals_, SIGHUP);
        sigaddset(&signals_, wake_signal);
        if (pthread_sigmask(SIG_BLOCK, &signals_, nullptr) != 0) {
            return; // signals keep their default action
        }
        waiter_ = std::jthread{[this](std::stop_token done) {
            const timespec interval{1, 0}; // a fallback only; the destructor wakes the waiter
            while (!done.stop_requested()) {
                const int got = sigtimedwait(&signals_, nullptr, &interval);
                if (got > 0 && got != wake_signal) {
                    cancellation().request_stop();
                }
            }
        }};
    }
    CancelOnSignal(const CancelOnSignal &) = delete;
    CancelOnSignal &operator=(const CancelOnSignal &) = delete;
    ~CancelOnSignal() {
        if (waiter_.joinable()) {
            waiter_.request_stop();
            // A blocked signal stays pending, so the wake-up is not lost even if the waiter is
            // not inside sigtimedwait yet. The jthread joins after this body.
            pthread_kill(waiter_.native_handle(), wake_signal);
        }
    }

  private:
    static constexpr int wake_signal = SIGUSR2;
    sigset_t signals_{};
    std::jthread waiter_;
};
#endif

struct Operands {
    std::vector<fs::path> positional;
    std::optional<fs::path> output;
    std::optional<Argument> tier;
    std::optional<Argument> recipe;
    bool jobs_given = false;
    std::optional<unsigned> jobs; // given but unset: auto
    std::optional<std::uint64_t> memory_budget;
    std::optional<std::uint64_t> max_files;
    bool exact_times = false;
    bool no_recheck = false;                               // extract only
    std::optional<std::uint64_t> max_output;               // extract only
    std::optional<std::vector<std::uint32_t>> generations; // split only
    bool check_only = false;                               // splice and split
    bool json = false;                                     // splice and split
    seedarc::experimental::Constraints constraints;
};

// "0,2,5": generation numbers, comma separated, each at most a u32.
std::optional<std::vector<std::uint32_t>> parse_generations(const Argument &text) {
    std::vector<std::uint32_t> out;
    Argument piece;
    for (std::size_t i = 0; i <= text.size(); ++i) {
        if (i < text.size() && text[i] != ',') {
            piece += text[i];
            continue;
        }
        const auto n = parse_unsigned(piece);
        if (!n || *n > std::numeric_limits<std::uint32_t>::max()) {
            return std::nullopt;
        }
        out.push_back(static_cast<std::uint32_t>(*n));
        piece.clear();
    }
    return out;
}

std::optional<Operands> parse_operands(const std::vector<Argument> &arguments, std::string &error) {
    Operands operands;
    const auto value = [&](std::size_t &i, bool already,
                           std::string_view what) -> const Argument * {
        if (already || i + 1 >= arguments.size()) {
            error = std::string{what} + " requires exactly one value";
            return nullptr;
        }
        return &arguments[++i];
    };
    for (std::size_t i = 2; i < arguments.size(); ++i) {
        const auto &a = arguments[i];
        if (is(a, "-o") || is(a, "--output")) {
            const auto *v = value(i, operands.output.has_value(), "-o");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.output = fs::path{*v};
        } else if (is(a, "--tier")) {
            const auto *v = value(i, operands.tier.has_value(), "--tier");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.tier = *v;
        } else if (is(a, "--recipe")) {
            const auto *v = value(i, operands.recipe.has_value(), "--recipe");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.recipe = *v;
        } else if (is(a, "--jobs")) {
            const auto *v = value(i, operands.jobs_given, "--jobs");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.jobs_given = true;
            if (!is(*v, "auto")) {
                const auto n = parse_unsigned(*v);
                if (!n || *n > std::numeric_limits<unsigned>::max()) {
                    error = "--jobs requires a number or auto";
                    return std::nullopt;
                }
                operands.jobs = static_cast<unsigned>(*n);
            }
        } else if (is(a, "--memory-budget")) {
            const auto *v = value(i, operands.memory_budget.has_value(), "--memory-budget");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.memory_budget = parse_unsigned(*v);
            if (!operands.memory_budget) {
                error = "--memory-budget requires a number of bytes";
                return std::nullopt;
            }
        } else if (is(a, "--max-extract") || is(a, "--max-decode-memory") ||
                   is(a, "--max-pack-memory")) {
            auto &c = operands.constraints;
            auto &slot = is(a, "--max-extract")         ? c.max_extract_bytes
                         : is(a, "--max-decode-memory") ? c.max_decode_memory
                                                        : c.max_pack_memory;
            const auto name = printable(a);
            const auto *v = value(i, slot.has_value(), name);
            if (v == nullptr) {
                return std::nullopt;
            }
            slot = parse_unsigned(*v);
            if (!slot) {
                error = name + " requires a number of bytes";
                return std::nullopt;
            }
        } else if (is(a, "--fast-decode")) {
            if (operands.constraints.fast_decode) {
                error = "--fast-decode given twice";
                return std::nullopt;
            }
            operands.constraints.fast_decode = true;
        } else if (is(a, "--exact-times")) {
            if (operands.exact_times) {
                error = "--exact-times given twice";
                return std::nullopt;
            }
            operands.exact_times = true;
        } else if (is(a, "--no-recheck")) {
            if (operands.no_recheck) {
                error = "--no-recheck given twice";
                return std::nullopt;
            }
            operands.no_recheck = true;
        } else if (is(a, "--generations")) {
            const auto *v = value(i, operands.generations.has_value(), "--generations");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.generations = parse_generations(*v);
            if (!operands.generations) {
                error = "--generations requires generation numbers separated by commas, e.g. 0,2";
                return std::nullopt;
            }
        } else if (is(a, "--check") || is(a, "--json")) {
            auto &flag = is(a, "--check") ? operands.check_only : operands.json;
            if (flag) {
                error = printable(a) + " given twice";
                return std::nullopt;
            }
            flag = true;
        } else if (is(a, "--max-files")) {
            const auto *v = value(i, operands.max_files.has_value(), "--max-files");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.max_files = parse_unsigned(*v);
            if (!operands.max_files || *operands.max_files == 0 ||
                *operands.max_files > seedarc::experimental::max_archive_files) {
                error = "--max-files requires a number from 1 to " +
                        std::to_string(seedarc::experimental::max_archive_files);
                return std::nullopt;
            }
        } else if (is(a, "--max-output")) {
            const auto *v = value(i, operands.max_output.has_value(), "--max-output");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.max_output = parse_unsigned(*v);
            if (!operands.max_output) {
                error = "--max-output requires a number of bytes";
                return std::nullopt;
            }
        } else if (is(a, "--")) {
            // Everything after "--" is an operand, so a path may begin with '-' (review
            // 2026-12-14 R21).
            operands.positional.insert(operands.positional.end(),
                                       arguments.begin() + static_cast<std::ptrdiff_t>(i) + 1,
                                       arguments.end());
            break;
        } else if (!a.empty() && a.front() == '-') {
            error = "unknown option: " + printable(a);
            return std::nullopt;
        } else {
            operands.positional.emplace_back(a);
        }
    }
    return operands;
}

// The pack options of compress, append and consolidate. Without --tier and --recipe: the default
// tier for compress; empty (the last generation's recipe) for the others. Returns an exit code on
// a usage error. Constraints (ADR-0013 amendment 2) change the tier's recipe and need a tier.
struct PackChoice {
    std::string tier_name;
    std::vector<seedarc::experimental::ConstraintChange> changes;
};

std::optional<int> pack_options(const Operands &o, bool default_to_tier,
                                seedarc::experimental::PackOptions &options, PackChoice &choice) {
    using namespace seedarc::experimental;
    if (o.tier && o.recipe) {
        return usage_error("give either --tier or --recipe, not both");
    }
    if (o.constraints.any() && !o.tier && (o.recipe || !default_to_tier)) {
        return usage_error("--max-extract, --max-decode-memory, --max-pack-memory and "
                           "--fast-decode apply to a tier, not to a recipe; give --tier");
    }
    if (o.recipe) {
        const auto text = ascii(*o.recipe);
        // An empty recipe would mean "the last generation's" to append and consolidate
        // (REV-002 3.2 item 5); leaving out --recipe says that, so an empty one is refused.
        if (!text || text->empty()) {
            return usage_error("not a solid recipe (canonical text or 0x Seed value)");
        }
        options.recipe = *text;
    } else if (o.tier || default_to_tier) {
        const auto name = o.tier ? ascii(*o.tier) : std::optional<std::string>{default_tier};
        const auto tier = find_tier(name ? std::string_view{*name} : std::string_view{"?"});
        if (!tier) {
            return report_error(tier.error());
        }
        choice.tier_name = tier->name;
        options.recipe = tier->recipe;
        options.memory_budget_percent = tier->memory_budget_percent;
        if (o.constraints.any()) {
            auto constrained = constrain_tier(*tier, o.constraints);
            if (!constrained) {
                return report_error(constrained.error());
            }
            options.recipe = std::move(constrained->recipe);
            choice.changes = std::move(constrained->changes);
        }
    }
    options.jobs = o.jobs;
    options.memory_budget = o.memory_budget;
    if (o.constraints.max_pack_memory) { // also the workers' budget (never changes the bytes)
        options.memory_budget = std::min(o.memory_budget.value_or(*o.constraints.max_pack_memory),
                                         *o.constraints.max_pack_memory);
    }
    options.max_files = o.max_files.value_or(default_max_files);
    if (o.exact_times) {
        options.time_resolution_ns = exact_time_resolution_ns;
    }
    return std::nullopt;
}

// The recipe, constraint, Seed and workers lines of a pack summary.
void print_recipe(const seedarc::experimental::PackSummary &packed, const PackChoice &choice,
                  bool from_last) {
    std::cout << "recipe: " << packed.recipe;
    if (!choice.tier_name.empty()) {
        std::cout << " (tier " << choice.tier_name
                  << (choice.changes.empty() ? "" : ", constrained") << ')';
    } else if (from_last) {
        std::cout << " (the last generation's)";
    }
    for (const auto &c : choice.changes) {
        std::cout << "\nconstraint: " << c.constraint << " changed " << c.field << ' ' << c.from
                  << " -> " << c.to;
    }
    std::cout << "\nseed: 0x" << std::hex << packed.recipe_seed;
    if (packed.given_seed && *packed.given_seed != packed.recipe_seed) {
        std::cout << " (canonical; given 0x" << *packed.given_seed << ')';
    }
    std::cout << std::dec << "\nworkers: " << packed.jobs.workers
              << (packed.jobs.automatic ? " (auto, limited by " + packed.jobs.limited_by + ")"
                                        : std::string{})
              << '\n';
}

int compress(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    PackOptions options;
    PackChoice choice;
    if (const auto bad = pack_options(o, true, options, choice)) {
        return *bad;
    }
    const auto packed = pack_tree(std::span{o.positional}, *o.output, options, stop);
    if (!packed) {
        return report_error(packed.error());
    }
    std::cout << "compressed: " << packed->files << " files, " << packed->input_bytes
              << " bytes -> " << packed->archive_bytes << " bytes, " << packed->frames
              << " frames\n"
              << "also: " << packed->empty_directories << " empty directories, "
              << packed->split_files << " files split over frames\n";
    print_recipe(*packed, choice, false);
    return std::cout ? 0 : 5;
}

int append(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    PackOptions options;
    PackChoice choice;
    if (const auto bad = pack_options(o, false, options, choice)) {
        return *bad;
    }
    const auto r = append_tree(o.positional.front(), std::span{o.positional}.subspan(1), *o.output,
                               options, stop);
    if (!r) {
        return report_error(r.error());
    }
    const auto &added = r->added;
    std::cout << "appended: generation " << r->generation << ", " << added.files << " files, "
              << added.input_bytes << " bytes, " << added.frames << " frames\n"
              << "archive: " << r->old_archive_bytes << " -> " << added.archive_bytes << " bytes, "
              << added.empty_directories << " empty directories\n";
    print_recipe(added, choice, r->recipe_from_last);
    return std::cout ? 0 : 5;
}

int consolidate(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    PackOptions options;
    PackChoice choice;
    if (const auto bad = pack_options(o, false, options, choice)) {
        return *bad;
    }
    const auto r = consolidate_archive(o.positional.front(), *o.output, options, stop);
    if (!r) {
        return report_error(r.error());
    }
    const auto &packed = r->packed;
    std::cout << "consolidated: " << r->generations_before << " generations, "
              << r->archive_bytes_before << " -> " << packed.archive_bytes << " bytes\n"
              << "files: " << packed.files << ", " << packed.input_bytes << " bytes, "
              << packed.frames << " frames, " << packed.empty_directories << " empty directories\n";
    print_recipe(packed, choice, r->recipe_from_last);
    if (!r->leftover.empty()) {
        std::cerr << "seedarc: warning: the archive is complete, but " << r->leftover << '\n';
    }
    return std::cout ? 0 : 5;
}

// Archive paths from the command line: UTF-8, '/' separated (on Windows '\' is taken as '/').
// A path with no UTF-8 spelling (an unpaired surrogate on Windows) is a usage error, not an
// unexpected failure (review 2026-12-14 R23).
std::optional<std::vector<std::string>> archive_paths(std::span<const fs::path> given) {
    std::vector<std::string> out;
    for (const auto &p : given) {
        try {
            const auto u = p.generic_u8string();
            out.emplace_back(reinterpret_cast<const char *>(u.data()), u.size());
        } catch (const std::system_error &) {
            return std::nullopt;
        }
    }
    return out;
}

// JSON string; besides what JSON requires, DEL, C1, the bidirectional controls and U+2028 /
// U+2029 are escaped too (review 2026-12-14 R20), so the text is safe to show and to embed.
std::string json_string(std::string_view value) {
    std::string out = "\"";
    for (std::size_t i = 0; i < value.size();) {
        const auto raw = value[i];
        if (raw == '"' || raw == '\\') {
            out += '\\';
            out += raw;
            ++i;
        } else if (const auto control = control_at(value, i)) {
            constexpr char hex[] = "0123456789abcdef";
            out += "\\u";
            for (int shift = 12; shift >= 0; shift -= 4) {
                out += hex[(control->first >> shift) & 15];
            }
            i += control->second;
        } else {
            out += raw;
            ++i;
        }
    }
    return out + '"';
}

int describe(const fs::path &archive) {
    const auto d = seedarc::experimental::describe_archive(archive);
    if (!d) {
        return report_error(d.error());
    }
    std::cout << "{\"format\":\"seedarc\",\"format_version\":" << d->format_version
              << ",\"experimental\":" << (d->experimental ? "true" : "false")
              << ",\"archive_bytes\":" << d->archive_bytes << ",\"files\":" << d->files
              << ",\"empty_directories\":" << d->empty_directories
              << ",\"split_files\":" << d->split_files << ",\"trailer_level\":" << d->trailer_level
              << ",\"recipe\":" << json_string(d->recipe) << ",\"recipe_seed\":" << d->recipe_seed
              << ",\"generations\":[";
    for (std::size_t i = 0; i < d->generations.size(); ++i) {
        const auto &g = d->generations[i];
        std::cout << (i == 0 ? "" : ",") << "{\"index\":" << g.index << ",\"files\":" << g.files
                  << ",\"frames\":" << g.frames << ",\"raw_bytes\":" << g.raw_bytes
                  << ",\"recipe\":" << json_string(g.recipe) << ",\"recipe_seed\":" << g.recipe_seed
                  << '}';
    }
    std::cout << "],\"frames\":" << d->frames
              << ",\"max_frame_raw_bytes\":" << d->max_frame_raw_bytes
              << ",\"raw_bytes\":" << d->raw_bytes << ",\"alias_files\":" << d->alias_files
              << ",\"alias_bytes\":" << d->alias_bytes
              << ",\"expanded_bytes\":" << d->expanded_bytes
              << ",\"trailer_stored_bytes\":" << d->trailer_stored_bytes
              << ",\"trailer_raw_bytes\":" << d->trailer_raw_bytes << "}\n";
    return std::cout ? 0 : 5;
}

std::string_view code_name(ErrorCode code) {
    switch (code) {
    case ErrorCode::invalid_argument:
        return "invalid_argument";
    case ErrorCode::arithmetic_overflow:
        return "arithmetic_overflow";
    case ErrorCode::not_implemented:
        return "not_implemented";
    case ErrorCode::malformed_archive:
        return "malformed_archive";
    case ErrorCode::unsupported_feature:
        return "unsupported_feature";
    case ErrorCode::resource_limit:
        return "resource_limit";
    case ErrorCode::unsafe_path:
        return "unsafe_path";
    case ErrorCode::io_error:
        return "io_error";
    case ErrorCode::output_conflict:
        return "output_conflict";
    case ErrorCode::integrity_error:
        return "integrity_error";
    case ErrorCode::cancelled:
        return "cancelled";
    }
    return "unknown";
}

std::string sources_json(std::span<const seedarc::experimental::GenerationSource> sources) {
    std::string out = "[";
    for (std::size_t i = 0; i < sources.size(); ++i) {
        out += (i == 0 ? "{\"input\":" : ",{\"input\":") + std::to_string(sources[i].input) +
               ",\"generation\":" + std::to_string(sources[i].generation) + "}";
    }
    return out + "]";
}

// splice / split --check: every problem found, or the new archive's numbers. Exit code: 0, or
// that of the first problem.
int print_check(const seedarc::experimental::GenerationsCheck &c, bool json) {
    if (json) {
        std::cout << "{\"ok\":" << (c.ok() ? "true" : "false") << ",\"issues\":[";
        for (std::size_t i = 0; i < c.issues.size(); ++i) {
            const auto &issue = c.issues[i];
            std::cout << (i == 0 ? "" : ",") << "{\"code\":\"" << code_name(issue.code)
                      << "\",\"message\":" << json_string(issue.message);
            if (issue.input) {
                std::cout << ",\"input\":" << *issue.input;
            }
            std::cout << '}';
        }
        std::cout << "],\"path_conflicts\":" << c.path_conflicts
                  << ",\"generations\":" << sources_json(c.generations) << ",\"files\":" << c.files
                  << ",\"empty_directories\":" << c.empty_directories << ",\"frames\":" << c.frames
                  << ",\"bytes_before_trailer\":" << c.bytes_before_trailer << "}\n";
    } else if (c.ok()) {
        std::cout << "check: ok, " << c.generations.size() << " generations, " << c.files
                  << " files, " << c.empty_directories << " empty directories, " << c.frames
                  << " frames, " << c.bytes_before_trailer << " bytes before the trailer\n";
    } else {
        for (const auto &issue : c.issues) {
            std::cerr << "seedarc: " << terminal_text(issue.message) << '\n';
        }
    }
    if (!std::cout) {
        return 5;
    }
    return c.ok() ? 0 : exit_code(c.issues.front().code);
}

int print_generations(std::string_view verb, const seedarc::experimental::GenerationsSummary &s,
                      bool json) {
    if (json) {
        std::cout << "{\"generations\":" << sources_json(s.generations) << ",\"files\":" << s.files
                  << ",\"empty_directories\":" << s.empty_directories << ",\"frames\":" << s.frames
                  << ",\"archive_bytes\":" << s.archive_bytes
                  << ",\"input_archive_bytes\":" << s.input_archive_bytes << "}\n";
    } else {
        std::cout << verb << ": " << s.generations.size() << " generations, " << s.files
                  << " files, " << s.empty_directories << " empty directories, " << s.frames
                  << " frames\n"
                  << "archive: " << s.input_archive_bytes << " bytes read -> " << s.archive_bytes
                  << " bytes\n";
        for (std::size_t i = 0; i < s.generations.size(); ++i) {
            std::cout << "generation " << i << ": archive " << s.generations[i].input + 1
                      << ", generation " << s.generations[i].generation << '\n';
        }
    }
    return std::cout ? 0 : 5;
}

int splice_or_split(const Operands &o, bool splice, std::size_t threads, std::stop_token stop) {
    using namespace seedarc::experimental;
    const std::span<const std::uint32_t> chosen =
        o.generations ? std::span<const std::uint32_t>{*o.generations}
                      : std::span<const std::uint32_t>{};
    if (o.check_only) {
        return print_check(splice ? check_splice(o.positional, *o.output, stop)
                                  : check_split(o.positional.front(), chosen, *o.output, stop),
                           o.json);
    }
    GenerationsOptions options;
    options.jobs = threads;
    options.memory_budget = o.memory_budget;
    const auto r = splice ? splice_archives(o.positional, *o.output, options, stop)
                          : split_archive(o.positional.front(), chosen, *o.output, options, stop);
    if (!r) {
        return report_error(r.error());
    }
    return print_generations(splice ? "spliced" : "split", *r, o.json);
}

// Nanoseconds since 1970 as 2020-01-02T03:04:05.123456789Z (also before 1970).
std::string utc_text(std::int64_t ns) {
    using namespace std::chrono;
    constexpr std::int64_t per_day = 86'400'000'000'000;
    auto days_since = ns / per_day;
    auto in_day = ns % per_day;
    if (in_day < 0) {
        --days_since;
        in_day += per_day;
    }
    const year_month_day ymd{sys_days{days{days_since}}};
    const auto seconds = in_day / 1'000'000'000;
    // One formatting call (review 2026-12-14 R24: about 15 strings per line before).
    return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:09}Z", static_cast<int>(ymd.year()),
                       static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()),
                       seconds / 3600, seconds / 60 % 60, seconds % 60, in_day % 1'000'000'000);
}

int list(const fs::path &archive) {
    const auto l = seedarc::experimental::list_archive(archive);
    if (!l) {
        return report_error(l.error());
    }
    std::uint64_t bytes = 0;
    for (const auto &f : l->files) {
        bytes += f.size;
    }
    // Paths go to a terminal escaped (R20); to a pipe or file byte for byte.
    const bool terminal = stdout_is_terminal();
    const auto shown = [terminal](const std::string &path) {
        return terminal ? terminal_text(path) : path;
    };
    std::cout << "size\tmodified (UTC)\tgeneration\tframes\tdecode bytes\talias\tpath\n";
    for (const auto &f : l->files) {
        if (!std::cout) {
            return 5; // a closed pipe (| head): stop, main reports it (review 2026-12-14 R24)
        }
        std::cout << f.size << '\t' << utc_text(f.modified) << '\t' << f.generation << '\t'
                  << f.first_frame;
        if (f.frames > 1) {
            std::cout << '-' << f.first_frame + f.frames - 1;
        }
        std::cout << '\t' << f.decode_bytes << '\t' << (f.alias ? "alias" : "-") << '\t'
                  << shown(f.path) << '\n';
    }
    for (const auto &d : l->empty_directories) {
        std::cout << "-\t-\t-\t-\t-\t-\t" << shown(d) << "/\n";
    }
    std::cout << l->files.size() << " files, " << bytes << " bytes, " << l->empty_directories.size()
              << " empty directories\n";
    return std::cout ? 0 : 5;
}

int run(const std::vector<Argument> &arguments) {
    using namespace seedarc::experimental;
    if (arguments.size() < 2) {
        std::cerr << help;
        return usage_error("a command is required");
    }
    const auto &command = arguments[1];
    if (is(command, "search") || is(command, "benchmark")) {
        return report_error(
            {ErrorCode::not_implemented, "command is not implemented yet: " + printable(command)});
    }
    if (is(command, "--help") || is(command, "-h") || is(command, "help") ||
        is(command, "--version")) {
        if (arguments.size() != 2) {
            return usage_error("unexpected extra arguments");
        }
        if (is(command, "--version")) {
            std::cout << "SeedArc " << seedarc::version() << '\n';
        } else {
            std::cout << help;
        }
        return 0;
    }
    const bool is_compress = is(command, "compress");
    const bool is_append = is(command, "append");
    const bool is_consolidate = is(command, "consolidate");
    const bool is_extract = is(command, "extract");
    const bool is_splice = is(command, "splice");
    const bool is_split = is(command, "split");
    const bool packs = is_compress || is_append || is_consolidate;
    const bool moves = is_splice || is_split; // whole generations, nothing recompressed
    if (!packs && !moves && !is_extract && !is(command, "verify") && !is(command, "describe") &&
        !is(command, "list")) {
        return usage_error("unknown command or option: " + printable(command));
    }
    std::string problem;
    const auto operands = parse_operands(arguments, problem);
    if (!operands) {
        return usage_error(std::move(problem));
    }
    const auto count = operands->positional.size();
    if (is_append || is_splice ? count < 2 : is_extract || is_compress ? count == 0 : count != 1) {
        return usage_error(is_append     ? std::string{"append requires an archive and an input"}
                           : is_splice   ? std::string{"splice requires at least two archives"}
                           : is_extract  ? std::string{"extract requires an archive"}
                           : is_compress ? std::string{"compress requires an input"}
                                         : printable(command) + " requires exactly one input path");
    }
    if ((packs || moves || is_extract) != operands->output.has_value()) {
        return usage_error(packs || moves || is_extract ? printable(command) + " requires -o <path>"
                                                        : printable(command) + " does not take -o");
    }
    if (is_split != operands->generations.has_value()) {
        return usage_error(is_split ? std::string{"split requires --generations"}
                                    : std::string{"--generations applies only to split"});
    }
    if (!moves && (operands->check_only || operands->json)) {
        return usage_error("--check and --json apply only to splice and split");
    }
    const bool decodes = is_extract || is(command, "verify") || moves;
    if (!packs && (operands->tier || operands->recipe || operands->max_files ||
                   operands->constraints.any() || operands->exact_times)) {
        return usage_error("--tier, --recipe, --max-files, --exact-times and the constraints "
                           "apply only to compress, append and consolidate");
    }
    if (!packs && !decodes && (operands->jobs_given || operands->memory_budget)) {
        return usage_error("--jobs and --memory-budget apply to compress, append, consolidate, "
                           "splice, split, extract and verify");
    }
    // DES-003: threads to decode (and for extract, to write and check) with. Not given or auto:
    // the processor's threads, at most 8 (P5, 2026-12-12: the smallest count within 10% of the
    // fastest on every measured tree and tier was 4, India's auto).
    // Checked before any work: packing would otherwise refuse it only after reading the whole
    // tree, or after consolidate has decoded every generation (REV-002 3.2 item 7).
    if (operands->jobs && (*operands->jobs < 1 || *operands->jobs > 16)) {
        return usage_error("--jobs must be 1 to 16, or auto");
    }
    const std::size_t threads =
        operands->jobs
            ? *operands->jobs
            : std::min<std::size_t>(std::max(1U, std::thread::hardware_concurrency()), 8);
    if (!is_extract && operands->max_output) {
        return usage_error("--max-output applies only to extract");
    }
    if (!is_extract && operands->no_recheck) {
        return usage_error("--no-recheck applies only to extract");
    }
    if (is_consolidate && operands->exact_times) {
        return usage_error("consolidate keeps the times the archive records; --exact-times "
                           "applies to compress and append");
    }
    const auto &input = operands->positional.front();
    if (is(command, "describe")) {
        return describe(input);
    }
    if (is(command, "list")) {
        return list(input);
    }
#ifdef _WIN32
    const CancelOnConsoleEvent cancel_on_console_event;
#else
    const CancelOnSignal cancel_on_signal;
#endif
    const auto stop = cancellation().get_token();
    if (is_compress) {
        return compress(*operands, stop);
    }
    if (is_append) {
        return append(*operands, stop);
    }
    if (is_consolidate) {
        return consolidate(*operands, stop);
    }
    if (moves) {
        return splice_or_split(*operands, is_splice, threads, stop);
    }
    if (is_extract) {
        const auto chosen = archive_paths(std::span{operands->positional}.subspan(1));
        if (!chosen) {
            return usage_error("a path to extract is not valid Unicode");
        }
        const auto &selected = *chosen;
        seedarc::experimental::ExtractOptions options;
        options.max_output_bytes = operands->max_output;
        options.decode_jobs = threads;
        options.write_jobs = threads;
        options.memory_budget = operands->memory_budget;
        options.recheck_contents = !operands->no_recheck;
        // The user's choice (expansion-limits.md): warn about a suspicious expansion, then go on;
        // only --max-output refuses.
        options.on_plan = [](std::uint64_t output, std::uint64_t archive_bytes) {
            if (seedarc::experimental::expansion_is_suspicious(output, archive_bytes)) {
                std::cerr << "seedarc: warning: extracting writes " << output << " bytes from a "
                          << archive_bytes << "-byte archive (more than "
                          << seedarc::experimental::expansion_warn_ratio
                          << " times its size); use --max-output to set a limit\n";
            }
        };
        const auto r = extract_archive(input, *operands->output, selected, options, stop);
        if (!r) {
            return report_error(r.error());
        }
        std::cout << "extracted: " << r->files << " files, " << r->bytes << " bytes, "
                  << r->directories << " directories, " << r->frames << " frames\n";
        return std::cout ? 0 : 5;
    }
    seedarc::experimental::VerifyOptions verify;
    verify.jobs = threads;
    verify.memory_budget = operands->memory_budget;
    const auto r = verify_archive(input, verify, stop);
    if (!r) {
        return report_error(r.error());
    }
    std::cout << "verified: " << r->files << " files, " << r->bytes << " bytes, " << r->frames
              << " frames\n";
    return std::cout ? 0 : 5;
}

#ifdef _WIN32
// Output is UTF-8: a console shows it as such while the command runs, and gets its own code
// page back afterwards (review 2026-12-14 R23). Nothing changes without a console.
struct Utf8Console {
    UINT previous = GetConsoleOutputCP(); // 0 without a console
    Utf8Console() {
        if (previous != 0 && previous != CP_UTF8) {
            SetConsoleOutputCP(CP_UTF8);
        }
    }
    ~Utf8Console() {
        if (previous != 0 && previous != CP_UTF8) {
            SetConsoleOutputCP(previous);
        }
    }
    Utf8Console(const Utf8Console &) = delete;
    Utf8Console &operator=(const Utf8Console &) = delete;
};
#endif
} // namespace

int main(int argc, char *argv[]) {
    // Only iostreams write the output, so they need not stay in step with C stdio (review
    // 2026-12-14 R24: a listing of millions of lines).
    std::ios::sync_with_stdio(false);
#ifdef _WIN32
    const Utf8Console console;
#endif
    // REV-002 4.1 item 6: output that fails only when the buffer is flushed at exit, and an
    // exception that escapes a command, end with exit code 5 and a message, not success or a
    // crash. Reading the arguments is inside too (R23: it allocates).
    try {
        std::vector<Argument> arguments;
#ifdef _WIN32
        (void)argc;
        (void)argv;
        int count = 0;
        const std::unique_ptr<wchar_t *, decltype(&LocalFree)> wide{
            CommandLineToArgvW(GetCommandLineW(), &count), &LocalFree};
        if (wide == nullptr) {
            return report_error({ErrorCode::io_error, "cannot read the command line"});
        }
        arguments.assign(wide.get(), wide.get() + count);
#else
        arguments.assign(argv, argv + argc);
#endif
        const int code = run(arguments);
        // Whatever the command returned, output that could not be written is reported (review
        // 2026-12-14 R22: a command that already returned 5 for it, or a failed check whose
        // JSON was lost, used to end without a word).
        if (!std::cout.flush()) {
            const auto written = report_error({ErrorCode::io_error, "cannot write the output"});
            return code == 0 ? written : code;
        }
        return code;
    } catch (const std::bad_alloc &) {
        return report_error({ErrorCode::resource_limit, "out of memory"});
    } catch (const std::exception &e) {
        return report_error({ErrorCode::io_error, std::string{"unexpected failure: "} + e.what()});
    }
}
