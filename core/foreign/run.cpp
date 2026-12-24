// SPDX-License-Identifier: GPL-3.0-or-later
// What the foreign-archive readers share; see run.hpp.
#include "foreign/run.hpp"
#include "filesystem/unicode_profile.hpp"
#include "seedarc/archive_path.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace seedarc::experimental::foreign {
Error cancelled() { return {ErrorCode::cancelled, "extraction cancelled"}; }

Error malformed(std::string message) { return {ErrorCode::malformed_archive, std::move(message)}; }

std::string utf8(const std::filesystem::path &p) {
    const auto s = p.u8string();
    return {s.begin(), s.end()};
}

namespace {
// The components of a path, in NFC; empty ones and '.' are dropped, ".." is kept.
std::vector<std::string> split(std::u32string_view rest) {
    std::vector<std::string> out;
    while (!rest.empty()) {
        const auto slash = rest.find(U'/');
        const auto part = rest.substr(0, slash);
        rest = slash == std::u32string_view::npos ? std::u32string_view{} : rest.substr(slash + 1);
        if (!part.empty() && part != U".") {
            out.push_back(internal::unicode::encode_utf8(internal::unicode::to_nfc(part)));
        }
    }
    return out;
}

std::string join(const std::vector<std::string> &components) {
    std::string joined;
    for (const auto &c : components) {
        joined += joined.empty() ? "" : "/";
        joined += c;
    }
    return joined;
}
} // namespace

std::expected<Selection, Error> Selection::of(std::span<const std::string> paths) {
    Selection s;
    for (const auto &p : paths) {
        const auto decoded = internal::unicode::decode_utf8(p);
        auto key = decoded ? join(split(*decoded)) : std::string{};
        if (key.empty()) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument,
                      "not a path to extract: " + (p.empty() ? std::string{"(empty)"} : p)});
        }
        s.wanted_.emplace(std::move(key), false);
    }
    return s;
}

bool Selection::wants(const std::string &path) {
    if (everything()) {
        return true;
    }
    const auto decoded = internal::unicode::decode_utf8(path);
    if (!decoded) {
        return false;
    }
    const auto key = join(split(*decoded));
    bool found = false;
    // The path itself and every directory above it: overlapping selections are all met.
    for (auto end = key.size(); end != 0 && end != std::string::npos;
         end = key.rfind('/', end - 1)) {
        if (const auto it = wanted_.find(std::string_view{key}.substr(0, end));
            it != wanted_.end()) {
            it->second = true;
            found = true;
        }
    }
    return found;
}

std::expected<void, Error> Selection::all_met() const {
    for (const auto &[path, met] : wanted_) {
        if (!met) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "not in the archive: " + path});
        }
    }
    return {};
}

std::expected<void, Error> Run::count_entry() {
    if (++entries > limits.max_entries) {
        return std::unexpected(
            Error{ErrorCode::resource_limit,
                  "archive has more than " + std::to_string(limits.max_entries) + " entries"});
    }
    return {};
}

std::expected<void, Error> Run::count_bytes(std::uint64_t n) {
    if (limits.max_output_bytes &&
        n > *limits.max_output_bytes - std::min(written, *limits.max_output_bytes)) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "extraction would write more than " +
                                         std::to_string(*limits.max_output_bytes) + " bytes"});
    }
    written += n;
    return {};
}

std::expected<std::vector<std::string>, Error> components_for(const std::string &path, Run &run) {
    const auto shown = [&] { return path.empty() ? std::string{"(no name)"} : path; };
    const auto decoded = internal::unicode::decode_utf8(path);
    if (!decoded) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "file name does not decode: " + shown()});
    }
    for (const auto c : *decoded) {
        // U+FFFD: a code unit that did not convert, or a name that did not decode in the
        // encoding used; U+EF80..U+EFFF: 7-Zip's escapes for bytes that are not UTF-8 (a pax
        // path or 7z name that is not UTF-8, which those formats do not allow).
        if (c == 0xFFFD || (c >= 0xEF80 && c <= 0xEFFF)) {
            return std::unexpected(Error{
                ErrorCode::unsafe_path,
                run.legacy_names ? "file name does not decode as " +
                                       std::string{foreign_name_encoding_label(*run.legacy_names)} +
                                       " (choose another name encoding): " + shown()
                                 : "file name is not UTF-8: " + shown()});
        }
    }
    if (!path.empty() && path.front() == '/') {
        run.stripped_root = true;
    }
    auto out = split(*decoded);
    if (std::ranges::find(out, "..") != out.end()) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "archive path leaves the target: " + shown()});
    }
    if (out.empty()) {
        return out;
    }
    const auto joined = join(out);
    PathLimits limits;
    limits.max_entries = std::max<std::size_t>(run.limits.max_entries, 1);
    if (auto r = validate_archive_path(joined, limits); !r) {
        return std::unexpected(Error{r.error().code, r.error().message + ": " + shown()});
    }
    return out;
}

std::expected<void, Error> append(Run &run, Writing &w, std::span<const std::byte> data) {
    if (w.declared &&
        data.size() > *w.declared - std::min(w.session.bytes_written(), *w.declared)) {
        return std::unexpected(malformed("an entry holds more data than its recorded size"));
    }
    if (auto r = run.count_bytes(data.size()); !r) {
        return r;
    }
    auto r = w.session.append(data);
    if (r && run.progress != nullptr) {
        run.progress->working(&w, w.path, w.session.bytes_written(), w.declared.value_or(0));
        if (run.counting_output) {
            run.progress->add(data.size());
        }
    }
    return r;
}

std::expected<void, Error> finish_file(Run &run, Writing &w) {
    if (w.modified) {
        if (auto r = w.session.set_modified_time(*w.modified); !r) {
            return r;
        }
    }
    if (w.executable) {
        if (auto r = w.session.set_executable(true); !r) {
            return r;
        }
    }
    if (const auto zone = run.tree->zone_identifier(); !zone.empty()) {
        if (auto r = w.session.set_zone_identifier(zone); !r) {
            return r;
        }
    }
    const auto id = w.session.identity();
    const auto size = w.session.bytes_written();
    const auto crc = w.session.checksum();
    if (auto r = w.session.commit(size, run.stop); !r) {
        return r;
    }
    run.tree->committed(w.node, id, size, crc, w.executable);
    ++run.summary.files;
    run.summary.bytes += size;
    if (run.progress != nullptr) {
        run.progress->add(0, 1);
        run.progress->finished(&w);
    }
    return {};
}
} // namespace seedarc::experimental::foreign
