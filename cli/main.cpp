// SPDX-License-Identifier: GPL-3.0-or-later
// The M3 container behind compress / verify / extract was removed on 2026-12-02; the commands
// come back on the solid recipe format (docs/core-port-plan.md, P3). Until then they report that
// they are not available. Argument handling, cancellation and exit codes return with them.
#include "seedarc/error.hpp"
#include "seedarc/version.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#endif

namespace {
namespace fs = std::filesystem;
using seedarc::Error;
using seedarc::ErrorCode;

constexpr std::string_view help =
    "SeedArc - experimental compression project (alpha)\n"
    "Usage:\n"
    "  seedarc --help | --version\n"
    "\n"
    "compress, verify and extract are being rebuilt on the solid recipe format and are not\n"
    "available in this build. The earlier experimental chunked format (M3) was removed.\n"
    "\n"
    "Exit codes: 0 success, 1 damaged or invalid archive, 2 usage error, 3 not implemented,\n"
    "4 cancelled, 5 I/O, conflict, limit or path error.\n"
    "Planned commands (not implemented): compress, verify, extract, search, benchmark\n";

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

int report_error(const Error &error) {
    std::cerr << "seedarc: " << error.message << '\n';
    return exit_code(error.code);
}

int usage_error(std::string message) {
    return report_error({ErrorCode::invalid_argument, std::move(message)});
}

int run(const std::vector<Argument> &arguments) {
    if (arguments.size() < 2) {
        std::cerr << help;
        return usage_error("a command is required");
    }
    const auto &command = arguments[1];
    if (is(command, "compress") || is(command, "verify") || is(command, "extract") ||
        is(command, "search") || is(command, "benchmark")) {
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
    return usage_error("unknown command or option: " + printable(command));
}
} // namespace

int main(int argc, char *argv[]) {
    std::vector<Argument> arguments;
#ifdef _WIN32
    (void)argc;
    (void)argv;
    int count = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == nullptr) {
        return report_error({ErrorCode::io_error, "cannot read the command line"});
    }
    arguments.assign(wide, wide + count);
    LocalFree(wide);
#else
    arguments.assign(argv, argv + argc);
#endif
    return run(arguments);
}
