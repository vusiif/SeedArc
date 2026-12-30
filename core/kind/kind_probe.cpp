// SPDX-License-Identifier: GPL-3.0-or-later
// File facts from a KindProbe seedarc ruleset: an independent implementation of
// third_party/kindprobe/seedarc/CHECKS.md (schema "kindprobe-seedarc-rules/1"). Every section
// reference below ("CHECKS 3.20") points into that document. Only integer arithmetic; every
// offset and length is checked before it is used.
#include "seedarc/kind_probe.hpp"

#include "kind/json_reader.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace seedarc::experimental::kind {
namespace {

using Bytes = std::span<const std::byte>;

constexpr std::string_view schema_name = "kindprobe-seedarc-rules/1";
constexpr std::uint64_t max_entries = 10000; // CHECKS 1.1, fixed (not in the budget object)

// Caps on what a ruleset may declare, so a hostile rules.json cannot make the matcher allocate
// or loop without bound. The pinned bundle is far inside them.
constexpr std::uint64_t max_window_bytes = 16U << 20; // head / tail
constexpr std::uint64_t max_extra_reads = 16;
constexpr std::uint64_t max_extra_read_bytes = 1U << 20;
constexpr std::uint64_t max_zip_directory_bytes = 64U << 20;
constexpr std::size_t max_rules = 100000;
constexpr std::size_t max_clauses = 64;
constexpr std::size_t max_pattern_bytes = 4096;
constexpr std::uint64_t max_clause_offset = std::uint64_t{1} << 40;

enum class Check : std::uint8_t {
    binary_not_ascii,
    cfb_cab_streams,
    der_nonzero_len,
    ebml_doctype_webm,
    ico_header,
    isobmff_ftyp_brand,
    java_class_version,
    mp3_frame_sync,
    onnx_protobuf,
    pdf_header_scan,
    pe_overlay,
    pfx_asn1,
    safetensors_header,
    sfnt_table_count,
    tar_header_checksum,
    tar_ova_ovf,
    text_utf8,
    tiff_ifd_offset,
    tiff_raw_subtype,
    zip_central_directory,
};

struct CheckSpec {
    std::string_view name;
    std::uint64_t version;
    Check id;
    bool container_fact; // CHECKS 1.4
};

// The closed registry (CHECKS 2), with the exact versions this file implements.
constexpr std::array<CheckSpec, 20> check_specs{{
    {"binary_not_ascii", 2, Check::binary_not_ascii, false},
    {"cfb_cab_streams", 1, Check::cfb_cab_streams, true},
    {"der_nonzero_len", 1, Check::der_nonzero_len, false},
    {"ebml_doctype_webm", 1, Check::ebml_doctype_webm, false},
    {"ico_header", 1, Check::ico_header, false},
    {"isobmff_ftyp_brand", 1, Check::isobmff_ftyp_brand, false},
    {"java_class_version", 1, Check::java_class_version, false},
    {"mp3_frame_sync", 1, Check::mp3_frame_sync, false},
    {"onnx_protobuf", 1, Check::onnx_protobuf, false},
    {"pdf_header_scan", 1, Check::pdf_header_scan, false},
    {"pe_overlay", 1, Check::pe_overlay, true},
    {"pfx_asn1", 1, Check::pfx_asn1, false},
    {"safetensors_header", 1, Check::safetensors_header, false},
    {"sfnt_table_count", 1, Check::sfnt_table_count, false},
    {"tar_header_checksum", 1, Check::tar_header_checksum, false},
    {"tar_ova_ovf", 1, Check::tar_ova_ovf, false},
    {"text_utf8", 2, Check::text_utf8, false},
    {"tiff_ifd_offset", 1, Check::tiff_ifd_offset, false},
    {"tiff_raw_subtype", 1, Check::tiff_raw_subtype, false},
    {"zip_central_directory", 1, Check::zip_central_directory, true},
}};

const CheckSpec *find_check(std::string_view name) noexcept {
    for (const auto &spec : check_specs) {
        if (spec.name == name) {
            return &spec;
        }
    }
    return nullptr;
}

const CheckSpec &spec_of(Check id) noexcept { return check_specs[static_cast<std::size_t>(id)]; }

Error refuse(std::string what) {
    return {ErrorCode::invalid_argument, "kindprobe ruleset: " + std::move(what)};
}

} // namespace

struct Ruleset::Data {
    struct Format {
        std::string id;
        std::optional<std::string> container;
        Payload payload = Payload::unknown;
        std::optional<Check> payload_from;
    };
    struct Clause {
        bool at_head = true;
        std::uint64_t offset = 0;
        std::vector<std::byte> pattern;
        std::vector<std::byte> mask;
    };
    struct Rule {
        std::uint64_t order = 0;
        std::string id;
        std::size_t format = 0; // index into formats
        std::vector<Clause> clauses;
        std::optional<Check> check;
        std::uint64_t match_end = 0; // CHECKS 3.1: max end of the head clauses
        bool head_only = true;
    };
    Budget budget;
    std::string ruleset_id;
    std::vector<Format> formats;
    std::vector<Rule> rules;
};

namespace {

using Data = Ruleset::Data;
using json::Value;

// ---- byte helpers (CHECKS 1.2) -----------------------------------------------------------------
std::uint8_t at(Bytes b, std::size_t i) noexcept { return std::to_integer<std::uint8_t>(b[i]); }
std::uint16_t u16_le(Bytes b, std::size_t i) noexcept {
    return static_cast<std::uint16_t>(at(b, i) | (at(b, i + 1) << 8));
}
std::uint16_t u16_be(Bytes b, std::size_t i) noexcept {
    return static_cast<std::uint16_t>((at(b, i) << 8) | at(b, i + 1));
}
std::uint32_t u32_le(Bytes b, std::size_t i) noexcept {
    std::uint32_t v = 0;
    for (std::size_t k = 4; k-- > 0;) {
        v = (v << 8) | at(b, i + k);
    }
    return v;
}
std::uint32_t u32_be(Bytes b, std::size_t i) noexcept {
    std::uint32_t v = 0;
    for (std::size_t k = 0; k < 4; ++k) {
        v = (v << 8) | at(b, i + k);
    }
    return v;
}
std::uint64_t u64_le(Bytes b, std::size_t i) noexcept {
    std::uint64_t v = 0;
    for (std::size_t k = 8; k-- > 0;) {
        v = (v << 8) | at(b, i + k);
    }
    return v;
}
std::uint64_t u64_be(Bytes b, std::size_t i) noexcept {
    std::uint64_t v = 0;
    for (std::size_t k = 0; k < 8; ++k) {
        v = (v << 8) | at(b, i + k);
    }
    return v;
}

bool add_ok(std::uint64_t a, std::uint64_t b, std::uint64_t &out) noexcept {
    if (a > UINT64_MAX - b) {
        return false;
    }
    out = a + b;
    return true;
}
bool mul_ok(std::uint64_t a, std::uint64_t b, std::uint64_t &out) noexcept {
    if (a != 0 && b > UINT64_MAX / a) {
        return false;
    }
    out = a * b;
    return true;
}

bool equals(Bytes b, std::size_t i, std::string_view text) noexcept {
    if (i > b.size() || b.size() - i < text.size()) {
        return false;
    }
    for (std::size_t k = 0; k < text.size(); ++k) {
        if (at(b, i + k) != static_cast<unsigned char>(text[k])) {
            return false;
        }
    }
    return true;
}

bool contains(Bytes hay, std::string_view needle) noexcept {
    if (needle.size() > hay.size()) {
        return false;
    }
    for (std::size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        if (equals(hay, i, needle)) {
            return true;
        }
    }
    return false;
}

std::string_view bytes_text(const char *s, std::size_t n) noexcept { return {s, n}; }

// RFC 3629 validation with the information Rust's str::from_utf8 reports: how far the input is
// valid, and whether the first error is a sequence cut off by the end of the input.
struct Utf8Scan {
    std::size_t valid_up_to = 0;
    bool valid = false;
    bool cut_at_end = false;
};
Utf8Scan scan_utf8(Bytes s) noexcept {
    std::size_t i = 0;
    const std::size_t n = s.size();
    while (i < n) {
        const auto b0 = at(s, i);
        if (b0 < 0x80) {
            ++i;
            continue;
        }
        std::size_t width = 0;
        std::uint8_t lo = 0x80;
        std::uint8_t hi = 0xBF;
        if (b0 >= 0xC2 && b0 <= 0xDF) {
            width = 2;
        } else if (b0 >= 0xE0 && b0 <= 0xEF) {
            width = 3;
            if (b0 == 0xE0) {
                lo = 0xA0;
            } else if (b0 == 0xED) {
                hi = 0x9F;
            }
        } else if (b0 >= 0xF0 && b0 <= 0xF4) {
            width = 4;
            if (b0 == 0xF0) {
                lo = 0x90;
            } else if (b0 == 0xF4) {
                hi = 0x8F;
            }
        } else {
            return {i, false, false};
        }
        for (std::size_t k = 1; k < width; ++k) {
            if (i + k >= n) {
                return {i, false, true};
            }
            const auto bk = at(s, i + k);
            const auto low = k == 1 ? lo : std::uint8_t{0x80};
            const auto high = k == 1 ? hi : std::uint8_t{0xBF};
            if (bk < low || bk > high) {
                return {i, false, false};
            }
        }
        i += width;
    }
    return {n, true, false};
}

// Code points of valid UTF-8 (call only on input scan_utf8 accepted).
template <class F> void for_each_code_point(Bytes s, F &&f) {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto b0 = at(s, i);
        std::uint32_t cp = 0;
        std::size_t width = 1;
        if (b0 < 0x80) {
            cp = b0;
        } else if (b0 < 0xE0) {
            width = 2;
            cp = b0 & 0x1FU;
        } else if (b0 < 0xF0) {
            width = 3;
            cp = b0 & 0x0FU;
        } else {
            width = 4;
            cp = b0 & 0x07U;
        }
        for (std::size_t k = 1; k < width; ++k) {
            cp = (cp << 6) | (at(s, i + k) & 0x3FU);
        }
        f(cp);
        i += width;
    }
}

// ---- reading beyond the window (CHECKS 1.2) ---------------------------------------------------
class Env {
  public:
    Env(Bytes head, Bytes tail, std::uint64_t size, const ReadAt *read_at, const Budget &budget)
        : head{head}, tail{tail}, size{size}, read_at_{read_at}, budget_{budget} {}

    Bytes head;
    Bytes tail;
    std::uint64_t size;

    [[nodiscard]] std::uint64_t tail_start() const noexcept { return size - tail.size(); }
    [[nodiscard]] const Budget &budget() const noexcept { return budget_; }

    [[nodiscard]] bool tail_contains(std::uint64_t offset, std::uint64_t len) const noexcept {
        std::uint64_t end = 0;
        return add_ok(offset, len, end) && offset >= tail_start() && end <= size;
    }

    [[nodiscard]] std::optional<std::vector<std::byte>>
    read_from_head_or_tail(std::uint64_t offset, std::uint64_t len) const {
        std::uint64_t end = 0;
        if (!add_ok(offset, len, end) || end > size) {
            return std::nullopt;
        }
        const std::uint64_t hlen = head.size();
        const std::uint64_t ts = tail_start();
        std::vector<std::byte> out;
        if (end <= hlen) {
            const auto h =
                head.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(len));
            out.assign(h.begin(), h.end());
        } else if (offset >= ts) {
            const auto t =
                tail.subspan(static_cast<std::size_t>(offset - ts), static_cast<std::size_t>(len));
            out.assign(t.begin(), t.end());
        } else if (offset < hlen && hlen >= ts) {
            const auto h = head.subspan(static_cast<std::size_t>(offset));
            const auto t = tail.subspan(static_cast<std::size_t>(hlen - ts),
                                        static_cast<std::size_t>(end - hlen));
            out.assign(h.begin(), h.end());
            out.insert(out.end(), t.begin(), t.end());
        } else {
            return std::nullopt;
        }
        return out;
    }

    [[nodiscard]] std::optional<std::vector<std::byte>> read_extra(std::uint64_t offset,
                                                                   std::uint64_t max_len) {
        if (extra_reads_used_ >= budget_.extra_reads || max_len > budget_.extra_read_bytes) {
            return std::nullopt;
        }
        if (offset > size || (offset == size && max_len > 0)) {
            return std::nullopt;
        }
        ++extra_reads_used_;
        const std::uint64_t to_read = std::min(max_len, size - offset);
        return fetch(offset, to_read);
    }

    [[nodiscard]] std::optional<std::vector<std::byte>> read_zip_directory(std::uint64_t offset,
                                                                           std::uint64_t len) {
        if (zip_directory_used_ || len > budget_.zip_directory_bytes) {
            return std::nullopt;
        }
        std::uint64_t end = 0;
        if (!add_ok(offset, len, end) || end > size || tail_contains(offset, len)) {
            return std::nullopt;
        }
        zip_directory_used_ = true;
        return fetch(offset, len);
    }

  private:
    const ReadAt *read_at_;
    const Budget &budget_;
    std::uint64_t extra_reads_used_ = 0;
    bool zip_directory_used_ = false;

    // `len` is bounded by the budget (validated when the ruleset was parsed).
    [[nodiscard]] std::optional<std::vector<std::byte>> fetch(std::uint64_t offset,
                                                              std::uint64_t len) const {
        std::vector<std::byte> out(static_cast<std::size_t>(len));
        if (len == 0) {
            return out;
        }
        if (read_at_ == nullptr || !*read_at_ || !(*read_at_)(offset, out)) {
            return std::nullopt;
        }
        return out;
    }
};

// ---- rule matching (CHECKS 1.3) ---------------------------------------------------------------
bool clause_holds(const Data::Clause &c, Bytes head, Bytes tail) noexcept {
    const std::uint64_t n = c.pattern.size();
    std::size_t start = 0;
    Bytes window;
    if (c.at_head) {
        std::uint64_t end = 0;
        if (!add_ok(c.offset, n, end) || end > head.size()) {
            return false;
        }
        window = head;
        start = static_cast<std::size_t>(c.offset);
    } else {
        if (c.offset > tail.size() || n > c.offset) {
            return false;
        }
        window = tail;
        start = static_cast<std::size_t>(tail.size() - c.offset);
    }
    for (std::size_t i = 0; i < c.pattern.size(); ++i) {
        const auto m = std::to_integer<std::uint8_t>(c.mask[i]);
        if ((at(window, start + i) & m) != (std::to_integer<std::uint8_t>(c.pattern[i]) & m)) {
            return false;
        }
    }
    return true;
}

// ---- recognition checks (CHECKS 3.x) ----------------------------------------------------------
bool is_ascii_text_byte(std::uint8_t b) noexcept {
    return b == 0x09 || b == 0x0A || b == 0x0D || (b >= 0x20 && b <= 0x7E);
}

bool binary_not_ascii(std::uint64_t match_end, Bytes head) noexcept { // 3.1
    if (head.size() < match_end) {
        return false;
    }
    const auto scan_end = static_cast<std::size_t>(
        std::min<std::uint64_t>(head.size(), std::max<std::uint64_t>(16, match_end)));
    for (std::size_t i = 0; i < scan_end; ++i) {
        if (!is_ascii_text_byte(at(head, i))) {
            return true;
        }
    }
    return false;
}

bool der_nonzero_len(Bytes head) noexcept { // 3.3
    return head.size() >= 4 && u16_be(head, 2) > 0;
}

bool ebml_doctype_webm(Bytes head) noexcept { // 3.4
    if (head.size() < 4 || !equals(head, 0, "\x1A\x45\xDF\xA3")) {
        return false;
    }
    const std::size_t scan_limit = std::min<std::size_t>(head.size(), 512);
    if (scan_limit <= 4) {
        return false;
    }
    for (std::size_t i = 4; i + 3 <= scan_limit; ++i) {
        if (at(head, i) != 0x42 || at(head, i + 1) != 0x82) {
            continue;
        }
        const auto len_byte = at(head, i + 2);
        const std::size_t len = (len_byte & 0x80) != 0 ? (len_byte & 0x7FU) : 0;
        const std::size_t val_start = i + 3;
        if (len > 0 && val_start + len <= head.size()) {
            auto val = head.subspan(val_start, len);
            if (scan_utf8(val).valid) {
                while (!val.empty() && at(val, 0) == 0) {
                    val = val.subspan(1);
                }
                while (!val.empty() && at(val, val.size() - 1) == 0) {
                    val = val.first(val.size() - 1);
                }
                if (val.size() == 4) {
                    bool same = true;
                    for (std::size_t k = 0; k < 4; ++k) {
                        auto c = at(val, k);
                        if (c >= 'A' && c <= 'Z') {
                            c = static_cast<std::uint8_t>(c - 'A' + 'a');
                        }
                        same = same && c == static_cast<unsigned char>("webm"[k]);
                    }
                    if (same) {
                        return true;
                    }
                }
            }
        }
        return false; // only the first DocType element counts
    }
    return false;
}

bool ico_header(Bytes head) noexcept { // 3.5
    if (head.size() < 6) {
        return false;
    }
    const auto count = u16_le(head, 4);
    return count >= 1 && count <= 256;
}

bool isobmff_ftyp_brand(std::string_view format, Bytes head) noexcept { // 3.6
    if (head.size() < 8 || !equals(head, 4, "ftyp")) {
        return false;
    }
    const auto box_size = u32_be(head, 0);
    std::size_t brand_at = 0;
    if (box_size == 1) {
        if (head.size() < 20 || u64_be(head, 8) < 24) {
            return false;
        }
        brand_at = 16;
    } else {
        if (box_size < 16 || head.size() < 12) {
            return false;
        }
        brand_at = 8;
    }
    struct Brand {
        std::string_view brand;
        std::string_view format;
    };
    static constexpr std::array<Brand, 24> brands{{
        {"qt  ", "mov"},  {"M4A ", "m4a"},  {"M4B ", "m4b"},  {"3gp4", "3gp"},  {"3gp5", "3gp"},
        {"3gp6", "3gp"},  {"3gp7", "3gp"},  {"3gp8", "3gp"},  {"3gp9", "3gp"},  {"3g2a", "3g2"},
        {"3g2b", "3g2"},  {"3g2c", "3g2"},  {"crx ", "cr3"},  {"avif", "avif"}, {"avis", "avif"},
        {"heic", "heic"}, {"heix", "heic"}, {"hevc", "heic"}, {"hevx", "heic"}, {"heim", "heic"},
        {"heis", "heic"}, {"mif1", "heif"}, {"msf1", "heif"}, {"heif", "heif"},
    }};
    std::string_view mapped = "mp4";
    for (const auto &b : brands) {
        if (equals(head, brand_at, b.brand)) {
            mapped = b.format;
            break;
        }
    }
    return mapped == format;
}

bool java_class_version(Bytes head) noexcept { // 3.7
    if (head.size() < 8) {
        return false;
    }
    const auto minor = u16_be(head, 4);
    const auto major = u16_be(head, 6);
    return (minor == 0 || minor == 0xFFFF) && major >= 43 && major <= 100;
}

bool mp3_frame_sync(Bytes head) noexcept { // 3.8
    if (head.size() >= 3 && equals(head, 0, "ID3")) {
        return head.size() >= 10 && at(head, 3) < 0xFF && at(head, 6) < 0x80 &&
               at(head, 7) < 0x80 && at(head, 8) < 0x80 && at(head, 9) < 0x80;
    }
    if (head.size() < 3) {
        return false;
    }
    const auto b0 = at(head, 0);
    const auto b1 = at(head, 1);
    if (!(b0 == 0xFF && (b1 & 0xE6) == 0xE2 && (b1 & 0x18) != 0x08)) {
        return false;
    }
    const auto bitrate_idx = (at(head, 2) >> 4) & 0x0F;
    const auto sample_rate_idx = (at(head, 2) >> 2) & 0x03;
    return bitrate_idx != 0x0F && sample_rate_idx != 0x03;
}

bool onnx_protobuf(Bytes head) noexcept { // 3.9
    if (head.size() < 16 || at(head, 0) != 0x08 || at(head, 1) < 1 || at(head, 1) > 20) {
        return false;
    }
    const auto scan = head.first(std::min<std::size_t>(head.size(), 4096));
    return contains(scan, "onnx") || contains(scan, "pytorch") || contains(scan, "tf2onnx") ||
           contains(scan, "keras2onnx");
}

bool pdf_header_scan(Bytes head) noexcept { // 3.10
    const std::size_t scan_limit = std::min<std::size_t>(head.size(), 1024);
    return scan_limit >= 5 && contains(head.first(scan_limit), "%PDF-");
}

bool pfx_asn1(Bytes head) noexcept { // 3.12
    if (head.size() < 24 || !(equals(head, 0, "\x30\x82") || equals(head, 0, "\x30\x80"))) {
        return false;
    }
    const auto scan = head.first(std::min<std::size_t>(head.size(), 64));
    return contains(scan, bytes_text("\x02\x01\x03", 3)) &&
           contains(scan, bytes_text("\x06\x09\x2A\x86\x48\x86\xF7\x0D\x01\x07\x01", 11));
}

bool safetensors_header(Bytes head) noexcept { // 3.13
    if (head.size() < 20 || at(head, 8) != 0x7B) {
        return false;
    }
    const auto meta_len = u64_le(head, 0);
    if (meta_len < 2 || meta_len > 100000000) {
        return false;
    }
    const auto check_end =
        static_cast<std::size_t>(std::min<std::uint64_t>(head.size(), 8 + meta_len));
    const auto json = head.subspan(8, check_end - 8);
    return contains(json, "\"dtype\"") || contains(json, "\"__metadata__\"") ||
           contains(json, "\"shape\"");
}

bool sfnt_table_count(Bytes head) noexcept { // 3.14
    if (head.size() < 4) {
        return false;
    }
    const bool is_ttf = equals(head, 0, bytes_text("\x00\x01\x00\x00", 4));
    const bool is_otf = equals(head, 0, "OTTO");
    if (!is_ttf && !is_otf) {
        return false;
    }
    if (is_ttf && head.size() >= 19 &&
        (equals(head, 4, "Standard Jet DB") || equals(head, 4, "Standard ACE DB"))) {
        return false;
    }
    if (head.size() < 12) {
        return true;
    }
    const auto num_tables = u16_be(head, 4);
    return num_tables >= 1 && num_tables <= 200;
}

bool tar_header_checksum(Bytes head) noexcept { // 3.15
    // Steps 2-3 of CHECKS 3.15 compute the header checksum, but step 4 passes whenever step 1
    // holds: the checksum never changes the result, so it is not computed here.
    return head.size() >= 512 &&
           (equals(head, 257, bytes_text("ustar\0", 6)) || equals(head, 257, "ustar "));
}

bool tar_ova_ovf(Bytes head) noexcept { // 3.16
    if (head.size() < 262 || !equals(head, 257, "ustar")) {
        return false;
    }
    std::size_t name_end = 100;
    for (std::size_t i = 0; i < 100; ++i) {
        if (at(head, i) == 0) {
            name_end = i;
            break;
        }
    }
    return name_end >= 4 && equals(head, name_end - 4, ".ovf");
}

bool is_disallowed_control_cp(std::uint32_t cp) noexcept {
    return (cp <= 0x1F || (cp >= 0x7F && cp <= 0x9F)) && cp != 0x09 && cp != 0x0A && cp != 0x0D;
}

bool text_utf8_path_a(Bytes head) noexcept { // 3.17 Path A
    if (head.empty()) {
        return false;
    }
    Bytes raw = head;
    if (head.size() >= 3 && equals(head, 0, "\xEF\xBB\xBF")) {
        raw = head.subspan(3);
    }
    if (raw.size() < 2) {
        return false;
    }
    const auto b0 = at(raw, 0);
    if (!(b0 == 0x09 || b0 == 0x0A || b0 == 0x0D || (b0 >= 0x20 && b0 <= 0x7E) ||
          (b0 >= 0xC2 && b0 <= 0xF4))) {
        return false;
    }
    const std::size_t max_controls = raw.size() / 100;
    std::size_t control_count = 0;
    std::size_t ascii_end = raw.size();
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const auto b = at(raw, i);
        if (b >= 0x80) {
            ascii_end = i;
            break;
        }
        if (b == 0x00) {
            return false;
        }
        if ((b < 0x20 && b != 0x09 && b != 0x0A && b != 0x0D) || b == 0x7F) {
            if (++control_count > max_controls) {
                return false;
            }
        }
    }
    if (ascii_end == raw.size()) {
        return true;
    }
    for (std::size_t i = ascii_end; i < raw.size(); ++i) {
        if (at(raw, i) == 0x00) {
            return false;
        }
    }
    const auto scan = scan_utf8(raw);
    Bytes s = raw;
    if (!scan.valid) {
        if (scan.valid_up_to == 0 || !scan.cut_at_end) {
            return false;
        }
        s = raw.first(scan.valid_up_to);
    }
    if (s.size() < 2) {
        return false;
    }
    std::uint64_t total_chars = 0;
    std::uint64_t controls = 0;
    for_each_code_point(s, [&](std::uint32_t cp) {
        ++total_chars;
        if (is_disallowed_control_cp(cp)) {
            ++controls;
        }
    });
    return controls * 100 <= total_chars; // controls <= 16 Mi: no overflow
}

bool text_utf16_path_b(Bytes head) noexcept { // 3.17 Path B
    if (head.size() < 4) {
        return false;
    }
    bool is_le = false;
    if (at(head, 0) == 0xFF && at(head, 1) == 0xFE && !(at(head, 2) == 0 && at(head, 3) == 0)) {
        is_le = true;
    } else if (!(at(head, 0) == 0xFE && at(head, 1) == 0xFF)) {
        return false;
    }
    const auto payload = head.subspan(2, std::min<std::size_t>(head.size(), 4098) - 2);
    std::size_t even_len = payload.size() & ~std::size_t{1};
    if (even_len == 0) {
        return false;
    }
    const auto unit_at = [&](std::size_t i) {
        return is_le ? u16_le(payload, i) : u16_be(payload, i);
    };
    if (even_len >= 4) {
        const auto last = unit_at(even_len - 2);
        if (last >= 0xD800 && last <= 0xDBFF) {
            even_len -= 2;
        }
    }
    std::uint64_t char_count = 0;
    std::uint64_t controls = 0;
    std::size_t i = 0;
    while (i < even_len) {
        const std::uint32_t unit = unit_at(i);
        i += 2;
        std::uint32_t cp = unit;
        if (unit >= 0xD800 && unit <= 0xDBFF) {
            if (i >= even_len) {
                return false;
            }
            const std::uint32_t lo = unit_at(i);
            i += 2;
            if (lo < 0xDC00 || lo > 0xDFFF) {
                return false;
            }
            cp = 0x10000 + (((unit - 0xD800) << 10) | (lo - 0xDC00));
        } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
            return false;
        }
        if (cp == 0) {
            return false;
        }
        ++char_count;
        if (is_disallowed_control_cp(cp)) {
            ++controls;
        }
    }
    return char_count > 0 && controls * 100 <= char_count;
}

bool tiff_ifd_offset(Bytes head) noexcept { // 3.18
    if (head.size() < 8) {
        return false;
    }
    std::uint32_t ifd = 0;
    if (equals(head, 0, bytes_text("II*\0", 4))) {
        ifd = u32_le(head, 4);
    } else if (equals(head, 0, bytes_text("MM\0*", 4))) {
        ifd = u32_be(head, 4);
    } else {
        return false;
    }
    return ifd >= 8 && ifd <= 0x7FFFFFFF;
}

bool tiff_raw_subtype(std::string_view format, Bytes head) noexcept { // 3.19
    if (head.size() < 12 ||
        !(equals(head, 0, bytes_text("II*\0", 4)) || equals(head, 0, bytes_text("MM\0*", 4)))) {
        return false;
    }
    const auto scan = head.first(std::min<std::size_t>(head.size(), 4096));
    if (format == "nef") {
        return contains(scan, "NIKON CORPORATION");
    }
    if (format == "arw") {
        return contains(scan, "SONY") &&
               (contains(scan, "ILCE-") || contains(scan, "DSC-") || contains(scan, "SLT-"));
    }
    if (format == "dng") {
        return contains(scan, "Adobe") && contains(scan, "DNG");
    }
    return false;
}

bool recognition_check(Check check, std::string_view format, std::uint64_t match_end, Bytes head) {
    switch (check) {
    case Check::binary_not_ascii:
        return binary_not_ascii(match_end, head);
    case Check::der_nonzero_len:
        return der_nonzero_len(head);
    case Check::ebml_doctype_webm:
        return ebml_doctype_webm(head);
    case Check::ico_header:
        return ico_header(head);
    case Check::isobmff_ftyp_brand:
        return isobmff_ftyp_brand(format, head);
    case Check::java_class_version:
        return java_class_version(head);
    case Check::mp3_frame_sync:
        return mp3_frame_sync(head);
    case Check::onnx_protobuf:
        return onnx_protobuf(head);
    case Check::pdf_header_scan:
        return pdf_header_scan(head);
    case Check::pfx_asn1:
        return pfx_asn1(head);
    case Check::safetensors_header:
        return safetensors_header(head);
    case Check::sfnt_table_count:
        return sfnt_table_count(head);
    case Check::tar_header_checksum:
        return tar_header_checksum(head);
    case Check::tar_ova_ovf:
        return tar_ova_ovf(head);
    case Check::text_utf8:
        return text_utf8_path_a(head) || text_utf16_path_b(head);
    case Check::tiff_ifd_offset:
        return tiff_ifd_offset(head);
    case Check::tiff_raw_subtype:
        return tiff_raw_subtype(format, head);
    case Check::cfb_cab_streams:
    case Check::pe_overlay:
    case Check::zip_central_directory:
        break; // container fact checks, never called here
    }
    return false;
}

// ---- container fact checks --------------------------------------------------------------------
struct FactOutcome {
    bool limited = false;
    std::optional<Payload> payload; // used when the format's payload_from names this check
    std::vector<Fact> facts;        // sorted by name
};

FactOutcome cfb_cab_streams(Env &env) { // 3.2
    constexpr std::uint32_t max_reg_sector = 0xFFFFFFFA;
    constexpr std::uint32_t end_of_chain = 0xFFFFFFFE;
    constexpr std::uint32_t no_stream = 0xFFFFFFFF;
    const auto facts = [](std::uint64_t bytes, std::uint64_t streams, std::uint64_t unprobed) {
        return std::vector<Fact>{
            {"cab_bytes", bytes}, {"cab_streams", streams}, {"unprobed_candidates", unprobed}};
    };
    const auto refused = [&] { return FactOutcome{true, std::nullopt, facts(0, 0, 0)}; };

    const Bytes head = env.head;
    if (head.size() < 512 || !equals(head, 0, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1")) {
        return refused();
    }
    const auto major_version = u16_le(head, 26);
    if ((major_version != 3 && major_version != 4) || u16_le(head, 28) != 0xFFFE) {
        return refused();
    }
    std::uint64_t sector_size = 0;
    std::uint64_t entries_per_sector = 0;
    switch (u16_le(head, 30)) {
    case 9:
        sector_size = 512;
        entries_per_sector = 4;
        break;
    case 12:
        sector_size = 4096;
        entries_per_sector = 32;
        break;
    default:
        return refused();
    }
    const auto first_dir_sector = u32_le(head, 48);
    if (first_dir_sector > max_reg_sector) {
        return refused();
    }

    const auto sector_in_head = [&](std::uint32_t sector_id) -> std::optional<Bytes> {
        std::uint64_t start = 0;
        std::uint64_t end = 0;
        if (sector_id > max_reg_sector ||
            !mul_ok(std::uint64_t{sector_id} + 1, sector_size, start) ||
            !add_ok(start, sector_size, end) || end > head.size()) {
            return std::nullopt;
        }
        return head.subspan(static_cast<std::size_t>(start), static_cast<std::size_t>(sector_size));
    };
    const auto next_sector = [&](std::uint32_t sector_id) -> std::optional<std::uint32_t> {
        const std::uint64_t per_fat = sector_size / 4;
        const std::uint64_t fat_idx = sector_id / per_fat;
        const std::uint64_t slot_idx = sector_id % per_fat;
        std::uint32_t fat_sector = 0;
        if (fat_idx < 109) {
            fat_sector = u32_le(head, static_cast<std::size_t>(76 + fat_idx * 4));
        } else {
            const std::uint64_t per_difat = per_fat - 1;
            std::uint64_t rem = fat_idx - 109;
            std::uint32_t difat_sector = u32_le(head, 68);
            const std::uint32_t hops = std::clamp<std::uint32_t>(u32_le(head, 72), 1, 256);
            std::set<std::uint32_t> visited;
            bool resolved = false;
            for (std::uint32_t hop = 0; hop < hops; ++hop) {
                if (difat_sector > max_reg_sector || !visited.insert(difat_sector).second) {
                    return std::nullopt;
                }
                const auto difat = sector_in_head(difat_sector);
                if (!difat) {
                    return std::nullopt;
                }
                if (rem < per_difat) {
                    fat_sector = u32_le(*difat, static_cast<std::size_t>(rem * 4));
                    resolved = true;
                    break;
                }
                rem -= per_difat;
                difat_sector = u32_le(*difat, static_cast<std::size_t>(per_difat * 4));
            }
            if (!resolved) {
                return std::nullopt;
            }
        }
        const auto fat = sector_in_head(fat_sector);
        if (!fat) {
            return std::nullopt;
        }
        return u32_le(*fat, static_cast<std::size_t>(slot_idx * 4));
    };

    // Directory chain (CHECKS 3.2 step 4): entries stay views into head.
    const std::uint64_t max_dir_sectors = std::max<std::uint64_t>(
        ((max_entries + entries_per_sector - 1) / entries_per_sector) * 4, 4);
    std::set<std::uint32_t> visited_dir;
    std::vector<Bytes> dir_entries;
    std::uint32_t cur = first_dir_sector;
    bool chain_limited = false;
    for (std::uint64_t step = 0; step <= max_dir_sectors; ++step) {
        if (cur == end_of_chain) {
            break;
        }
        if (step == max_dir_sectors || cur > max_reg_sector || !visited_dir.insert(cur).second) {
            chain_limited = true;
            break;
        }
        const auto sec = sector_in_head(cur);
        if (!sec) {
            chain_limited = true;
            break;
        }
        bool hit_cap = false;
        for (std::size_t off = 0; off + 128 <= sec->size(); off += 128) {
            if (dir_entries.size() >= max_entries) {
                chain_limited = true;
                hit_cap = true;
                break;
            }
            dir_entries.push_back(sec->subspan(off, 128));
        }
        if (hit_cap) {
            break;
        }
        const auto next = next_sector(cur);
        if (!next) {
            chain_limited = true;
            break;
        }
        cur = *next;
    }
    if (dir_entries.empty() || at(dir_entries[0], 66) != 5) {
        return refused();
    }

    // Root children (step 5), without looking at stream names.
    struct Candidate {
        std::size_t dir_id;
        std::uint32_t start_sector;
        std::uint64_t stream_size;
    };
    std::vector<Candidate> candidates;
    bool bst_limited = false;
    const auto root_child = u32_le(dir_entries[0], 76);
    if (root_child != no_stream) {
        std::vector<bool> visited(dir_entries.size(), false);
        visited[0] = true;
        std::vector<std::uint64_t> stack{root_child};
        std::uint64_t steps = 0;
        while (!stack.empty()) {
            const auto sid = stack.back();
            stack.pop_back();
            if (sid == no_stream) {
                continue;
            }
            ++steps;
            if (steps > max_entries || sid >= dir_entries.size() ||
                visited[static_cast<std::size_t>(sid)]) {
                bst_limited = true;
                break;
            }
            visited[static_cast<std::size_t>(sid)] = true;
            const Bytes entry = dir_entries[static_cast<std::size_t>(sid)];
            const auto left = u32_le(entry, 68);
            const auto right = u32_le(entry, 72);
            if (right != no_stream) {
                stack.push_back(right);
            }
            if (left != no_stream) {
                stack.push_back(left);
            }
            if (at(entry, 66) == 2) {
                const auto start_sector = u32_le(entry, 116);
                const std::uint64_t stream_size =
                    major_version == 3 ? std::uint64_t{u32_le(entry, 120)} : u64_le(entry, 120);
                if (stream_size >= 4096 && start_sector <= max_reg_sector) {
                    candidates.push_back(
                        {static_cast<std::size_t>(sid), start_sector, stream_size});
                }
            }
        }
    }

    // Candidates and MSCF probes (step 6).
    std::ranges::sort(candidates, [](const Candidate &a, const Candidate &b) {
        return a.stream_size != b.stream_size ? a.stream_size > b.stream_size : a.dir_id < b.dir_id;
    });
    if (candidates.size() > 2) {
        candidates.resize(2);
    }
    std::uint64_t cab_streams = 0;
    std::uint64_t cab_bytes = 0;
    std::uint64_t unprobed = 0;
    bool overflow_limited = false;
    for (const auto &c : candidates) {
        std::uint64_t offset = 0;
        if (!mul_ok(std::uint64_t{c.start_sector} + 1, sector_size, offset)) {
            ++unprobed;
            continue;
        }
        auto bytes = env.read_from_head_or_tail(offset, 4);
        if (!bytes) {
            bytes = env.read_extra(offset, 4);
        }
        if (!bytes || bytes->size() < 4) {
            ++unprobed;
            continue;
        }
        if (equals(*bytes, 0, "MSCF")) {
            ++cab_streams;
            if (!add_ok(cab_bytes, c.stream_size, cab_bytes)) {
                overflow_limited = true;
                cab_bytes = UINT64_MAX;
            }
        }
    }
    return {chain_limited || bst_limited || overflow_limited || unprobed > 0, std::nullopt,
            facts(cab_bytes, cab_streams, unprobed)};
}

std::optional<std::string> probe_overlay(const Data &data, Bytes probe);

FactOutcome pe_overlay(const Data &data, Env &env) { // 3.11
    const FactOutcome unknown{true, Payload::unknown, {}};
    const Bytes head = env.head;
    if (head.size() < 0x40 || !equals(head, 0, "MZ")) {
        return unknown;
    }
    const std::uint64_t pe_offset = u32_le(head, 0x3C);
    if (pe_offset < 0x40) {
        return unknown;
    }
    const std::uint64_t coff_start = pe_offset + 4; // pe_offset < 2^32: no overflow
    const std::uint64_t opt_start = pe_offset + 24;
    if (opt_start > head.size() ||
        !equals(head, static_cast<std::size_t>(pe_offset), bytes_text("PE\0\0", 4))) {
        return unknown;
    }
    const std::uint64_t num_sections = u16_le(head, static_cast<std::size_t>(coff_start + 2));
    const std::uint64_t size_of_opt = u16_le(head, static_cast<std::size_t>(coff_start + 16));
    const std::uint64_t sections_start = opt_start + size_of_opt;
    const std::uint64_t sections_end = sections_start + num_sections * 40;
    if (sections_end > head.size()) {
        return unknown;
    }
    std::uint64_t max_section_end = sections_start;
    if (num_sections != 0) {
        max_section_end = sections_end;
        for (std::uint64_t idx = 0; idx < num_sections; ++idx) {
            const auto sec = head.subspan(static_cast<std::size_t>(sections_start + idx * 40), 40);
            const std::uint32_t raw_size = u32_le(sec, 16);
            if (raw_size == 0) {
                continue;
            }
            const std::uint32_t raw_ptr = u32_le(sec, 20);
            if (raw_ptr > UINT32_MAX - raw_size) {
                return unknown; // u32 overflow (CHECKS 3.11 step 7)
            }
            max_section_end = std::max<std::uint64_t>(max_section_end, raw_ptr + raw_size);
        }
    }
    if (env.size < max_section_end) {
        return unknown;
    }
    if (env.size == max_section_end) {
        return {false, Payload::none, {}};
    }
    const std::uint64_t overlay_offset = max_section_end;
    const std::uint64_t overlay_size = env.size - max_section_end;
    const std::uint64_t probe_len = std::min(overlay_size, env.budget().extra_read_bytes);
    auto bytes = env.read_from_head_or_tail(overlay_offset, probe_len);
    if (!bytes) {
        bytes = env.read_extra(overlay_offset, probe_len);
    }
    bool limited = true;
    std::optional<std::string> overlay_format;
    if (bytes && bytes->size() == probe_len) {
        limited = false;
        overlay_format = probe_overlay(data, *bytes);
    }
    FactValue format_value;
    if (overlay_format) {
        format_value = std::move(*overlay_format);
    }
    return {limited,
            Payload::mixed,
            {{"overlay_format", std::move(format_value)},
             {"overlay_offset", overlay_offset},
             {"overlay_size", overlay_size}}};
}

FactOutcome zip_central_directory(Env &env) { // 3.20
    const auto limited_unknown = [] {
        return FactOutcome{true,
                           Payload::unknown,
                           {{"compressed_bytes", {}},
                            {"compressed_entries", {}},
                            {"entries", {}},
                            {"stored_bytes", {}},
                            {"stored_entries", {}}}};
    };
    const Bytes tail = env.tail;
    const std::uint64_t tail_start = env.tail_start();
    if (tail.size() < 22) {
        return limited_unknown();
    }
    // Step 1: the EOCD closest to EOF whose comment ends exactly at EOF.
    std::optional<std::size_t> eocd;
    for (std::size_t pos = tail.size() - 22 + 1; pos-- > 0;) {
        if (equals(tail, pos, "PK\x05\x06") && pos + 22 + u16_le(tail, pos + 20) == tail.size()) {
            eocd = pos;
            break;
        }
    }
    if (!eocd) {
        return limited_unknown();
    }
    const std::size_t pos = *eocd;
    const std::uint16_t total_entries = u16_le(tail, pos + 10);
    const std::uint32_t cd_size = u32_le(tail, pos + 12);
    const std::uint32_t cd_offset = u32_le(tail, pos + 16);
    const std::uint64_t eocd_file_offset = tail_start + pos;

    // Step 2: ZIP64.
    std::uint64_t expected_entries = total_entries;
    std::uint64_t cd_size_64 = cd_size;
    std::uint64_t cd_offset_64 = cd_offset;
    std::uint64_t dir_end_limit = eocd_file_offset;
    if (total_entries == 0xFFFF || cd_size == 0xFFFFFFFF || cd_offset == 0xFFFFFFFF) {
        if (pos < 20) {
            return limited_unknown();
        }
        const std::size_t loc_start = pos - 20;
        if (!equals(tail, loc_start, "PK\x06\x07")) {
            return limited_unknown();
        }
        const std::uint64_t z64_offset = u64_le(tail, loc_start + 8);
        const std::uint64_t loc_file_offset = tail_start + loc_start;
        if (z64_offset < tail_start) {
            return limited_unknown();
        }
        const std::uint64_t z64_rel = z64_offset - tail_start;
        if (z64_rel > loc_start || loc_start - z64_rel < 56) {
            return limited_unknown();
        }
        const auto rel = static_cast<std::size_t>(z64_rel);
        if (!equals(tail, rel, "PK\x06\x06")) {
            return limited_unknown();
        }
        const std::uint64_t body_size = u64_le(tail, rel + 4);
        std::uint64_t record_end = 0;
        if (body_size < 44 || !add_ok(z64_offset, 12, record_end) ||
            !add_ok(record_end, body_size, record_end) || record_end > loc_file_offset) {
            return limited_unknown();
        }
        const std::uint64_t z64_entries = u64_le(tail, rel + 32);
        const std::uint64_t z64_cd_size = u64_le(tail, rel + 40);
        const std::uint64_t z64_cd_offset = u64_le(tail, rel + 48);
        if ((total_entries != 0xFFFF && z64_entries != total_entries) ||
            (cd_size != 0xFFFFFFFF && z64_cd_size != cd_size) ||
            (cd_offset != 0xFFFFFFFF && z64_cd_offset != cd_offset)) {
            return limited_unknown();
        }
        expected_entries = z64_entries;
        cd_size_64 = z64_cd_size;
        cd_offset_64 = z64_cd_offset;
        dir_end_limit = z64_offset;
    }

    // Step 3: bounds and the directory bytes.
    std::uint64_t cd_end = 0;
    if (expected_entries > max_entries || cd_size_64 > env.budget().zip_directory_bytes ||
        !add_ok(cd_offset_64, cd_size_64, cd_end) || cd_end > env.size || cd_end > dir_end_limit) {
        return limited_unknown();
    }
    std::vector<std::byte> owned;
    Bytes cd;
    if (env.tail_contains(cd_offset_64, cd_size_64)) {
        cd = tail.subspan(static_cast<std::size_t>(cd_offset_64 - tail_start),
                          static_cast<std::size_t>(cd_size_64));
    } else {
        auto read = env.read_zip_directory(cd_offset_64, cd_size_64);
        if (!read || read->size() != cd_size_64) {
            return limited_unknown();
        }
        owned = std::move(*read);
        cd = owned;
    }

    // Step 4: the entries, in order.
    std::uint64_t entries = 0;
    std::uint64_t stored_entries = 0;
    std::uint64_t stored_bytes = 0;
    std::uint64_t compressed_entries = 0;
    std::uint64_t compressed_bytes = 0;
    std::size_t p = 0;
    while (p < cd.size()) {
        const std::size_t fixed_end = p + 46; // p < cd.size() <= 64 MiB: no overflow
        if (fixed_end > cd.size() || !equals(cd, p, "PK\x01\x02")) {
            return limited_unknown();
        }
        if (++entries > max_entries) {
            return limited_unknown();
        }
        const auto method = u16_le(cd, p + 10);
        const std::uint32_t comp_32 = u32_le(cd, p + 20);
        const std::uint32_t uncomp_32 = u32_le(cd, p + 24);
        const std::size_t extra_start = fixed_end + u16_le(cd, p + 28);
        const std::size_t extra_end = extra_start + u16_le(cd, p + 30);
        const std::size_t next_p = extra_end + u16_le(cd, p + 32);
        if (next_p > cd.size()) {
            return limited_unknown();
        }
        const bool need_u64 = uncomp_32 == 0xFFFFFFFF;
        const bool need_c64 = comp_32 == 0xFFFFFFFF;
        std::uint64_t uncomp_size = uncomp_32;
        std::uint64_t comp_size = comp_32;
        bool saw_zip64 = false;
        const Bytes extra = cd.subspan(extra_start, extra_end - extra_start);
        std::size_t ep = 0;
        while (ep < extra.size()) {
            const std::size_t hdr_end = ep + 4;
            if (hdr_end > extra.size()) {
                return limited_unknown();
            }
            const auto tag = u16_le(extra, ep);
            const std::size_t data_end = hdr_end + u16_le(extra, ep + 2);
            if (data_end > extra.size()) {
                return limited_unknown();
            }
            if (tag == 0x0001) {
                if (saw_zip64) {
                    return limited_unknown();
                }
                saw_zip64 = true;
                const Bytes field = extra.subspan(hdr_end, data_end - hdr_end);
                std::size_t cursor = 0;
                if (need_u64) {
                    if (cursor + 8 > field.size()) {
                        return limited_unknown();
                    }
                    uncomp_size = u64_le(field, cursor);
                    cursor += 8;
                }
                if (need_c64) {
                    if (cursor + 8 > field.size()) {
                        return limited_unknown();
                    }
                    comp_size = u64_le(field, cursor);
                }
            }
            ep = data_end;
        }
        if ((need_u64 || need_c64) && !saw_zip64) {
            return limited_unknown();
        }
        if (method == 0) {
            ++stored_entries;
            if (!add_ok(stored_bytes, uncomp_size, stored_bytes)) {
                return limited_unknown();
            }
        } else {
            ++compressed_entries;
            if (!add_ok(compressed_bytes, comp_size, compressed_bytes)) {
                return limited_unknown();
            }
        }
        p = next_p;
    }
    if (entries != expected_entries) {
        return limited_unknown();
    }

    // Step 5: payload by bytes.
    Payload payload = Payload::mixed;
    if (entries == 0) {
        payload = Payload::none;
    } else if (stored_bytes == 0 && compressed_entries > 0) {
        payload = Payload::compressed;
    } else if (compressed_bytes == 0) {
        payload = Payload::none;
    }
    return {false,
            payload,
            {{"compressed_bytes", compressed_bytes},
             {"compressed_entries", compressed_entries},
             {"entries", entries},
             {"stored_bytes", stored_bytes},
             {"stored_entries", stored_entries}}};
}

// The format the overlay's first bytes match (CHECKS 3.11): the rules over `probe` as a standalone
// head, without tail rules, extra reads or container fact checks, and never recursively.
std::optional<std::string> probe_overlay(const Data &data, Bytes probe) {
    for (const auto &rule : data.rules) {
        if (!rule.head_only) {
            continue;
        }
        if (!std::ranges::all_of(
                rule.clauses, [&](const Data::Clause &c) { return clause_holds(c, probe, {}); })) {
            continue;
        }
        const auto &format = data.formats[rule.format];
        if (rule.check && !spec_of(*rule.check).container_fact &&
            !recognition_check(*rule.check, format.id, rule.match_end, probe)) {
            continue;
        }
        return format.id;
    }
    return std::nullopt;
}

// ---- ruleset parsing --------------------------------------------------------------------------
bool has_exact_keys(const Value &v, std::initializer_list<std::string_view> keys) {
    if (!v.is(Value::Kind::object) || v.keys.size() != keys.size()) {
        return false;
    }
    return std::ranges::all_of(keys, [&](std::string_view k) { return v.find(k) != nullptr; });
}

std::optional<std::vector<std::byte>> decode_hex(std::string_view hex) {
    if (hex.empty() || hex.size() % 2 != 0 || hex.size() / 2 > max_pattern_bytes) {
        return std::nullopt;
    }
    const auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        return -1; // lower case only, as the canonical export writes it
    };
    std::vector<std::byte> out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = nibble(hex[i]);
        const int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out.push_back(static_cast<std::byte>(hi * 16 + lo));
    }
    return out;
}

std::optional<Payload> payload_from_name(std::string_view name) noexcept {
    if (name == "compressed") {
        return Payload::compressed;
    }
    if (name == "none") {
        return Payload::none;
    }
    if (name == "mixed") {
        return Payload::mixed;
    }
    if (name == "unknown") {
        return Payload::unknown;
    }
    return std::nullopt;
}

std::expected<Budget, Error> parse_budget(const Value &v) {
    if (!has_exact_keys(
            v, {"extra_read_bytes", "extra_reads", "head", "tail", "zip_directory_bytes"})) {
        return std::unexpected(refuse("budget must have exactly its five members"));
    }
    for (const auto &item : v.items) {
        if (!item.is(Value::Kind::integer)) {
            return std::unexpected(refuse("budget values must be integers"));
        }
    }
    Budget b{v.find("head")->integer, v.find("tail")->integer, v.find("extra_reads")->integer,
             v.find("extra_read_bytes")->integer, v.find("zip_directory_bytes")->integer};
    if (b.head == 0 || b.head > max_window_bytes || b.tail == 0 || b.tail > max_window_bytes ||
        b.extra_reads > max_extra_reads || b.extra_read_bytes > max_extra_read_bytes ||
        b.zip_directory_bytes > max_zip_directory_bytes) {
        return std::unexpected(refuse("budget outside the limits this matcher accepts"));
    }
    return b;
}

std::expected<std::vector<const CheckSpec *>, Error> parse_checks(const Value &v) {
    if (!v.is(Value::Kind::array)) {
        return std::unexpected(refuse("checks must be an array"));
    }
    std::vector<const CheckSpec *> listed;
    std::string previous;
    for (const auto &c : v.items) {
        if (!has_exact_keys(c, {"name", "version"}) || !c.find("name")->is(Value::Kind::string) ||
            !c.find("version")->is(Value::Kind::integer)) {
            return std::unexpected(refuse("a checks entry must be {name, version}"));
        }
        const auto &name = c.find("name")->string;
        if (!listed.empty() && name <= previous) {
            return std::unexpected(refuse("checks must be sorted by name without repeats"));
        }
        previous = name;
        const auto *spec = find_check(name);
        if (spec == nullptr) {
            return std::unexpected(refuse("unknown check '" + name + "'"));
        }
        if (spec->version != c.find("version")->integer) {
            return std::unexpected(refuse(
                "check '" + name + "' version " + std::to_string(c.find("version")->integer) +
                " is not the implemented version " + std::to_string(spec->version)));
        }
        listed.push_back(spec);
    }
    return listed;
}

std::expected<Data, Error> build(const Value &root) {
    if (!has_exact_keys(
            root, {"budget", "checks", "formats", "rules", "ruleset_id", "schema", "source"})) {
        return std::unexpected(
            refuse("the top-level object must have exactly the schema's seven members"));
    }
    const auto *schema = root.find("schema");
    if (!schema->is(Value::Kind::string) || schema->string != schema_name) {
        return std::unexpected(refuse("schema is not \"kindprobe-seedarc-rules/1\""));
    }
    if (!root.find("source")->is(Value::Kind::object)) {
        return std::unexpected(refuse("source must be an object"));
    }
    Data data;
    const auto *id = root.find("ruleset_id");
    if (!id->is(Value::Kind::string) || id->string.size() != 71 ||
        !id->string.starts_with("sha256:") ||
        !std::ranges::all_of(id->string.substr(7), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        })) {
        return std::unexpected(
            refuse("ruleset_id must be \"sha256:\" and 64 lower-case hex digits"));
    }
    data.ruleset_id = id->string;
    auto budget = parse_budget(*root.find("budget"));
    if (!budget) {
        return std::unexpected(std::move(budget.error()));
    }
    data.budget = *budget;
    auto listed = parse_checks(*root.find("checks"));
    if (!listed) {
        return std::unexpected(std::move(listed.error()));
    }
    const auto listed_check = [&](const Value &v) -> std::expected<std::optional<Check>, Error> {
        if (v.is(Value::Kind::null)) {
            return std::optional<Check>{};
        }
        if (!v.is(Value::Kind::string)) {
            return std::unexpected(refuse("a check reference must be a string or null"));
        }
        for (const auto *spec : *listed) {
            if (spec->name == v.string) {
                return std::optional<Check>{spec->id};
            }
        }
        return std::unexpected(refuse("check '" + v.string + "' is not in the checks list"));
    };

    // Formats, sorted by id.
    const auto *formats = root.find("formats");
    if (!formats->is(Value::Kind::array) || formats->items.empty() ||
        formats->items.size() > max_rules) {
        return std::unexpected(refuse("formats must be a non-empty bounded array"));
    }
    for (const auto &f : formats->items) {
        if (!has_exact_keys(f, {"container", "id", "payload", "payload_from"})) {
            return std::unexpected(
                refuse("a format must be {container, id, payload, payload_from}"));
        }
        const auto *fid = f.find("id");
        const auto *container = f.find("container");
        const auto *payload = f.find("payload");
        if (!fid->is(Value::Kind::string) || fid->string.empty() ||
            !(container->is(Value::Kind::null) || container->is(Value::Kind::string)) ||
            !payload->is(Value::Kind::string)) {
            return std::unexpected(refuse("a format has members of the wrong type"));
        }
        if (!data.formats.empty() && fid->string <= data.formats.back().id) {
            return std::unexpected(refuse("formats must be sorted by id without repeats"));
        }
        const auto p = payload_from_name(payload->string);
        if (!p) {
            return std::unexpected(refuse("format '" + fid->string + "' has an unknown payload"));
        }
        auto from = listed_check(*f.find("payload_from"));
        if (!from) {
            return std::unexpected(std::move(from.error()));
        }
        if (*from && !spec_of(**from).container_fact) {
            return std::unexpected(refuse("payload_from must name a container fact check"));
        }
        Data::Format format{fid->string, std::nullopt, *p, *from};
        if (container->is(Value::Kind::string)) {
            format.container = container->string;
        }
        data.formats.push_back(std::move(format));
    }
    const auto format_index = [&](std::string_view fid) -> std::optional<std::size_t> {
        const auto it = std::ranges::lower_bound(data.formats, fid, {}, &Data::Format::id);
        if (it == data.formats.end() || it->id != fid) {
            return std::nullopt;
        }
        return static_cast<std::size_t>(it - data.formats.begin());
    };

    // Rules, in strictly increasing order.
    const auto *rules = root.find("rules");
    if (!rules->is(Value::Kind::array) || rules->items.size() > max_rules) {
        return std::unexpected(refuse("rules must be an array of at most 100000 rules"));
    }
    std::set<std::string> rule_ids;
    for (const auto &r : rules->items) {
        if (!has_exact_keys(r, {"check", "format", "id", "match", "order"})) {
            return std::unexpected(refuse("a rule must be {check, format, id, match, order}"));
        }
        const auto *order = r.find("order");
        const auto *rid = r.find("id");
        const auto *rformat = r.find("format");
        const auto *match = r.find("match");
        if (!order->is(Value::Kind::integer) || !rid->is(Value::Kind::string) ||
            rid->string.empty() || !rformat->is(Value::Kind::string) ||
            !match->is(Value::Kind::array)) {
            return std::unexpected(refuse("a rule has members of the wrong type"));
        }
        if (!data.rules.empty() && order->integer <= data.rules.back().order) {
            return std::unexpected(refuse("rules must be sorted by order without repeats"));
        }
        if (!rule_ids.insert(rid->string).second) {
            return std::unexpected(refuse("rule id '" + rid->string + "' repeats"));
        }
        const auto findex = format_index(rformat->string);
        if (!findex) {
            return std::unexpected(refuse("rule '" + rid->string + "' names an unknown format"));
        }
        auto check = listed_check(*r.find("check"));
        if (!check) {
            return std::unexpected(std::move(check.error()));
        }
        // A rule may have no clauses (pdf-header-scan, text-utf8 scan for themselves), but then a
        // check must decide it: a rule with neither would match every file.
        if (match->items.size() > max_clauses || (match->items.empty() && !*check)) {
            return std::unexpected(
                refuse("rule '" + rid->string +
                       "' needs at most 64 match clauses, and a check when it has none"));
        }
        Data::Rule rule{order->integer, rid->string, *findex, {}, *check, 0, true};
        bool any_head = false;
        for (const auto &m : match->items) {
            if (!has_exact_keys(m, {"at", "hex", "mask", "offset"}) ||
                !m.find("at")->is(Value::Kind::string) || !m.find("hex")->is(Value::Kind::string) ||
                !m.find("offset")->is(Value::Kind::integer) ||
                !(m.find("mask")->is(Value::Kind::null) ||
                  m.find("mask")->is(Value::Kind::string))) {
                return std::unexpected(
                    refuse("rule '" + rid->string + "' has a malformed match clause"));
            }
            const auto &where = m.find("at")->string;
            if (where != "head" && where != "tail") {
                return std::unexpected(refuse("a match clause must be at head or tail"));
            }
            Data::Clause clause;
            clause.at_head = where == "head";
            clause.offset = m.find("offset")->integer;
            if (clause.offset > max_clause_offset) {
                return std::unexpected(refuse("a match offset is beyond 2^40"));
            }
            auto pattern = decode_hex(m.find("hex")->string);
            if (!pattern) {
                return std::unexpected(refuse("rule '" + rid->string + "' has a bad hex pattern"));
            }
            clause.pattern = std::move(*pattern);
            if (m.find("mask")->is(Value::Kind::null)) {
                clause.mask.assign(clause.pattern.size(), std::byte{0xFF});
            } else {
                auto mask = decode_hex(m.find("mask")->string);
                if (!mask || mask->size() != clause.pattern.size()) {
                    return std::unexpected(refuse("rule '" + rid->string + "' has a bad mask"));
                }
                clause.mask = std::move(*mask);
            }
            if (clause.at_head) {
                any_head = true;
                rule.match_end =
                    std::max<std::uint64_t>(rule.match_end, clause.offset + clause.pattern.size());
            } else {
                rule.head_only = false;
            }
            rule.clauses.push_back(std::move(clause));
        }
        if (rule.check == Check::binary_not_ascii && !any_head) {
            return std::unexpected(
                refuse("binary_not_ascii rule '" + rid->string + "' has no head clause"));
        }
        data.rules.push_back(std::move(rule));
    }
    return data;
}

} // namespace

std::string_view payload_name(Payload payload) noexcept {
    switch (payload) {
    case Payload::compressed:
        return "compressed";
    case Payload::none:
        return "none";
    case Payload::mixed:
        return "mixed";
    case Payload::unknown:
        break;
    }
    return "unknown";
}

Ruleset::Ruleset(std::unique_ptr<const Data> data) noexcept : data_{std::move(data)} {}
Ruleset::Ruleset(Ruleset &&) noexcept = default;
Ruleset &Ruleset::operator=(Ruleset &&) noexcept = default;
Ruleset::~Ruleset() = default;

std::expected<Ruleset, Error> Ruleset::parse(std::string_view text) {
    auto root = json::parse(text);
    if (!root) {
        return std::unexpected(refuse(root.error().message));
    }
    auto data = build(*root);
    if (!data) {
        return std::unexpected(std::move(data.error()));
    }
    return Ruleset{std::make_unique<const Data>(std::move(*data))};
}

const Budget &Ruleset::budget() const noexcept { return data_->budget; }
std::string_view Ruleset::ruleset_id() const noexcept { return data_->ruleset_id; }
std::size_t Ruleset::rule_count() const noexcept { return data_->rules.size(); }
std::size_t Ruleset::format_count() const noexcept { return data_->formats.size(); }

std::expected<Result, Error> Ruleset::probe(const Input &input) const {
    const Data &data = *data_;
    if (input.head.size() != std::min(input.size, data.budget.head) ||
        input.tail.size() != std::min(input.size, data.budget.tail)) {
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "kindprobe: head and tail must be the first min(size, " +
                                         std::to_string(data.budget.head) +
                                         ") and last min(size, " +
                                         std::to_string(data.budget.tail) + ") bytes"});
    }
    Env env{input.head, input.tail, input.size, &input.read_at, data.budget};
    for (const auto &rule : data.rules) {
        if (!std::ranges::all_of(rule.clauses, [&](const Data::Clause &c) {
                return clause_holds(c, input.head, input.tail);
            })) {
            continue;
        }
        const auto &format = data.formats[rule.format];
        Result result{format.id, format.container, format.payload, false, {}};
        if (rule.check) {
            const auto &spec = spec_of(*rule.check);
            if (spec.container_fact) {
                FactOutcome outcome;
                switch (*rule.check) {
                case Check::cfb_cab_streams:
                    outcome = cfb_cab_streams(env);
                    break;
                case Check::pe_overlay:
                    outcome = pe_overlay(data, env);
                    break;
                default:
                    outcome = zip_central_directory(env);
                    break;
                }
                if (format.payload_from == rule.check && outcome.payload) {
                    result.payload = *outcome.payload;
                }
                result.limited = outcome.limited;
                result.facts = std::move(outcome.facts);
                return result;
            }
            if (!recognition_check(*rule.check, format.id, rule.match_end, input.head)) {
                continue;
            }
        }
        return result;
    }
    return Result{};
}

} // namespace seedarc::experimental::kind
