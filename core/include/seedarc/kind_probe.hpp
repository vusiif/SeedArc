// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// File facts from the pinned KindProbe ruleset (third_party/kindprobe, seedarc-r2): the format of
// a file, whether its payload is already compressed, and a few container facts, decided only from
// the file's first and last bytes, its size and at most a few bounded extra reads. A read-only
// matcher: nothing in packing uses it yet. The rules and checks are KindProbe's contract
// (third_party/kindprobe/seedarc/CHECKS.md); this is an independent C++23 implementation of it,
// tested against the bundle's vectors.

#include "seedarc/error.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace seedarc::experimental::kind {

enum class Payload { compressed, none, mixed, unknown };
[[nodiscard]] std::string_view payload_name(Payload payload) noexcept;

// A container fact: an unsigned integer, a format name, or null (a value the check could not
// establish).
using FactValue = std::variant<std::monostate, std::uint64_t, std::string>;
struct Fact {
    std::string name;
    FactValue value;
    friend bool operator==(const Fact &, const Fact &) = default;
};

struct Result {
    std::optional<std::string> format;    // null: not recognised
    std::optional<std::string> container; // from the ruleset's format table
    Payload payload = Payload::unknown;
    bool limited = false;    // a container check ran out of budget or met inconsistent data
    std::vector<Fact> facts; // sorted by name
    friend bool operator==(const Result &, const Result &) = default;
};

// The ruleset's "budget" object (CHECKS.md 1.1).
struct Budget {
    std::uint64_t head = 0;
    std::uint64_t tail = 0;
    std::uint64_t extra_reads = 0;
    std::uint64_t extra_read_bytes = 0;
    std::uint64_t zip_directory_bytes = 0;
};

// Reads exactly `out.size()` bytes at file offset `offset` into `out`; false when it cannot. The
// matcher calls it only within the budget: at most `extra_reads` reads of at most
// `extra_read_bytes`, plus one ZIP central directory read of at most `zip_directory_bytes`.
using ReadAt = std::function<bool(std::uint64_t offset, std::span<std::byte> out)>;

// What a probe sees of one file. `head` must be its first min(size, budget.head) bytes and `tail`
// its last min(size, budget.tail) bytes (they overlap for short files). Without `read_at` every
// read beyond head and tail fails, which the checks report as limited.
struct Input {
    std::span<const std::byte> head;
    std::span<const std::byte> tail;
    std::uint64_t size = 0;
    ReadAt read_at;
};

class Ruleset {
  public:
    // Parses and validates a rules.json of schema "kindprobe-seedarc-rules/1". Refused
    // (invalid_argument): malformed JSON, a structure or value outside the schema, rules out of
    // order, unknown formats, and any check that is not one of the 20 this matcher implements at
    // exactly the version it implements (an algorithm change in KindProbe raises the version, so
    // it is never applied silently).
    [[nodiscard]] static std::expected<Ruleset, Error> parse(std::string_view json);

    [[nodiscard]] const Budget &budget() const noexcept;
    [[nodiscard]] std::string_view ruleset_id() const noexcept; // "sha256:…", as declared
    [[nodiscard]] std::size_t rule_count() const noexcept;
    [[nodiscard]] std::size_t format_count() const noexcept;

    // Decides one file. Deterministic: depends only on the bytes the input gives. Fails
    // (invalid_argument) only when head or tail do not have the lengths `size` and the budget
    // require.
    [[nodiscard]] std::expected<Result, Error> probe(const Input &input) const;

    Ruleset(Ruleset &&) noexcept;
    Ruleset &operator=(Ruleset &&) noexcept;
    ~Ruleset();

    struct Data;

  private:
    explicit Ruleset(std::unique_ptr<const Data> data) noexcept;
    std::unique_ptr<const Data> data_;
};

// The ruleset built into libseedarc: third_party/kindprobe/seedarc/rules.json of the pinned
// seedarc-r2 bundle (its SHA256 is checked when CMake configures). Parsed once, on first use.
[[nodiscard]] const std::expected<Ruleset, Error> &builtin_ruleset();
inline constexpr std::string_view builtin_ruleset_id =
    "sha256:4331dcae7434bc3c15b2adaa871f3eccb0d25f516fd868c484cd975381d0b72c";

} // namespace seedarc::experimental::kind
