// SPDX-License-Identifier: GPL-3.0-or-later
// The CLI's command line (moved out of main.cpp unchanged, review 2026-12-14 batch 4).
#include "args.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>

namespace seedarc::cli {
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
        } else if (is(a, "--format")) {
            const auto *v = value(i, operands.format.has_value(), "--format");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.format = *v;
        } else if (is(a, "--front-tables")) {
            const auto *v = value(i, operands.front_tables.has_value(), "--front-tables");
            if (v == nullptr) {
                return std::nullopt;
            }
            if (!is(*v, "on") && !is(*v, "off")) {
                error = "--front-tables takes on or off";
                return std::nullopt;
            }
            operands.front_tables = is(*v, "on");
        } else if (is(a, "--name-encoding")) {
            const auto *v = value(i, operands.name_encoding.has_value(), "--name-encoding");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.name_encoding = *v;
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
        } else if (is(a, "--salvage")) {
            if (operands.salvage) {
                error = "--salvage given twice";
                return std::nullopt;
            }
            operands.salvage = true;
        } else if (is(a, "--in-place")) {
            if (operands.in_place) {
                error = "--in-place given twice";
                return std::nullopt;
            }
            operands.in_place = true;
        } else if (is(a, "--password-stdin")) {
            if (operands.password_stdin) {
                error = "--password-stdin given twice";
                return std::nullopt;
            }
            operands.password_stdin = true;
        } else if (is(a, "--encrypt") || is(a, "--encrypt-names")) {
            auto &flag = is(a, "--encrypt") ? operands.encrypt : operands.encrypt_names;
            if (flag) {
                error = printable(a) + " given twice";
                return std::nullopt;
            }
            flag = true;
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
        } else if (is(a, "--into")) {
            const auto *v = value(i, operands.into.has_value(), "--into");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.into = fs::path{*v};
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
} // namespace seedarc::cli
