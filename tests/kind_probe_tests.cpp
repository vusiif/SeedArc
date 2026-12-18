// SPDX-License-Identifier: GPL-3.0-or-later
// The KindProbe matcher (core/kind) against the pinned seedarc-r2 bundle: every vector of
// third_party/kindprobe/seedarc/vectors.jsonl must give exactly its expected result; plus the
// strict JSON reader, ruleset refusals, input checks and the read budget.
//
// Usage: seedarc_kind_probe_tests <rules.json> <vectors.jsonl>
#include "seedarc/kind_probe.hpp"

#include "kind/json_reader.hpp"

#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {
namespace kind = seedarc::experimental::kind;
namespace json = seedarc::json;
using seedarc::ErrorCode;

int failures = 0;

void check(bool condition, const std::string &description) {
    if (!condition) {
        std::cerr << "FAIL: " << description << '\n';
        ++failures;
    }
}

std::string read_file(const char *path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        std::cerr << "cannot open " << path << '\n';
        std::exit(2);
    }
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

std::vector<std::byte> from_hex(const std::string &hex) {
    std::vector<std::byte> out;
    out.reserve(hex.size() / 2);
    const auto nib = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<std::byte>(nib(hex[i]) * 16 + nib(hex[i + 1])));
    }
    return out;
}

std::string describe(const kind::Result &r) {
    std::ostringstream s;
    s << "format=" << r.format.value_or("null") << " container=" << r.container.value_or("null")
      << " payload=" << kind::payload_name(r.payload) << " limited=" << r.limited << " facts={";
    for (const auto &f : r.facts) {
        s << f.name << ':';
        if (std::holds_alternative<std::monostate>(f.value)) {
            s << "null";
        } else if (const auto *n = std::get_if<std::uint64_t>(&f.value)) {
            s << *n;
        } else {
            s << '"' << std::get<std::string>(f.value) << '"';
        }
        s << ' ';
    }
    s << '}';
    return s.str();
}

std::optional<kind::Payload> payload_of(const std::string &name) {
    for (auto p : {kind::Payload::compressed, kind::Payload::none, kind::Payload::mixed,
                   kind::Payload::unknown}) {
        if (kind::payload_name(p) == name) {
            return p;
        }
    }
    return std::nullopt;
}

std::optional<std::string> optional_string(const json::Value &v) {
    if (v.is(json::Value::Kind::null)) {
        return std::nullopt;
    }
    return v.string;
}

// The vector's "expect" object as a Result (facts in key order: the vectors are canonical JSON).
std::optional<kind::Result> expected_result(const json::Value &e) {
    const auto *payload = e.find("payload");
    const auto *facts = e.find("facts");
    if (e.find("format") == nullptr || e.find("container") == nullptr || payload == nullptr ||
        e.find("limited") == nullptr || facts == nullptr || !payload_of(payload->string)) {
        return std::nullopt;
    }
    kind::Result r{optional_string(*e.find("format")),
                   optional_string(*e.find("container")),
                   *payload_of(payload->string),
                   e.find("limited")->boolean,
                   {}};
    for (std::size_t i = 0; i < facts->keys.size(); ++i) {
        const auto &v = facts->items[i];
        kind::FactValue value;
        if (v.is(json::Value::Kind::integer)) {
            value = v.integer;
        } else if (v.is(json::Value::Kind::string)) {
            value = v.string;
        } else if (!v.is(json::Value::Kind::null)) {
            return std::nullopt;
        }
        r.facts.push_back({facts->keys[i], std::move(value)});
    }
    return r;
}

struct Extra {
    std::uint64_t offset;
    std::vector<std::byte> bytes;
};

// Reads served from the vector's recorded extra bytes, as the KindProbe evaluator does: a read
// succeeds only when one recorded region holds all of it. Also checks the budget is honoured.
struct RecordedReads {
    const std::vector<Extra> *extra = nullptr;
    const kind::Budget *budget = nullptr;
    int calls = 0;
    bool over_budget = false;

    bool read(std::uint64_t offset, std::span<std::byte> out) {
        ++calls;
        if (calls > static_cast<int>(budget->extra_reads) + 1 ||
            out.size() > std::max(budget->extra_read_bytes, budget->zip_directory_bytes)) {
            over_budget = true;
        }
        for (const auto &e : *extra) {
            if (offset >= e.offset && offset - e.offset <= e.bytes.size() &&
                out.size() <= e.bytes.size() - (offset - e.offset)) {
                std::copy_n(e.bytes.begin() + static_cast<std::ptrdiff_t>(offset - e.offset),
                            out.size(), out.begin());
                return true;
            }
        }
        return false;
    }
};

void test_vectors(const kind::Ruleset &rules, const std::string &text) {
    std::istringstream lines{text};
    std::string line;
    std::size_t count = 0;
    std::size_t passed = 0;
    std::string previous_name;
    std::map<std::string, int> per_format;
    while (std::getline(lines, line)) {
        if (line.empty()) {
            continue;
        }
        ++count;
        auto v = json::parse(line);
        if (!v || v->find("name") == nullptr || v->find("expect") == nullptr ||
            v->find("head_hex") == nullptr || v->find("tail_hex") == nullptr ||
            v->find("size") == nullptr || v->find("extra") == nullptr) {
            check(false, "vector line " + std::to_string(count) + " parses");
            continue;
        }
        const auto &name = v->find("name")->string;
        check(previous_name < name, "vectors are sorted by name without repeats: " + name);
        previous_name = name;
        const auto head = from_hex(v->find("head_hex")->string);
        const auto tail = from_hex(v->find("tail_hex")->string);
        std::vector<Extra> extra;
        for (const auto &e : v->find("extra")->items) {
            extra.push_back({e.find("offset")->integer, from_hex(e.find("hex")->string)});
        }
        const auto expect = expected_result(*v->find("expect"));
        if (!expect) {
            check(false, name + ": expect object understood");
            continue;
        }
        RecordedReads reads{&extra, &rules.budget()};
        kind::Input input{
            head, tail, v->find("size")->integer,
            [&reads](std::uint64_t o, std::span<std::byte> out) { return reads.read(o, out); }};
        const auto got = rules.probe(input);
        if (!got) {
            check(false, name + ": probe failed: " + got.error().message);
            continue;
        }
        check(!reads.over_budget, name + ": reads stay within the budget");
        if (*got == *expect) {
            ++passed;
            ++per_format[expect->format.value_or("(none)")];
        } else {
            check(false,
                  name + ":\n  expected " + describe(*expect) + "\n  got      " + describe(*got));
        }
        // Deterministic: the same input gives the same result again.
        RecordedReads again{&extra, &rules.budget()};
        kind::Input input2{
            head, tail, v->find("size")->integer,
            [&again](std::uint64_t o, std::span<std::byte> out) { return again.read(o, out); }};
        const auto second = rules.probe(input2);
        check(second && *second == *got, name + ": a second probe gives the same result");
    }
    std::cout << "vectors: " << passed << " / " << count << " match, " << per_format.size()
              << " distinct expected formats\n";
    check(count == 1386,
          "the seedarc-r2 bundle has 1386 vectors (got " + std::to_string(count) + ")");
    check(passed == count, "every vector matches");
}

void test_builtin(const kind::Ruleset &from_file) {
    const auto &builtin = kind::builtin_ruleset();
    check(builtin.has_value(), "the built-in ruleset parses");
    if (!builtin) {
        std::cerr << builtin.error().message << '\n';
        return;
    }
    check(builtin->ruleset_id() == kind::builtin_ruleset_id, "built-in ruleset_id");
    check(builtin->ruleset_id() == from_file.ruleset_id(), "built-in equals the file's ruleset_id");
    check(builtin->rule_count() == 624 && builtin->format_count() == 563, "624 rules, 563 formats");
    const auto &b = builtin->budget();
    check(b.head == 65536 && b.tail == 65536 && b.extra_reads == 2 && b.extra_read_bytes == 4096 &&
              b.zip_directory_bytes == 1048576,
          "budget of seedarc-r2");
}

std::span<const std::byte> as_bytes(const std::string &s) {
    return std::as_bytes(std::span{s.data(), s.size()});
}

void test_input_checks(const kind::Ruleset &rules) {
    const std::string png = std::string{"\x89PNG\r\n\x1a\n", 8} + std::string(24, '\0');
    const auto ok = rules.probe({as_bytes(png), as_bytes(png), png.size(), {}});
    check(ok && ok->format == "png" && ok->payload == kind::Payload::compressed,
          "a PNG header is png");
    const auto short_head = rules.probe({as_bytes(png).first(4), as_bytes(png), png.size(), {}});
    check(!short_head && short_head.error().code == ErrorCode::invalid_argument,
          "a head shorter than min(size, H) is refused");
    const auto short_tail = rules.probe({as_bytes(png), as_bytes(png).first(3), png.size(), {}});
    check(!short_tail && short_tail.error().code == ErrorCode::invalid_argument,
          "a tail shorter than min(size, T) is refused");
    const auto empty = rules.probe({{}, {}, 0, {}});
    check(empty && !empty->format && empty->payload == kind::Payload::unknown && !empty->limited,
          "an empty file is not recognised");
}

// A large file whose PE overlay starts beyond head and tail: with no reader the check is limited.
void test_no_reader(const kind::Ruleset &rules) {
    std::vector<std::byte> head(65536);
    const auto put32 = [&](std::size_t at, std::uint32_t v) {
        for (int k = 0; k < 4; ++k) {
            head[at + static_cast<std::size_t>(k)] = static_cast<std::byte>((v >> (8 * k)) & 0xFF);
        }
    };
    head[0] = std::byte{'M'};
    head[1] = std::byte{'Z'};
    put32(0x3C, 0x80);
    head[0x80] = std::byte{'P'};
    head[0x81] = std::byte{'E'};
    head[0x86] = std::byte{1}; // one section
    put32(0x98 + 16, 0x11000); // SizeOfRawData: section table at 0x98 (no optional header)
    put32(0x98 + 20, 0x200);   // PointerToRawData: ends at 0x11200, past head
    const std::uint64_t size = 0x40000;
    std::vector<std::byte> tail(65536);
    const auto r = rules.probe({head, tail, size, {}});
    check(r && r->format == "pe" && r->payload == kind::Payload::mixed && r->limited,
          "a PE overlay outside head and tail without a reader is mixed and limited");
    if (r) {
        check(r->facts.size() == 3 && std::holds_alternative<std::monostate>(r->facts[0].value),
              "its overlay_format is null");
    }
}

void test_json_reader() {
    const auto refused = [](std::string_view text) { return !json::parse(text).has_value(); };
    check(json::parse("18446744073709551615").value().integer == UINT64_MAX, "UINT64_MAX parses");
    check(refused("18446744073709551616"), "integer overflow refused");
    check(refused("-1"), "negative refused");
    check(refused("1.5") && refused("1e3"), "fraction and exponent refused");
    check(refused("01"), "leading zero refused");
    check(refused("\"\xC3\xA9\"") && refused("\"\\u00e9\""), "non-ASCII refused");
    check(json::parse("\"\\u0041\\n\"").value().string == "A\n", "ASCII escapes decode");
    check(refused("{\"a\":1,\"a\":2}"), "duplicate member refused");
    check(refused("[1] x") && refused("[1,]") && refused("{\"a\" 1}") && refused("\"abc"),
          "syntax errors refused");
    check(refused(std::string(40, '[') + std::string(40, ']')), "nesting beyond the depth refused");
    check(!refused(std::string(10, '[') + std::string(10, ']')), "modest nesting accepted");
    check(refused("\"a\tb\""), "raw control character in a string refused");
}

// Smallest valid ruleset text, with one replacement applied (to make it invalid).
std::string tiny_ruleset(std::string_view from = {}, std::string_view to = {}) {
    std::string s =
        R"({"budget":{"extra_read_bytes":4096,"extra_reads":2,"head":65536,"tail":65536,"zip_directory_bytes":1048576},)"
        R"("checks":[{"name":"binary_not_ascii","version":2}],)"
        R"("formats":[{"container":null,"id":"abc","payload":"none","payload_from":null},)"
        R"({"container":null,"id":"xyz","payload":"compressed","payload_from":null}],)"
        R"("rules":[{"check":null,"format":"abc","id":"abc-1","match":[{"at":"head","hex":"616263","mask":null,"offset":0}],"order":0},)"
        R"({"check":"binary_not_ascii","format":"xyz","id":"xyz-1","match":[{"at":"tail","hex":"ff","mask":"f0","offset":1},{"at":"head","hex":"00","mask":"00","offset":3}],"order":5}],)"
        R"("ruleset_id":"sha256:0000000000000000000000000000000000000000000000000000000000000000",)"
        R"("schema":"kindprobe-seedarc-rules/1","source":{}})";
    if (!from.empty()) {
        const auto at = s.find(from);
        if (at == std::string::npos) {
            std::cerr << "test bug: '" << from << "' not in the tiny ruleset\n";
            std::exit(2);
        }
        s.replace(at, from.size(), to);
    }
    return s;
}

void test_ruleset_refusals() {
    const auto tiny = kind::Ruleset::parse(tiny_ruleset());
    check(tiny.has_value(), "the tiny ruleset parses");
    if (tiny) {
        const std::string abc = "abc";
        const auto r = tiny->probe({as_bytes(abc), as_bytes(abc), 3, {}});
        check(r && r->format == "abc", "tiny ruleset: head rule matches");
        // xyz: tail byte (mask f0) at 1 from the end, binary byte present, length >= 4.
        const std::string bin = std::string{"\x01zzz", 4} + "\xf7";
        const auto x = tiny->probe({as_bytes(bin), as_bytes(bin), bin.size(), {}});
        check(x && x->format == "xyz", "tiny ruleset: masked tail clause and binary_not_ascii");
        const std::string text = "zzzz\xf7";
        const auto t = tiny->probe({as_bytes(text), as_bytes(text), text.size(), {}});
        check(t && t->format == "xyz", "binary_not_ascii passes on a non-ASCII byte in the window");
        const std::string ascii = "zzzzzzzzzzzzzzzzzzzz\xf7";
        const auto a = tiny->probe({as_bytes(ascii), as_bytes(ascii), ascii.size(), {}});
        check(a && !a->format, "binary_not_ascii scans only max(16, match_end) bytes");
    }
    struct Case {
        std::string_view from;
        std::string_view to;
        const char *what;
    };
    const Case cases[] = {
        {R"("version":2)", R"("version":3)", "a check at another version"},
        {"binary_not_ascii\",\"version", "binary_not_ascii_x\",\"version", "an unknown check"},
        {R"("order":5)", R"("order":0)", "a repeated order"},
        {R"("format":"xyz")", R"("format":"nope")", "an unknown format"},
        {R"("hex":"616263")", R"("hex":"61626")", "odd-length hex"},
        {R"("hex":"616263")", R"("hex":"61626G")", "non-hex digits"},
        {R"("hex":"616263")", R"("hex":"61626C")", "upper-case hex"},
        {R"("mask":"f0")", R"("mask":"f0f0")", "a mask of another length"},
        {R"("at":"tail")", R"("at":"middle")", "an unknown clause position"},
        {"kindprobe-seedarc-rules/1", "kindprobe-seedarc-rules/2", "another schema"},
        {"sha256:0000", "sha256:000", "a short ruleset_id"},
        {R"("payload":"none")", R"("payload":"dynamic")", "an unknown payload"},
        {R"("payload_from":null},{)", R"("payload_from":"binary_not_ascii"},{)",
         "payload_from naming a recognition check"},
        {R"("id":"xyz-1")", R"("id":"abc-1")", "a repeated rule id"},
        {R"("head":65536)", R"("head":0)", "a zero head budget"},
        {R"("extra_reads":2)", R"("extra_reads":2,"more":1)", "an extra budget member"},
        {R"("source":{})", R"("source":{},"x":1)", "an extra top-level member"},
        {R"({"container":null,"id":"xyz")", R"({"container":null,"id":"aaa")",
         "formats out of order"},
        {R"("match":[{"at":"head","hex":"616263","mask":null,"offset":0}])", R"("match":[])",
         "a rule with neither clauses nor a check"},
        {R"([{"at":"tail","hex":"ff","mask":"f0","offset":1},{"at":"head","hex":"00","mask":"00","offset":3}])",
         R"([{"at":"tail","hex":"ff","mask":"f0","offset":1}])",
         "binary_not_ascii without a head clause"},
    };
    for (const auto &c : cases) {
        const auto r = kind::Ruleset::parse(tiny_ruleset(c.from, c.to));
        check(!r && r.error().code == ErrorCode::invalid_argument,
              std::string{"refused: "} + c.what);
    }
    const auto malformed = kind::Ruleset::parse("{");
    check(!malformed && malformed.error().code == ErrorCode::invalid_argument,
          "refused: malformed JSON");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "usage: seedarc_kind_probe_tests <rules.json> <vectors.jsonl>\n";
        return 2;
    }
    test_json_reader();
    test_ruleset_refusals();
    const auto rules = kind::Ruleset::parse(read_file(argv[1]));
    check(rules.has_value(), "rules.json parses");
    if (!rules) {
        std::cerr << rules.error().message << '\n';
        return 1;
    }
    test_builtin(*rules);
    test_input_checks(*rules);
    test_no_reader(*rules);
    test_vectors(*rules, read_file(argv[2]));
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "kind probe: all checks passed\n";
    return 0;
}
