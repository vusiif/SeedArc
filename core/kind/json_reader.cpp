// SPDX-License-Identifier: GPL-3.0-or-later
#include "kind/json_reader.hpp"

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace seedarc::json {
namespace {

Error invalid(std::string_view what, std::size_t at) {
    return {ErrorCode::invalid_argument,
            "json: " + std::string{what} + " at byte " + std::to_string(at)};
}

class Reader {
  public:
    static constexpr std::size_t max_bytes = std::size_t{32} << 20;
    static constexpr std::size_t max_values = 2'000'000;

    Reader(std::string_view text, std::size_t max_depth) : text_{text}, max_depth_{max_depth} {}

    std::expected<Value, Error> document() {
        if (text_.size() > max_bytes) {
            return std::unexpected(invalid("document too large", 0));
        }
        skip_space();
        auto value = parse_value(0);
        if (!value) {
            return value;
        }
        skip_space();
        if (pos_ != text_.size()) {
            return std::unexpected(invalid("trailing data", pos_));
        }
        return value;
    }

  private:
    std::string_view text_;
    std::size_t max_depth_;
    std::size_t pos_ = 0;
    std::size_t values_ = 0;

    [[nodiscard]] bool at_end() const noexcept { return pos_ >= text_.size(); }
    [[nodiscard]] char peek() const noexcept { return text_[pos_]; }

    void skip_space() noexcept {
        while (!at_end()) {
            const char c = peek();
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                return;
            }
            ++pos_;
        }
    }

    bool consume_literal(std::string_view word) noexcept {
        if (text_.substr(pos_, word.size()) != word) {
            return false;
        }
        pos_ += word.size();
        return true;
    }

    std::expected<Value, Error> parse_value(std::size_t depth) {
        if (++values_ > max_values) {
            return std::unexpected(invalid("too many values", pos_));
        }
        if (at_end()) {
            return std::unexpected(invalid("unexpected end", pos_));
        }
        Value v;
        const char c = peek();
        if (c == '{' || c == '[') {
            if (depth >= max_depth_) {
                return std::unexpected(invalid("nesting too deep", pos_));
            }
            return c == '{' ? parse_object(depth + 1) : parse_array(depth + 1);
        }
        if (c == '"') {
            auto s = parse_string();
            if (!s) {
                return std::unexpected(std::move(s.error()));
            }
            v.kind = Value::Kind::string;
            v.string = std::move(*s);
            return v;
        }
        if (c >= '0' && c <= '9') {
            return parse_integer();
        }
        if (consume_literal("null")) {
            return v;
        }
        if (consume_literal("true")) {
            v.kind = Value::Kind::boolean;
            v.boolean = true;
            return v;
        }
        if (consume_literal("false")) {
            v.kind = Value::Kind::boolean;
            return v;
        }
        if (c == '-') {
            return std::unexpected(invalid("negative numbers are not accepted", pos_));
        }
        return std::unexpected(invalid("unexpected character", pos_));
    }

    std::expected<Value, Error> parse_integer() {
        const std::size_t start = pos_;
        std::uint64_t n = 0;
        while (!at_end() && peek() >= '0' && peek() <= '9') {
            const auto digit = static_cast<std::uint64_t>(peek() - '0');
            if (n > (UINT64_MAX - digit) / 10) {
                return std::unexpected(invalid("integer above UINT64_MAX", start));
            }
            n = n * 10 + digit;
            ++pos_;
        }
        if (pos_ - start > 1 && text_[start] == '0') {
            return std::unexpected(invalid("leading zero", start));
        }
        if (!at_end() && (peek() == '.' || peek() == 'e' || peek() == 'E')) {
            return std::unexpected(invalid("only integers are accepted", pos_));
        }
        Value v;
        v.kind = Value::Kind::integer;
        v.integer = n;
        return v;
    }

    static int hex_digit(char c) noexcept {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    }

    std::expected<std::string, Error> parse_string() {
        ++pos_; // opening quote
        std::string out;
        while (true) {
            if (at_end()) {
                return std::unexpected(invalid("unterminated string", pos_));
            }
            const auto c = static_cast<unsigned char>(peek());
            if (c == '"') {
                ++pos_;
                return out;
            }
            if (c >= 0x80) {
                return std::unexpected(invalid("non-ASCII byte", pos_));
            }
            if (c < 0x20) {
                return std::unexpected(invalid("control character in string", pos_));
            }
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                ++pos_;
                continue;
            }
            ++pos_;
            if (at_end()) {
                return std::unexpected(invalid("unterminated escape", pos_));
            }
            const char e = peek();
            ++pos_;
            switch (e) {
            case '"':
                out.push_back('"');
                break;
            case '\\':
                out.push_back('\\');
                break;
            case '/':
                out.push_back('/');
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                if (text_.size() - pos_ < 4) {
                    return std::unexpected(invalid("short \\u escape", pos_));
                }
                unsigned code = 0;
                for (int i = 0; i < 4; ++i) {
                    const int d = hex_digit(text_[pos_ + static_cast<std::size_t>(i)]);
                    if (d < 0) {
                        return std::unexpected(invalid("bad \\u escape", pos_));
                    }
                    code = code * 16 + static_cast<unsigned>(d);
                }
                if (code >= 0x80) {
                    return std::unexpected(invalid("\\u escape beyond ASCII", pos_));
                }
                out.push_back(static_cast<char>(code));
                pos_ += 4;
                break;
            }
            default:
                return std::unexpected(invalid("unknown escape", pos_ - 1));
            }
        }
    }

    std::expected<Value, Error> parse_array(std::size_t depth) {
        ++pos_; // '['
        Value v;
        v.kind = Value::Kind::array;
        skip_space();
        if (!at_end() && peek() == ']') {
            ++pos_;
            return v;
        }
        while (true) {
            skip_space();
            auto item = parse_value(depth);
            if (!item) {
                return item;
            }
            v.items.push_back(std::move(*item));
            skip_space();
            if (at_end()) {
                return std::unexpected(invalid("unterminated array", pos_));
            }
            if (peek() == ',') {
                ++pos_;
                continue;
            }
            if (peek() == ']') {
                ++pos_;
                return v;
            }
            return std::unexpected(invalid("expected ',' or ']'", pos_));
        }
    }

    std::expected<Value, Error> parse_object(std::size_t depth) {
        ++pos_; // '{'
        Value v;
        v.kind = Value::Kind::object;
        skip_space();
        if (!at_end() && peek() == '}') {
            ++pos_;
            return v;
        }
        std::unordered_set<std::string> seen;
        while (true) {
            skip_space();
            if (at_end() || peek() != '"') {
                return std::unexpected(invalid("expected a member name", pos_));
            }
            const std::size_t key_at = pos_;
            auto key = parse_string();
            if (!key) {
                return std::unexpected(std::move(key.error()));
            }
            const bool duplicate = v.keys.size() < 16
                                       ? std::ranges::find(v.keys, *key) != v.keys.end()
                                       : seen.contains(*key);
            if (duplicate) {
                return std::unexpected(invalid("duplicate member name", key_at));
            }
            if (v.keys.size() == 16) {
                seen.insert(v.keys.begin(), v.keys.end());
            }
            if (v.keys.size() >= 16) {
                seen.insert(*key);
            }
            skip_space();
            if (at_end() || peek() != ':') {
                return std::unexpected(invalid("expected ':'", pos_));
            }
            ++pos_;
            skip_space();
            auto item = parse_value(depth);
            if (!item) {
                return item;
            }
            v.keys.push_back(std::move(*key));
            v.items.push_back(std::move(*item));
            skip_space();
            if (at_end()) {
                return std::unexpected(invalid("unterminated object", pos_));
            }
            if (peek() == ',') {
                ++pos_;
                continue;
            }
            if (peek() == '}') {
                ++pos_;
                return v;
            }
            return std::unexpected(invalid("expected ',' or '}'", pos_));
        }
    }
};

} // namespace

const Value *Value::find(std::string_view key) const noexcept {
    if (kind != Kind::object) {
        return nullptr;
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i] == key) {
            return &items[i];
        }
    }
    return nullptr;
}

std::expected<Value, Error> parse(std::string_view text, std::size_t max_depth) {
    return Reader{text, max_depth}.document();
}

} // namespace seedarc::json
