// SPDX-License-Identifier: GPL-3.0-or-later
// The CLI's command line (moved out of main.cpp unchanged, review 2026-12-14 batch 4).
#include "args.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <limits>
#include <system_error>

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

std::optional<std::int64_t> parse_utc(const Argument &text) {
    using namespace std::chrono;
    if (is(text, "now")) {
        return duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
    }
    constexpr std::string_view shape = "dddd-dd-ddTdd:dd:dd"; // d: a digit
    if (text.size() <= shape.size() || text.back() != 'Z') {
        return std::nullopt;
    }
    const auto digit = [&](std::size_t i) { return text[i] >= '0' && text[i] <= '9'; };
    for (std::size_t i = 0; i < shape.size(); ++i) {
        if (shape[i] == 'd' ? !digit(i) : text[i] != static_cast<Argument::value_type>(shape[i])) {
            return std::nullopt;
        }
    }
    const auto number = [&](std::size_t at, std::size_t count) {
        int value = 0;
        for (auto i = at; i < at + count; ++i) {
            value = value * 10 + static_cast<int>(text[i] - '0');
        }
        return value;
    };
    std::int64_t fraction = 0;
    if (const auto rest = text.size() - 1 - shape.size(); rest != 0) { // .d to .ddddddddd
        if (rest < 2 || rest > 10 || text[shape.size()] != '.') {
            return std::nullopt;
        }
        for (std::size_t k = 0; k < 9; ++k) {
            const auto i = shape.size() + 1 + k;
            if (k + 1 < rest && !digit(i)) {
                return std::nullopt;
            }
            fraction = fraction * 10 + (k + 1 < rest ? static_cast<int>(text[i] - '0') : 0);
        }
    }
    const year_month_day day{year{number(0, 4)}, month{static_cast<unsigned>(number(5, 2))},
                             std::chrono::day{static_cast<unsigned>(number(8, 2))}};
    const auto h = number(11, 2), m = number(14, 2), s = number(17, 2);
    if (!day.ok() || day.year() < year{1678} || day.year() > year{2261} || h > 23 || m > 59 ||
        s > 59) {
        return std::nullopt;
    }
    return duration_cast<nanoseconds>(sys_days{day}.time_since_epoch() + hours{h} + minutes{m} +
                                      seconds{s})
               .count() +
           fraction;
}

std::optional<std::uint64_t> parse_size(const Argument &text) {
    constexpr std::string_view units = "KMGT";
    int shift = 0;
    auto digits = text;
    for (std::size_t u = 0; u < units.size() && !text.empty(); ++u) {
        if (text.back() == static_cast<Argument::value_type>(units[u])) {
            shift = 10 * static_cast<int>(u + 1);
            digits.pop_back();
        }
    }
    const auto n = parse_unsigned(digits);
    if (!n || *n > (std::numeric_limits<std::uint64_t>::max() >> shift)) {
        return std::nullopt;
    }
    return *n << shift;
}

std::optional<seedarc::experimental::Recovery> parse_recovery(const Argument &text) {
    using seedarc::experimental::Recovery;
    if (is(text, "off")) {
        return Recovery{};
    }
    if (text.size() < 2 || (text.back() != '%' && text.back() != 'v')) {
        return std::nullopt;
    }
    const auto n = parse_unsigned(text.substr(0, text.size() - 1));
    if (!n || *n < 1 || *n > 100) {
        return std::nullopt;
    }
    return Recovery{text.back() == '%' ? Recovery::Kind::percent : Recovery::Kind::volumes,
                    static_cast<std::uint16_t>(*n)};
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
        } else if (is(a, "--pad")) {
            const auto *v = value(i, operands.pad.has_value(), "--pad");
            if (v == nullptr) {
                return std::nullopt;
            }
            if (!is(*v, "on") && !is(*v, "off")) {
                error = "--pad takes on or off";
                return std::nullopt;
            }
            operands.pad = is(*v, "on");
        } else if (is(a, "--block")) {
            const auto *v = value(i, operands.small_blocks.has_value(), "--block");
            if (v == nullptr) {
                return std::nullopt;
            }
            using seedarc::experimental::SmallBlocks;
            if (is(*v, "4M")) {
                operands.small_blocks = SmallBlocks::mib4;
            } else if (is(*v, "1M")) {
                operands.small_blocks = SmallBlocks::mib1;
            } else if (is(*v, "file")) {
                operands.small_blocks = SmallBlocks::file;
            } else {
                error = "--block takes 4M, 1M or file";
                return std::nullopt;
            }
        } else if (is(a, "--volume-size")) {
            const auto *v = value(i, operands.volume_size.has_value(), "--volume-size");
            if (v == nullptr) {
                return std::nullopt;
            }
            operands.volume_size = parse_size(*v);
            if (!operands.volume_size ||
                *operands.volume_size < seedarc::experimental::min_volume_bytes) {
                error = "--volume-size takes a number of bytes, or one with K, M, G or T, of at "
                        "least 64K";
                return std::nullopt;
            }
        } else if (is(a, "--recovery")) {
            if (operands.recovery) {
                error = "--recovery is given twice";
                return std::nullopt;
            }
            // Its value may be left out; what cannot be one is the next argument.
            operands.recovery =
                seedarc::experimental::Recovery{seedarc::experimental::Recovery::Kind::percent, 5};
            if (i + 1 < arguments.size()) {
                const auto &next = arguments[i + 1];
                const auto digits = next.find_first_not_of(
                    Argument{'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'});
                if (const auto given = parse_recovery(next)) {
                    operands.recovery = given;
                    ++i;
                } else if (!next.empty() && (digits == Argument::npos ||
                                             (digits + 1 == next.size() &&
                                              (next.back() == '%' || next.back() == 'v')))) {
                    error = "--recovery takes 1% to 100%, 1v to 100v (that many lost volumes) or "
                            "off";
                    return std::nullopt;
                }
            }
        } else if (is(a, "--note")) {
            const auto *v = value(i, operands.note.has_value(), "--note");
            if (v == nullptr) {
                return std::nullopt;
            }
            try {
                const auto text = fs::path{*v}.u8string();
                operands.note.emplace(reinterpret_cast<const char *>(text.data()), text.size());
            } catch (const std::system_error &) { // Windows: an unpaired surrogate
                error = "the note is not valid Unicode";
                return std::nullopt;
            }
            if (operands.note->empty()) {
                error = "--note requires a text; leave it out for no note";
                return std::nullopt;
            }
        } else if (is(a, "--added-time")) {
            const auto *v = value(i, operands.added_time.has_value() || operands.added_time_off,
                                  "--added-time");
            if (v == nullptr) {
                return std::nullopt;
            }
            if (is(*v, "off")) {
                operands.added_time_off = true;
            } else {
                operands.added_time = parse_utc(*v);
                if (!operands.added_time) {
                    error = "--added-time takes now or a UTC time such as 2026-01-02T03:04:05Z "
                            "(or off for snapshot and remove --log)";
                    return std::nullopt;
                }
                operands.added_time_now = is(*v, "now");
            }
        } else if (is(a, "--log")) {
            if (operands.log) {
                error = "--log given twice";
                return std::nullopt;
            }
            operands.log = true;
        } else if (is(a, "--only-log")) {
            if (operands.only_log) {
                error = "--only-log given twice";
                return std::nullopt;
            }
            operands.only_log = true;
        } else if (is(a, "--allow-empty")) {
            if (operands.allow_empty) {
                error = "--allow-empty given twice";
                return std::nullopt;
            }
            operands.allow_empty = true;
        } else if (is(a, "--check-content")) {
            if (operands.check_content) {
                error = "--check-content given twice";
                return std::nullopt;
            }
            operands.check_content = true;
        } else if (is(a, "--trust-times")) {
            if (operands.trust_times) {
                error = "--trust-times given twice";
                return std::nullopt;
            }
            operands.trust_times = true;
        } else if (is(a, "--allow-mass-delete")) {
            if (operands.allow_mass_delete) {
                error = "--allow-mass-delete given twice";
                return std::nullopt;
            }
            operands.allow_mass_delete = true;
        } else if (is(a, "--keep-latest")) {
            if (operands.keep_latest) {
                error = "--keep-latest given twice";
                return std::nullopt;
            }
            operands.keep_latest = true;
        } else if (is(a, "--keep-last")) {
            const auto *v = value(i, operands.keep_last.has_value(), "--keep-last");
            if (v == nullptr) {
                return std::nullopt;
            }
            const auto n = parse_unsigned(*v);
            if (!n || *n == 0 || *n > std::numeric_limits<std::uint32_t>::max()) {
                error = "--keep-last requires a positive snapshot count";
                return std::nullopt;
            }
            operands.keep_last = static_cast<std::uint32_t>(*n);
        } else if (is(a, "--drop-history")) {
            if (operands.drop_history) {
                error = "--drop-history given twice";
                return std::nullopt;
            }
            operands.drop_history = true;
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
        } else if (is(a, "--at")) {
            const auto *v = value(i, operands.at.has_value(), "--at");
            if (v == nullptr) {
                return std::nullopt;
            }
            const auto n = parse_unsigned(*v);
            if (!n || *n > std::numeric_limits<std::uint32_t>::max()) {
                error = "--at requires a snapshot number (0 or more)";
                return std::nullopt;
            }
            operands.at = static_cast<std::uint32_t>(*n);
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
