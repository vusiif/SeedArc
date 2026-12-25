// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/volumes.hpp"
#include "solid/encryption.hpp"

#include "filesystem/append_file.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/pack.hpp"

#include <algorithm>
#include <ios>
#include <limits>
#include <new>
#include <system_error>
#include <utility>

namespace seedarc::experimental::solid {
namespace {
constexpr std::uint32_t flag_experimental = 1;
constexpr std::uint32_t flag_volume = 2;
constexpr std::uint32_t flag_ends_addition = 1;
constexpr std::size_t set_at = 32;    // where the fields of a volume start
constexpr std::size_t check_at = 140; // their checksum
constexpr std::string_view magic = "SEEDARC1";
constexpr std::string_view set_tag = "SARCVS02";
constexpr std::size_t chunk = std::size_t{1} << 20;

Error bad_volume(std::string what) {
    return {ErrorCode::malformed_archive, "volumes: " + std::move(what)};
}
Error damaged_volume(std::string what) {
    return {ErrorCode::integrity_error, "volumes: " + std::move(what)};
}
Error cancelled() { return {ErrorCode::cancelled, "reading cancelled"}; }

std::string label(std::uint32_t number) { return "volume " + std::to_string(number); }

// "2", "2 and 5", "2, 5 to 7 and 9".
std::string numbers(std::span<const std::uint32_t> all) {
    std::vector<std::string> parts;
    for (std::size_t i = 0; i < all.size();) {
        auto end = i + 1;
        while (end < all.size() && all[end] == all[end - 1] + 1) {
            ++end;
        }
        if (end - i >= 3) {
            parts.push_back(std::to_string(all[i]) + " to " + std::to_string(all[end - 1]));
        } else {
            for (auto k = i; k < end; ++k) {
                parts.push_back(std::to_string(all[k]));
            }
        }
        i = end;
    }
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        out += (i == 0 ? "" : i + 1 == parts.size() ? " and " : ", ") + parts[i];
    }
    return out;
}

// The basename in UTF-8; empty when it has none (an unpaired surrogate on Windows).
std::string basename_of(const std::filesystem::path &path) {
    try {
        return utf8(path.filename());
    } catch (const std::system_error &) {
        return {};
    }
}

std::filesystem::path beside(const std::filesystem::path &path, const std::string &basename) {
    return path.parent_path() /
           std::filesystem::path{std::u8string{basename.begin(), basename.end()}};
}

bool equal_ascii(std::string_view text, std::string_view lower) {
    return std::ranges::equal(text, lower, [](char a, char b) {
        return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
    });
}

// Reads exactly `to`, or says that the file cannot be read.
std::expected<void, Error> read_file(std::ifstream &in, std::uint64_t offset,
                                     std::span<std::byte> to) {
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset));
    if (!in ||
        !in.read(reinterpret_cast<char *>(to.data()), static_cast<std::streamsize>(to.size()))) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot read a volume"});
    }
    return {};
}

// The head and the size of the file it is in, which must agree; `cut` gets a head that does not.
std::expected<VolumeHead, Error> head_of_file(std::ifstream &in, std::uint64_t &size,
                                              VolumeHead *cut = nullptr) {
    in.seekg(0, std::ios::end);
    const auto end = static_cast<std::streamoff>(in.tellg());
    if (!in || end < 0) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot read a volume"});
    }
    size = static_cast<std::uint64_t>(end);
    if (size <= volume_head_bytes) {
        return std::unexpected(bad_volume("too short"));
    }
    std::array<std::byte, volume_head_bytes> bytes{};
    if (auto r = read_file(in, 0, bytes); !r) {
        return std::unexpected(r.error());
    }
    auto head = read_volume_head(bytes);
    if (head && head->length != size - volume_head_bytes) {
        if (cut != nullptr) {
            *cut = *head;
        }
        return std::unexpected(bad_volume("not as long as its head says"));
    }
    return head;
}

// The numbers up to max_volumes for which a file is there.
std::expected<std::vector<std::uint32_t>, Error> volumes_beside(const std::filesystem::path &path,
                                                                const VolumeName &names) {
    std::vector<std::uint32_t> found;
    for (std::uint32_t n = 1; n <= max_volumes; ++n) {
        std::error_code ec;
        const auto status = std::filesystem::status(beside(path, names.of(n)), ec);
        if (status.type() == std::filesystem::file_type::not_found) {
            continue;
        }
        if (status.type() == std::filesystem::file_type::none) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot look for " + label(n)});
        }
        found.push_back(n);
    }
    return found;
}
} // namespace

std::array<std::byte, volume_head_bytes> volume_head(const VolumeHead &h) {
    std::vector<std::byte> out;
    const auto add = [&](std::span<const std::byte> bytes) {
        out.insert(out.end(), bytes.begin(), bytes.end());
    };
    add(std::as_bytes(std::span{magic}));
    put(out, format_version_2, 4);
    put(out, flag_experimental | flag_volume, 4);
    put(out, 0, 8);
    put(out, 0, 4);
    put(out, crc32c(out), 4);
    add(h.set);
    put(out, h.number, 4);
    put(out, h.ends_addition ? flag_ends_addition : 0, 4);
    put(out, h.start, 8);
    put(out, h.length, 8);
    put(out, h.volume_bytes, 8);
    add(h.sha256);
    put(out, 0, 8);
    put(out, 0, 4);
    put(out, crc32c(std::span{out}.subspan(set_at)), 4);
    std::array<std::byte, volume_head_bytes> fixed{};
    std::ranges::copy(out, fixed.begin());
    return fixed;
}

bool is_volume(std::span<const std::byte> header) noexcept {
    if (!is_version_2(header)) {
        return false;
    }
    Reader r{header, 12};
    const auto flags = *r.get(4);
    r.at = 28;
    return (flags & flag_volume) != 0 && *r.get(4) == crc32c(header.first(28));
}

std::expected<VolumeHead, Error> read_volume_head(std::span<const std::byte> bytes) {
    if (bytes.size() < volume_head_bytes || !is_volume(bytes.first(header_bytes))) {
        return std::unexpected(damaged_volume("the head is damaged"));
    }
    bytes = bytes.first(volume_head_bytes);
    Reader check{bytes, check_at};
    if (*check.get(4) != crc32c(bytes.subspan(set_at, check_at - set_at))) {
        return std::unexpected(damaged_volume("the head is damaged"));
    }
    VolumeHead h;
    std::ranges::copy(bytes.subspan(set_at, h.set.size()), h.set.begin());
    Reader r{bytes, set_at + h.set.size()};
    h.number = static_cast<std::uint32_t>(*r.get(4));
    h.ends_addition = (*r.get(4) & flag_ends_addition) != 0;
    h.start = *r.get(8);
    h.length = *r.get(8);
    h.volume_bytes = *r.get(8);
    std::ranges::copy(bytes.subspan(r.at, h.sha256.size()), h.sha256.begin());
    if (!std::ranges::equal(bytes, volume_head(h))) { // one spelling: flags and zeros too
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "volumes: the volume uses features this version does not "
                                     "know"});
    }
    constexpr auto most = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    const auto room = h.volume_bytes - volume_head_bytes;
    if (h.number < 1 || h.number > max_volumes || h.volume_bytes < min_volume_bytes ||
        h.volume_bytes > most || h.length == 0 || h.length > room || h.start > most - h.length ||
        (h.length != room && !h.ends_addition) || (h.number == 1) != (h.start == 0)) {
        return std::unexpected(bad_volume("impossible values in the head"));
    }
    return h;
}

codec::Sha256Digest volume_set_id(std::uint64_t volume_bytes, std::span<const std::byte> identity) {
    std::vector<std::byte> size;
    put(size, volume_bytes, 8);
    return codec::sha256({std::as_bytes(std::span{set_tag}), size, identity});
}

std::expected<ArchiveOutline, Error> outline_of(const ReadAt &read, const Index &index) {
    auto first = additional_record(read, index.additions.front());
    if (!first) {
        return std::unexpected(first.error());
    }
    ArchiveOutline out{std::move(*first), {}};
    for (const auto &a : index.additions) {
        out.ends.push_back(addition_end(a));
    }
    return out;
}

std::uint64_t addition_end(const Addition &a) noexcept {
    return a.aux_offset + a.aux_bytes + a.recovery_bytes + footer_v2_bytes;
}

std::string VolumeName::of(std::uint32_t n) const {
    auto digits = std::to_string(n);
    digits.insert(0, digits.size() < 3 ? 3 - digits.size() : 0, '0');
    return before + digits + after;
}

std::optional<VolumeName> parse_volume_name(std::string_view name) {
    constexpr std::size_t digits = 3, suffix = 5, part = 5; // "NNN", ".sarc", ".part"
    if (name.size() <= part + digits + suffix ||
        !equal_ascii(name.substr(name.size() - suffix), ".sarc")) {
        return std::nullopt;
    }
    const auto at = name.size() - suffix - digits;
    if (!equal_ascii(name.substr(at - part, part), ".part")) {
        return std::nullopt;
    }
    std::uint32_t number = 0;
    for (const char c : name.substr(at, digits)) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        number = number * 10 + static_cast<std::uint32_t>(c - '0');
    }
    if (number == 0) {
        return std::nullopt;
    }
    return VolumeName{std::string{name.substr(0, at)}, std::string{name.substr(at + digits)},
                      number};
}

VolumeName volume_names_for(std::string_view name) {
    if (auto parsed = parse_volume_name(name)) {
        parsed->number = 1;
        return *parsed;
    }
    if (name.size() > 5 && equal_ascii(name.substr(name.size() - 5), ".sarc")) {
        name.remove_suffix(5);
    }
    return {std::string{name} + ".part", ".sarc", 1};
}

// ---- reading --------------------------------------------------------------------------------
bool VolumeSet::applies(const std::filesystem::path &path, std::span<const std::byte> header) {
    if (header.size() >= header_bytes) {
        header = header.first(header_bytes);
        if (is_volume(header)) {
            return true;
        }
        if (check_header(header) || std::ranges::equal(header, header_v2())) {
            return false;
        }
    }
    return parse_volume_name(basename_of(path)).has_value();
}

std::expected<VolumeSet, Error> VolumeSet::open(const std::filesystem::path &path,
                                                std::optional<std::uint32_t> count) {
    VolumeSet s;
    const auto names = parse_volume_name(basename_of(path));
    if (!names) {
        std::ifstream in(path, std::ios::binary);
        std::uint64_t size = 0;
        const auto head = head_of_file(in, size);
        return std::unexpected(head ? bad_volume("this is " + label(head->number) +
                                                 " of a set; its name must end with " +
                                                 VolumeName{".part", ".sarc"}.of(head->number) +
                                                 ", like the other volumes'")
                                    : head.error());
    }
    s.names_ = *names;
    auto found = volumes_beside(path, *names);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (count) {
        std::erase_if(*found, [&](std::uint32_t n) { return n > *count; });
    }
    const auto last = count.value_or(found->empty() ? names->number : found->back());
    std::vector<std::uint32_t> missing;
    for (std::uint32_t n = 1; n <= last; ++n) {
        if (!std::ranges::binary_search(*found, n)) {
            missing.push_back(n);
        }
    }
    if (!missing.empty()) {
        return std::unexpected(bad_volume(
            std::string{missing.size() == 1 ? "volume " : "volumes "} + numbers(missing) + " of " +
            std::to_string(last) + (missing.size() == 1 ? " is" : " are") + " missing (" +
            names->of(missing.front()) +
            "); extract --salvage saves the files that can be saved without"));
    }
    for (const auto n : *found) {
        Volume v;
        v.path = beside(path, names->of(n));
        std::ifstream in(v.path, std::ios::binary);
        if (!in) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot open " + label(n)});
        }
        std::uint64_t size = 0;
        auto head = head_of_file(in, size);
        if (!head) {
            return std::unexpected(
                Error{head.error().code, label(n) + ": " + head.error().message});
        }
        if (head->number != n) {
            return std::unexpected(bad_volume("the file named as " + label(n) + " is " +
                                              label(head->number) + " of a set"));
        }
        v.head = *head;
        s.volumes_.push_back(std::move(v));
    }
    if (auto r = s.join(true); !r) {
        return std::unexpected(r.error());
    }
    return s;
}

std::expected<VolumeSet, Error>
VolumeSet::of_bytes(std::span<const std::span<const std::byte>> volumes, bool whole) {
    VolumeSet s;
    s.names_ = volume_names_for("archive");
    for (const auto bytes : volumes) {
        auto head = read_volume_head(bytes);
        if (!head) {
            return std::unexpected(head.error());
        }
        const auto after = s.volumes_.empty() ? 0 : s.volumes_.back().head.number;
        if (head->number <= after || (whole && head->number != after + 1) ||
            head->length != bytes.size() - volume_head_bytes) {
            return std::unexpected(bad_volume("not in order, or not as long as the head says"));
        }
        s.volumes_.push_back({*head, {}, bytes});
    }
    if (auto r = s.join(whole); !r) {
        return std::unexpected(r.error());
    }
    return s;
}

// The volumes one after another; `whole`: nothing may be missing.
std::expected<void, Error> VolumeSet::join(bool whole) {
    if (volumes_.empty()) {
        return std::unexpected(bad_volume("no volume can be read"));
    }
    const auto &first = volumes_.front().head;
    volume_bytes_ = first.volume_bytes;
    size_ = 0;
    for (const auto &v : volumes_) {
        if (v.head.set != first.set || v.head.volume_bytes != first.volume_bytes) {
            return std::unexpected(bad_volume(
                label(v.head.number) + " belongs to another archive than " + label(first.number)));
        }
        if (whole ? v.head.start != size_ : v.head.start < size_) {
            return std::unexpected(
                bad_volume(label(v.head.number) + " does not follow the one before"));
        }
        size_ = v.head.start + v.head.length; // both checked to fit
    }
    if (whole && !volumes_.back().head.ends_addition) {
        return std::unexpected(bad_volume(
            "the volumes after " + std::to_string(volumes_.back().head.number) +
            " are missing; extract --salvage saves the files that can be saved without"));
    }
    return {};
}

// Reads whatever there is. A volume whose head is damaged is used when its neighbours say where it
// belongs; its bytes are checked by what lies in them.
std::expected<VolumeSet, Error> VolumeSet::open_damaged(const std::filesystem::path &path) {
    const auto names = parse_volume_name(basename_of(path));
    if (!names) {
        return open(path); // says what is wrong with the name
    }
    auto found = volumes_beside(path, *names);
    if (!found) {
        return std::unexpected(found.error());
    }
    VolumeSet s;
    s.names_ = *names;
    // Number, length, and where a head that does not fit the file says it starts.
    struct Headless {
        std::uint32_t number;
        std::uint64_t length;
        VolumeHead head;
    };
    std::vector<Headless> headless;
    std::vector<Volume> good;
    for (const auto n : *found) {
        const auto file = beside(path, names->of(n));
        std::ifstream in(file, std::ios::binary);
        std::uint64_t size = 0;
        VolumeHead cut;
        const auto head = in ? head_of_file(in, size, &cut)
                             : std::expected<VolumeHead, Error>{
                                   std::unexpected(Error{ErrorCode::io_error, "cannot open"})};
        if (head && head->number == n) {
            good.push_back({*head, file, {}});
        } else if (!head && size > volume_head_bytes) {
            headless.push_back({n, size - volume_head_bytes, cut});
        } else {
            s.holes_.unusable.push_back(n);
        }
    }
    if (good.empty()) {
        return std::unexpected(bad_volume("no volume has a head that can be read"));
    }
    // The set is that of the volume given, if its head can be read.
    const auto given =
        std::ranges::find(good, names->number, [](const Volume &v) { return v.head.number; });
    const auto like = (given == good.end() ? good.front() : *given).head;
    for (auto &v : good) {
        // Volumes that overlap are of two different appends to one set.
        if (v.head.set == like.set && v.head.volume_bytes == like.volume_bytes &&
            (s.volumes_.empty() ||
             v.head.start >= s.volumes_.back().head.start + s.volumes_.back().head.length)) {
            s.volumes_.push_back(std::move(v));
        } else {
            s.holes_.unusable.push_back(v.head.number);
        }
    }
    const auto room = like.volume_bytes - volume_head_bytes;
    for (const auto &[n, there, head] : headless) {
        const bool known =
            head.number == n && head.set == like.set && head.volume_bytes == like.volume_bytes;
        const auto length = known ? std::min(there, head.length) : there;
        const auto next = std::ranges::upper_bound(s.volumes_, n, {},
                                                   [](const Volume &v) { return v.head.number; });
        std::optional<std::uint64_t> start;
        if (known) {
            start = head.start;
        } else if (n == 1) {
            start = 0;
        } else if (next != s.volumes_.begin() && std::prev(next)->head.number == n - 1) {
            start = std::prev(next)->head.start + std::prev(next)->head.length;
        } else if (next != s.volumes_.end() && next->head.number == n + 1 &&
                   next->head.start >= length) {
            start = next->head.start - length;
        } else if (next != s.volumes_.begin() && !std::prev(next)->head.ends_addition) {
            // Most likely of the same addition, whose volumes are full.
            const auto &before = std::prev(next)->head;
            start = before.start + before.length + std::uint64_t{n - before.number - 1} * room;
        }
        if (!start || length > room ||
            (next != s.volumes_.begin() &&
             *start < std::prev(next)->head.start + std::prev(next)->head.length) ||
            (next != s.volumes_.end() && *start + length > next->head.start)) {
            s.holes_.unusable.push_back(n);
            continue;
        }
        // Whether it ends an addition cannot be known; nothing in salvage depends on it.
        Volume v{{like.set, n, true, *start, length, like.volume_bytes, {}},
                 beside(path, names->of(n)),
                 {}};
        s.volumes_.insert(next, std::move(v));
        s.holes_.headless.push_back(n);
    }
    std::ranges::sort(s.holes_.unusable);
    for (std::uint32_t n = 1; n < s.volumes_.back().head.number; ++n) {
        if (!std::ranges::binary_search(*found, n)) {
            s.holes_.missing.push_back(n);
        }
    }
    if (auto r = s.join(false); !r) {
        return std::unexpected(r.error());
    }
    s.holes_.end_missing = !s.volumes_.back().head.ends_addition;
    return s;
}

std::expected<void, Error> VolumeSet::select(std::size_t i) {
    if (open_ == i) {
        return {};
    }
    open_.reset();
    stream_.close();
    stream_.clear();
    const auto &v = volumes_[i];
    stream_.open(v.path, std::ios::binary);
    if (!stream_) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot open " + label(v.head.number)});
    }
    std::uint64_t size = 0;
    const auto head = head_of_file(stream_, size);
    const bool headless = std::ranges::contains(holes_.headless, v.head.number);
    if (headless ? size < v.head.length + volume_head_bytes : !head || *head != v.head) {
        return std::unexpected(
            Error{ErrorCode::io_error, label(v.head.number) + " changed while it was being read"});
    }
    open_ = i;
    return {};
}

std::expected<void, Error> VolumeSet::read(std::uint64_t offset, std::span<std::byte> to) {
    auto it = std::ranges::upper_bound(volumes_, offset, {},
                                       [](const Volume &v) { return v.head.start; });
    auto i = static_cast<std::size_t>(it - volumes_.begin()); // the first that starts behind
    if (i > 0 && offset - volumes_[i - 1].head.start < volumes_[i - 1].head.length) {
        --i;
    }
    while (!to.empty()) {
        if (i == volumes_.size() || offset < volumes_[i].head.start) { // a hole
            const auto n = i == volumes_.size() ? to.size()
                                                : static_cast<std::size_t>(std::min<std::uint64_t>(
                                                      to.size(), volumes_[i].head.start - offset));
            std::ranges::fill(to.first(n), std::byte{0});
            offset += n;
            to = to.subspan(n);
            continue;
        }
        const auto &v = volumes_[i];
        const auto at = offset - v.head.start;
        const auto n =
            static_cast<std::size_t>(std::min<std::uint64_t>(to.size(), v.head.length - at));
        if (v.path.empty()) {
            std::ranges::copy(v.memory.subspan(volume_head_bytes + static_cast<std::size_t>(at), n),
                              to.begin());
        } else {
            if (auto r = select(i); !r) {
                return r;
            }
            if (auto r = read_file(stream_, volume_head_bytes + at, to.first(n)); !r) {
                return r;
            }
        }
        offset += n;
        to = to.subspan(n);
        ++i;
    }
    return {};
}

std::expected<void, Error> VolumeSet::check_set(const ArchiveOutline &outline) const {
    if (volume_set_id(volume_bytes_, outline.identity) != volumes_.front().head.set) {
        return std::unexpected(bad_volume("the volumes do not belong to the archive in them"));
    }
    return {};
}

std::expected<void, Error> VolumeSet::check(const ArchiveOutline &outline) const {
    if (auto r = check_set(outline); !r) {
        return r;
    }
    for (const auto &v : volumes_) {
        const auto end = v.head.start + v.head.length;
        if (v.head.ends_addition != std::ranges::binary_search(outline.ends, end)) {
            return std::unexpected(
                bad_volume(label(v.head.number) + " is cut elsewhere than its head says"));
        }
    }
    return {};
}

std::expected<void, Error> VolumeSet::check_contents(const std::stop_token &stop) {
    std::vector<std::uint32_t> wrong;
    try {
        std::vector<std::byte> buffer(chunk);
        for (const auto &v : volumes_) {
            codec::Sha256Stream hash;
            for (std::uint64_t at = 0; at < v.head.length;) {
                if (stop.stop_requested()) {
                    return std::unexpected(cancelled());
                }
                const auto part = std::span{buffer}.first(static_cast<std::size_t>(
                    std::min<std::uint64_t>(buffer.size(), v.head.length - at)));
                if (auto r = read(v.head.start + at, part); !r) {
                    return r;
                }
                hash.update(part);
                at += part.size();
            }
            if (hash.finish() != v.head.sha256) {
                wrong.push_back(v.head.number);
            }
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
    }
    if (!wrong.empty()) {
        return std::unexpected(
            damaged_volume(std::string{wrong.size() == 1 ? "volume " : "volumes "} +
                           numbers(wrong) + (wrong.size() == 1 ? " is" : " are") + " damaged"));
    }
    return {};
}

std::vector<std::pair<std::uint64_t, std::uint64_t>> VolumeSet::gaps() const {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> out;
    std::uint64_t at = 0;
    for (const auto &v : volumes_) {
        if (v.head.start > at) {
            out.emplace_back(at, v.head.start);
        }
        at = v.head.start + v.head.length;
    }
    return out;
}

std::uint64_t VolumeSet::bytes_there(std::uint64_t offset, std::uint64_t size) const {
    auto it = std::ranges::upper_bound(volumes_, offset, {},
                                       [](const Volume &v) { return v.head.start; });
    auto end = offset; // of what is there without a break
    if (it != volumes_.begin()) {
        const auto &h = std::prev(it)->head;
        end = std::max(end, h.start + h.length);
    }
    for (; end > offset && end - offset < size && it != volumes_.end() && it->head.start == end;
         ++it) {
        end += it->head.length;
    }
    return std::min(size, end - offset);
}

std::uint64_t VolumeSet::newer_bytes() const {
    std::uint64_t bytes = 0;
    const auto &last = volumes_.back();
    for (auto n = last.head.number + 1; n <= max_volumes; ++n) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(beside(last.path, names_.of(n)), ec);
        if (!ec && size > volume_head_bytes) {
            bytes += size - volume_head_bytes;
        }
    }
    return bytes;
}

std::expected<std::uint64_t, Error> VolumeSet::remove_newer() const {
    const auto &last = volumes_.back();
    auto found = volumes_beside(last.path, names_);
    if (!found) {
        return std::unexpected(found.error());
    }
    std::erase_if(*found, [&](std::uint32_t n) { return n <= last.head.number; });
    std::vector<std::pair<std::string, ObjectId>> files;
    std::uint64_t bytes = 0;
    for (const auto n : *found) {
        const auto path = beside(last.path, names_.of(n));
        const auto id = internal::AppendFile::identity_of(path);
        if (!id) {
            return std::unexpected(id.error());
        }
        std::ifstream in(path, std::ios::binary);
        std::uint64_t size = 0;
        const auto head = head_of_file(in, size);
        // Of one append every volume but the last is full, which says where each starts.
        const auto start =
            size_ + std::uint64_t{n - last.head.number - 1} * (volume_bytes_ - volume_head_bytes);
        if (!head || head->number != n || head->set != last.head.set ||
            head->volume_bytes != volume_bytes_ || head->start != start) {
            return std::unexpected(Error{ErrorCode::output_conflict,
                                         names_.of(n) +
                                             " is not a volume that the interrupted append wrote; "
                                             "nothing was changed"});
        }
        files.emplace_back(names_.of(n), *id);
        bytes += head->length;
    }
    const auto directory = SafeOutputDirectory::open_existing(last.path.parent_path());
    if (!directory) {
        return std::unexpected(directory.error());
    }
    for (const auto &[name, id] : files) {
        if (auto r = directory->remove_owned_child(name, id, false); !r) {
            return std::unexpected(r.error());
        }
    }
    return bytes;
}

// ---- writing --------------------------------------------------------------------------------
std::expected<ArchiveOutput, Error> ArchiveOutput::begin(const std::filesystem::path &output,
                                                         std::optional<std::uint64_t> volume_bytes,
                                                         std::uint32_t format) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(output, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
    }
    if (volume_bytes) {
        if (format != format_version_2) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "volumes need an archive of format version 2"});
        }
        if (*volume_bytes < min_volume_bytes ||
            *volume_bytes > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument,
                      "a volume holds at least " + std::to_string(min_volume_bytes) + " bytes"});
        }
    }
    auto directory = SafeOutputDirectory::open_existing(target.parent_path());
    if (!directory) {
        return std::unexpected(directory.error());
    }
    ArchiveOutput out{std::move(*directory), utf8(target.filename())};
    if (volume_bytes) {
        out.names_ = volume_names_for(out.basename_);
        out.volume_bytes_ = volume_bytes;
        const auto there = volumes_beside(target, out.names_);
        if (!there) {
            return std::unexpected(there.error());
        }
        if (!there->empty()) {
            return std::unexpected(Error{ErrorCode::output_conflict,
                                         "there already is a " + out.names_.of(there->front())});
        }
    }
    if (auto r = out.next_volume(); !r) {
        return std::unexpected(r.error());
    }
    return out;
}

std::expected<ArchiveOutput, Error> ArchiveOutput::continue_after(const VolumeSet &before) {
    const auto &last = before.volumes().back();
    auto directory = SafeOutputDirectory::open_existing(last.path.parent_path());
    if (!directory) {
        return std::unexpected(directory.error());
    }
    ArchiveOutput out{std::move(*directory), {}};
    out.names_ = before.names();
    out.names_.number = last.head.number + 1;
    out.volume_bytes_ = before.volume_bytes();
    out.written_ = before.size();
    if (auto r = out.next_volume(); !r) {
        return std::unexpected(r.error());
    }
    return out;
}

// Ends the piece being written, if any, and opens the next file.
std::expected<void, Error> ArchiveOutput::next_volume() {
    if (!volume_bytes_) {
        auto file = directory_.begin_file(basename_);
        if (!file) {
            return std::unexpected(file.error());
        }
        files_.push_back(std::move(*file));
        return {};
    }
    if (!heads_.empty()) {
        heads_.back().sha256 = hash_.finish();
    }
    VolumeHead head;
    head.number = names_.number + static_cast<std::uint32_t>(files_.size());
    head.start = written_;
    head.volume_bytes = *volume_bytes_;
    if (head.number > max_volumes) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "the archive would need more than " +
                                                 std::to_string(max_volumes) +
                                                 " volumes; use larger ones"});
    }
    auto file = directory_.begin_file(names_.of(head.number));
    if (!file) {
        return std::unexpected(file.error());
    }
    if (auto r = file->reserve_prefix(volume_head_bytes); !r) {
        return r;
    }
    files_.push_back(std::move(*file));
    heads_.push_back(head);
    return {};
}

// ADR-0034. The encryptor hands over sealed bytes here, not to the files, so that nothing it holds
// points to an object that moves.
struct ArchiveOutput::Sealing {
    std::shared_ptr<std::vector<std::byte>> sealed;
    Encryptor encryptor;
    std::string_view password;
    bool padded = false;
    RecoverySetting recovery;
    bool in_addition = false;
    std::uint64_t plain = 0;
    ArchiveOutline outline; // of what is encrypted
    std::uint64_t recovery_bytes = 0;
    // Where the additions written here start: in the plain archive, and their heads.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> starts;
};

std::expected<void, Error> ArchiveOutput::encrypt(std::string_view password, bool padded,
                                                  const RecoverySetting &recovery,
                                                  const EncryptWith &with) {
    if (written_ != 0 || sealing_) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "encrypting too late"});
    }
    const auto sealed = std::make_shared<std::vector<std::byte>>();
    auto encryptor = Encryptor::make(
        [sealed](std::span<const std::byte> bytes) -> std::expected<void, Error> {
            sealed->insert(sealed->end(), bytes.begin(), bytes.end());
            return {};
        },
        password, with.cost, with.random);
    if (!encryptor) {
        return std::unexpected(encryptor.error());
    }
    sealing_ = std::make_shared<Sealing>(sealed, std::move(*encryptor), password, padded, recovery);
    return put_out_sealed();
}

std::expected<void, Error> ArchiveOutput::encrypt_more(const EncryptedArchive &before,
                                                       std::string_view password, bool padded,
                                                       const RecoverySetting &recovery) {
    const auto sealed = std::make_shared<std::vector<std::byte>>();
    auto encryptor = before.continue_with(
        [sealed](std::span<const std::byte> bytes) -> std::expected<void, Error> {
            sealed->insert(sealed->end(), bytes.begin(), bytes.end());
            return {};
        },
        codec::random_bytes);
    if (!encryptor) {
        return std::unexpected(encryptor.error());
    }
    sealing_ = std::make_shared<Sealing>(sealed, std::move(*encryptor), password, padded, recovery);
    sealing_->plain = before.size();
    sealing_->outline = before.outline();
    return {};
}

std::uint64_t ArchiveOutput::bytes_written() const noexcept {
    return sealing_ ? sealing_->plain : written_;
}

std::expected<void, Error> ArchiveOutput::put_out_sealed() {
    auto r = put_out(*sealing_->sealed);
    sealing_->sealed->clear();
    return r;
}

std::expected<void, Error> ArchiveOutput::append(std::span<const std::byte> bytes) {
    if (!sealing_) {
        return put_out(bytes);
    }
    auto &s = *sealing_;
    if (!s.in_addition && !bytes.empty()) {
        if (auto r = s.encryptor.begin_addition(s.padded, s.recovery); !r) {
            return r;
        }
        s.in_addition = true;
        s.starts.emplace_back(s.plain, written_);
    }
    while (!bytes.empty()) { // in pieces, since a frame can be large
        const auto part = bytes.first(std::min(bytes.size(), std::size_t{1} << 20));
        if (auto r = s.encryptor.append(part); !r) {
            return r;
        }
        if (auto r = put_out_sealed(); !r) {
            return r;
        }
        s.plain += part.size();
        bytes = bytes.subspan(part.size());
    }
    return {};
}

void ArchiveOutput::next_addition(bool padded, const RecoverySetting &recovery) noexcept {
    if (sealing_) {
        sealing_->padded = padded;
        sealing_->recovery = recovery;
    }
}

std::uint64_t ArchiveOutput::recovery_bytes() const noexcept {
    return sealing_ ? sealing_->recovery_bytes : 0;
}

std::expected<void, Error> ArchiveOutput::end_addition(const std::stop_token &stop) {
    if (!sealing_) {
        return {};
    }
    auto &s = *sealing_;
    // Recovery data is made from what was sealed and goes past the encryptor.
    const auto before_mark = [&](const Encryptor::OuterEnd &end) -> std::expected<void, Error> {
        s.recovery_bytes = end.recovery ? end.recovery->segment_bytes() : 0;
        if (auto r = put_out_sealed(); !r || !end.recovery) {
            return r;
        }
        const ArchiveSink raw{
            [this] { return written_; },
            [this](std::span<const std::byte> bytes) { return put_out(bytes); },
            [this](std::uint64_t offset, std::uint64_t size) { return read_out(offset, size); },
            [this] { return scratch(); }};
        return write_recovery(raw, *end.recovery, end.mark, stop);
    };
    if (auto r = s.encryptor.end_addition(before_mark); !r) {
        return r;
    }
    s.in_addition = false;
    if (auto r = put_out_sealed(); !r) {
        return r;
    }
    if (s.outline.identity.empty()) {
        s.outline.identity = s.encryptor.copy_of_head();
    }
    s.outline.ends.push_back(written_);
    return {};
}

std::expected<OpenedArchive, Error> ArchiveOutput::reopen(const ReadAt &old) {
    if (!sealing_ || sealing_->in_addition) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "no finished encrypted archive to open"});
    }
    return open_sealed(
        [this, old](std::uint64_t offset,
                    std::uint64_t size) -> std::expected<std::vector<std::byte>, Error> {
            if (offset >= start() || !old) {
                return read_out(offset, size);
            }
            const auto before = std::min(size, start() - offset);
            auto bytes = old(offset, before);
            if (bytes && before < size) {
                const auto more = read_out(start(), size - before);
                if (!more) {
                    return more;
                }
                bytes->insert(bytes->end(), more->begin(), more->end());
            }
            return bytes;
        },
        written_, sealing_->password);
}

std::expected<void, Error> ArchiveOutput::put_out(std::span<const std::byte> bytes) {
    if (!volume_bytes_) {
        auto r = files_.front().append(bytes);
        written_ += r ? bytes.size() : 0;
        return r;
    }
    const auto room = *volume_bytes_ - volume_head_bytes;
    while (!bytes.empty()) {
        if (heads_.back().length == room) {
            if (auto r = next_volume(); !r) {
                return r;
            }
        }
        const auto part = bytes.first(static_cast<std::size_t>(
            std::min<std::uint64_t>(bytes.size(), room - heads_.back().length)));
        if (auto r = files_.back().append(part); !r) {
            return r;
        }
        hash_.update(part);
        heads_.back().length += part.size();
        written_ += part.size();
        bytes = bytes.subspan(part.size());
    }
    return {};
}

std::expected<std::vector<std::byte>, Error> ArchiveOutput::read(std::uint64_t offset,
                                                                 std::uint64_t size) {
    if (sealing_) {
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "what is written encrypted is read with reopen()"});
    }
    return read_out(offset, size);
}

std::expected<std::vector<std::byte>, Error> ArchiveOutput::read_out(std::uint64_t offset,
                                                                     std::uint64_t size) {
    if (offset < start() || offset > written_ || size > written_ - offset) {
        return std::unexpected(Error{ErrorCode::integrity_error, "read outside what was written"});
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (!volume_bytes_) {
        if (auto r = files_.front().read(offset, bytes); !r) {
            return std::unexpected(r.error());
        }
        return bytes;
    }
    const auto room = *volume_bytes_ - volume_head_bytes; // every volume but the last is full
    for (std::span rest{bytes}; !rest.empty();) {
        const auto from = offset - start();
        const auto part = rest.first(
            static_cast<std::size_t>(std::min<std::uint64_t>(rest.size(), room - from % room)));
        if (auto r = files_[static_cast<std::size_t>(from / room)].read(
                volume_head_bytes + from % room, part);
            !r) {
            return std::unexpected(r.error());
        }
        offset += part.size();
        rest = rest.subspan(part.size());
    }
    return bytes;
}

std::expected<void, Error> ArchiveOutput::commit(const Index &index, const ReadAt &read,
                                                 std::stop_token stop) {
    if (sealing_) {
        return commit(sealing_->outline, std::move(stop));
    }
    if (!volume_bytes_) {
        return files_.front().commit(written_, std::move(stop));
    }
    const auto outline = outline_of(read, index);
    return outline ? commit(*outline, std::move(stop)) : std::unexpected(outline.error());
}

std::expected<void, Error> ArchiveOutput::commit(const ArchiveOutline &outline,
                                                 std::stop_token stop) {
    if (!volume_bytes_) {
        return files_.front().commit(written_, std::move(stop));
    }
    auto r = [&]() -> std::expected<void, Error> {
        try {
            return commit_volumes(outline, stop);
        } catch (const std::bad_alloc &) {
            return std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
        }
    }();
    if (!r) {
        if (const auto undone = remove_published(); !undone) {
            r.error().message +=
                "; volumes already written could not be removed: " + undone.error().message;
        }
    }
    return r;
}

std::expected<void, Error> ArchiveOutput::commit_volumes(const ArchiveOutline &outline,
                                                         const std::stop_token &stop) {
    const auto set = volume_set_id(*volume_bytes_, outline.identity);
    heads_.back().sha256 = hash_.finish();
    published_.reserve(files_.size());
    for (auto i = files_.size(); i-- > 0;) {
        auto &head = heads_[i];
        head.set = set;
        head.ends_addition = std::ranges::binary_search(outline.ends, head.start + head.length);
        const auto bytes = volume_head(head);
        if (const auto valid = read_volume_head(bytes); !valid) {
            return std::unexpected(
                Error{ErrorCode::integrity_error, "written volume head: " + valid.error().message});
        }
        auto &file = files_[i];
        if (auto r = file.write_prefix(bytes); !r) {
            return r;
        }
        const auto id = file.identity();
        if (auto r = file.commit(volume_head_bytes + head.length, stop); !r) {
            return r;
        }
        published_.emplace_back(names_.of(head.number), id);
    }
    return {};
}

std::uint32_t ArchiveOutput::most_volumes(const Index &index) const noexcept {
    std::uint64_t most = 0;
    if (volume_bytes_) {
        const auto room = *volume_bytes_ - volume_head_bytes;
        const auto start = heads_.front().start;
        const auto count = [&](std::uint64_t from, std::uint64_t end) {
            if (from >= start) {
                most = std::max(most, (end - 1 - start) / room - (from - start) / room + 1);
            }
        };
        for (const auto &f : index.frames) {
            if (!sealing_) {
                count(f.offset, f.offset + f.stored);
                continue;
            }
            // Its sealed blocks, all of which it takes to read it.
            const auto &starts = sealing_->starts;
            const auto s = std::ranges::upper_bound(
                starts, f.offset, {}, &std::pair<std::uint64_t, std::uint64_t>::first);
            if (s != starts.begin()) {
                const auto from = f.offset - std::prev(s)->first;
                const auto blocks = std::prev(s)->second + segment_head_bytes;
                constexpr std::uint64_t stored = sealed_block + codec::seal_bytes;
                count(blocks + from / sealed_block * stored,
                      std::min(written_,
                               blocks + ((from + f.stored - 1) / sealed_block + 1) * stored));
            }
        }
    }
    return static_cast<std::uint32_t>(most);
}

std::expected<void, Error> ArchiveOutput::remove_published() {
    std::expected<void, Error> first;
    // The first volume goes first: what is left is then plainly not a whole archive.
    for (auto it = published_.rbegin(); it != published_.rend(); ++it) {
        if (auto r = directory_.remove_owned_child(it->first, it->second, false); r) {
            it->first.clear();
        } else if (first) {
            first = std::unexpected(r.error());
        }
    }
    std::erase_if(published_, [](const auto &p) { return p.first.empty(); });
    return first;
}
} // namespace seedarc::experimental::solid

namespace seedarc::experimental {
std::filesystem::path volume_path(const std::filesystem::path &output, std::uint32_t number) {
    return output.parent_path() / std::filesystem::path{[&] {
               const auto name = solid::volume_names_for(solid::utf8(output.filename())).of(number);
               return std::u8string{name.begin(), name.end()};
           }()};
}
} // namespace seedarc::experimental
