// SPDX-License-Identifier: GPL-3.0-or-later
// Research tool (DEV-073, kindprobe-store-r0 section 5.3): read-only KindProbe directory scanner.
// Links libseedarc and uses seedarc::experimental::kind::builtin_ruleset() so every scan runs the
// exact C++23 matcher (no Python reimplementation). Emits one JSONL record per regular file:
// path, size, format, container, payload, limited, facts, ruleset_id (or error on read failure).
// Never modifies input files and never follows symlinks, junctions, or reparse points.
//
// Usage:
//   seedarc_kind_scan <root> [--label <L>] [--exclude <rel>]... [--exclude-file <path>]
//                     [--exclude-substr <text>]... [--exclude-suffix <ext>]...
//                     [--out <path>] [--summary]
#include "seedarc/kind_probe.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <variant>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
namespace kind = seedarc::experimental::kind;

std::string to_utf8(const fs::path &p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char *>(u.data()), u.size()};
}

std::string ascii_lower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : ch);
    }
    return out;
}

std::string normalize_rel(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char ch : raw) {
        out.push_back(ch == '\\' ? '/' : ch);
    }
    while (out.starts_with("./")) {
        out.erase(0, 2);
    }
    while (!out.empty() && out.front() == '/') {
        out.erase(out.begin());
    }
    while (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

std::string json_string(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (const char raw : value) {
        const auto c = static_cast<unsigned char>(raw);
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20U) {
                constexpr char hex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(hex[c >> 4U]);
                out.push_back(hex[c & 0x0fU]);
            } else {
                out.push_back(raw);
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string json_opt_string(const std::optional<std::string> &value) {
    return value ? json_string(*value) : std::string{"null"};
}

void append_facts_json(std::string &out, const std::vector<kind::Fact> &facts) {
    out.push_back('{');
    for (std::size_t i = 0; i < facts.size(); ++i) {
        if (i != 0) {
            out.push_back(',');
        }
        out += json_string(facts[i].name);
        out.push_back(':');
        if (std::holds_alternative<std::monostate>(facts[i].value)) {
            out += "null";
        } else if (const auto *n = std::get_if<std::uint64_t>(&facts[i].value)) {
            out += std::to_string(*n);
        } else {
            out += json_string(std::get<std::string>(facts[i].value));
        }
    }
    out.push_back('}');
}

#ifdef _WIN32
fs::path to_extended_path(const fs::path &p) {
    std::error_code ec;
    fs::path abs = fs::absolute(p, ec);
    if (ec) {
        abs = p;
    }
    const std::wstring norm = abs.lexically_normal().native();
    if (norm.starts_with(L"\\\\?\\")) {
        return fs::path{norm};
    }
    if (norm.starts_with(L"\\\\")) {
        return fs::path{L"\\\\?\\UNC\\" + norm.substr(2)};
    }
    return fs::path{L"\\\\?\\" + norm};
}

class ReadOnlyFile {
  public:
    ReadOnlyFile() = default;
    ~ReadOnlyFile() { close(); }
    ReadOnlyFile(const ReadOnlyFile &) = delete;
    ReadOnlyFile &operator=(const ReadOnlyFile &) = delete;

    std::expected<std::uint64_t, std::string> open(const fs::path &path) {
        close();
        const fs::path ext = to_extended_path(path);
        const DWORD attrs = GetFileAttributesW(ext.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            return std::unexpected{"cannot stat file"};
        }
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            return std::unexpected{"not a regular file"};
        }
        handle_ = CreateFileW(
            ext.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            return std::unexpected{"cannot open file"};
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle_, &info)) {
            close();
            return std::unexpected{"cannot query file info"};
        }
        if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            close();
            return std::unexpected{"not a regular file"};
        }
        size_ = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32U) |
                static_cast<std::uint64_t>(info.nFileSizeLow);
        return size_;
    }

    bool read_exact(std::uint64_t offset, std::span<std::byte> out) const {
        if (handle_ == INVALID_HANDLE_VALUE) {
            return false;
        }
        if (offset > size_ || out.size() > size_ - offset) {
            return false;
        }
        if (out.empty()) {
            return true;
        }
        if (offset > static_cast<std::uint64_t>((std::numeric_limits<LONGLONG>::max)())) {
            return false;
        }
        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(offset);
        if (!SetFilePointerEx(handle_, pos, nullptr, FILE_BEGIN)) {
            return false;
        }
        std::size_t done = 0;
        while (done < out.size()) {
            const std::size_t remaining = out.size() - done;
            constexpr std::size_t max_chunk = 0x40000000U;
            const DWORD want = static_cast<DWORD>((std::min)(remaining, max_chunk));
            DWORD got = 0;
            if (!ReadFile(handle_, out.data() + done, want, &got, nullptr) || got == 0) {
                return false;
            }
            done += static_cast<std::size_t>(got);
        }
        return true;
    }

  private:
    void close() noexcept {
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
        size_ = 0;
    }

    HANDLE handle_ = INVALID_HANDLE_VALUE;
    std::uint64_t size_ = 0;
};
#else
fs::path to_extended_path(const fs::path &p) { return p; }

class ReadOnlyFile {
  public:
    ReadOnlyFile() = default;
    ~ReadOnlyFile() { close(); }
    ReadOnlyFile(const ReadOnlyFile &) = delete;
    ReadOnlyFile &operator=(const ReadOnlyFile &) = delete;

    std::expected<std::uint64_t, std::string> open(const fs::path &path) {
        close();
        fd_ = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW);
        if (fd_ < 0) {
            return std::unexpected{"cannot open file"};
        }
        struct stat st{};
        if (::fstat(fd_, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
            close();
            return std::unexpected{"not a regular file"};
        }
        size_ = static_cast<std::uint64_t>(st.st_size);
        return size_;
    }

    bool read_exact(std::uint64_t offset, std::span<std::byte> out) const {
        if (fd_ < 0 || offset > size_ || out.size() > size_ - offset) {
            return false;
        }
        if (out.empty()) {
            return true;
        }
        std::size_t done = 0;
        while (done < out.size()) {
            const std::uint64_t cur = offset + done;
            if (cur > static_cast<std::uint64_t>((std::numeric_limits<off_t>::max)())) {
                return false;
            }
            const ssize_t got =
                ::pread(fd_, out.data() + done, out.size() - done, static_cast<off_t>(cur));
            if (got <= 0) {
                return false;
            }
            done += static_cast<std::size_t>(got);
        }
        return true;
    }

  private:
    void close() noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        size_ = 0;
    }

    int fd_ = -1;
    std::uint64_t size_ = 0;
};
#endif

struct Filters {
    std::unordered_set<std::string> exact_lower;
    std::vector<std::string> substr_lower;
    std::vector<std::string> suffix_lower;

    void add_exact(std::string_view rel) {
        const std::string norm = normalize_rel(rel);
        if (!norm.empty()) {
            exact_lower.insert(ascii_lower(norm));
        }
    }

    void add_substr(std::string_view text) {
        if (!text.empty()) {
            substr_lower.push_back(ascii_lower(text));
        }
    }

    void add_suffix(std::string_view ext) {
        if (!ext.empty()) {
            suffix_lower.push_back(ascii_lower(ext));
        }
    }

    bool is_excluded(std::string_view rel, bool is_file) const {
        const std::string low = ascii_lower(rel);
        if (exact_lower.contains(low)) {
            return true;
        }
        for (const auto &sub : substr_lower) {
            if (low.find(sub) != std::string::npos) {
                return true;
            }
        }
        if (is_file) {
            for (const auto &suf : suffix_lower) {
                if (low.ends_with(suf)) {
                    return true;
                }
            }
        }
        return false;
    }
};

struct Stats {
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::uint64_t errors = 0;
    std::uint64_t skipped_excluded = 0;
    std::uint64_t skipped_non_regular = 0;
};

struct Scratch {
    std::vector<std::byte> head;
    std::vector<std::byte> tail;
    std::string line;
};

void emit_error(std::ostream &out, std::string_view rel, std::uint64_t size,
                std::string_view message, std::string_view ruleset_id, std::string &line) {
    line.clear();
    line += "{\"path\":";
    line += json_string(rel);
    line += ",\"size\":";
    line += std::to_string(size);
    line += ",\"error\":";
    line += json_string(message);
    line += ",\"ruleset_id\":";
    line += json_string(ruleset_id);
    line += "}\n";
    out.write(line.data(), static_cast<std::streamsize>(line.size()));
}

void scan_file(const fs::path &path, std::string_view rel, const kind::Ruleset &rules,
               std::ostream &out, Stats &stats, Scratch &scratch) {
    ReadOnlyFile file;
    const auto opened = file.open(path);
    if (!opened) {
        ++stats.errors;
        emit_error(out, rel, 0, opened.error(), rules.ruleset_id(), scratch.line);
        return;
    }
    const std::uint64_t size = *opened;
    const auto &budget = rules.budget();
    const std::size_t head_len = static_cast<std::size_t>((std::min)(size, budget.head));
    const std::size_t tail_len = static_cast<std::size_t>((std::min)(size, budget.tail));

    scratch.head.resize(head_len);
    if (head_len > 0 && !file.read_exact(0, scratch.head)) {
        ++stats.errors;
        emit_error(out, rel, size, "head read failed", rules.ruleset_id(), scratch.line);
        return;
    }

    std::span<const std::byte> tail_span;
    if (size <= budget.head) {
        tail_span = std::span<const std::byte>{scratch.head}.subspan(head_len - tail_len, tail_len);
    } else {
        scratch.tail.resize(tail_len);
        if (tail_len > 0 && !file.read_exact(size - tail_len, scratch.tail)) {
            ++stats.errors;
            emit_error(out, rel, size, "tail read failed", rules.ruleset_id(), scratch.line);
            return;
        }
        tail_span = scratch.tail;
    }

    kind::Input input;
    input.head = scratch.head;
    input.tail = tail_span;
    input.size = size;
    input.read_at = [&file](std::uint64_t offset, std::span<std::byte> buf) {
        return file.read_exact(offset, buf);
    };

    const auto probed = rules.probe(input);
    if (!probed) {
        ++stats.errors;
        emit_error(out, rel, size, probed.error().message, rules.ruleset_id(), scratch.line);
        return;
    }

    ++stats.files;
    stats.bytes += size;

    scratch.line.clear();
    scratch.line += "{\"path\":";
    scratch.line += json_string(rel);
    scratch.line += ",\"size\":";
    scratch.line += std::to_string(size);
    scratch.line += ",\"format\":";
    scratch.line += json_opt_string(probed->format);
    scratch.line += ",\"container\":";
    scratch.line += json_opt_string(probed->container);
    scratch.line += ",\"payload\":";
    scratch.line += json_string(kind::payload_name(probed->payload));
    scratch.line += ",\"limited\":";
    scratch.line += probed->limited ? "true" : "false";
    scratch.line += ",\"facts\":";
    append_facts_json(scratch.line, probed->facts);
    scratch.line += ",\"ruleset_id\":";
    scratch.line += json_string(rules.ruleset_id());
    scratch.line += "}\n";
    out.write(scratch.line.data(), static_cast<std::streamsize>(scratch.line.size()));
}

enum class EntryKind { regular, directory, skip, error };

EntryKind classify_path(const fs::path &path) {
#ifdef _WIN32
    const fs::path ext = to_extended_path(path);
    const DWORD attrs = GetFileAttributesW(ext.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return EntryKind::error;
    }
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return EntryKind::skip;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return EntryKind::directory;
    }
    return EntryKind::regular;
#else
    std::error_code ec;
    const auto st = fs::symlink_status(path, ec);
    if (ec) {
        return EntryKind::error;
    }
    if (fs::is_symlink(st)) {
        return EntryKind::skip;
    }
    if (fs::is_directory(st)) {
        return EntryKind::directory;
    }
    if (fs::is_regular_file(st)) {
        return EntryKind::regular;
    }
    return EntryKind::skip;
#endif
}

bool load_exclude_file(const fs::path &path, Filters &filters) {
    std::ifstream in{to_extended_path(path), std::ios::binary};
    if (!in) {
        return false;
    }
    std::string line;
    bool first = true;
    while (std::getline(in, line)) {
        if (first && line.starts_with("\xef\xbb\xbf")) {
            line.erase(0, 3);
        }
        first = false;
        while (!line.empty() &&
               (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        std::size_t start = 0;
        while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) {
            ++start;
        }
        const std::string_view trimmed = std::string_view{line}.substr(start);
        if (trimmed.empty() || trimmed.starts_with('#')) {
            continue;
        }
        filters.add_exact(trimmed);
    }
    return !in.bad();
}

int usage() {
    std::cerr << "usage: seedarc_kind_scan <root> [--label <L>] [--exclude <rel>]... "
                 "[--exclude-file <path>] [--exclude-substr <text>]... "
                 "[--exclude-suffix <ext>]... [--out <path>] [--summary]\n";
    return 2;
}

int run(const std::vector<std::string> &args, const std::vector<fs::path> &paths) {
    std::optional<fs::path> root;
    std::optional<fs::path> out_path;
    std::string label;
    bool print_summary = false;
    Filters filters;

    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view a = args[i];
        if (a == "--summary") {
            print_summary = true;
        } else if (a == "--label" && i + 1 < args.size()) {
            label = normalize_rel(args[++i]);
        } else if (a == "--exclude" && i + 1 < args.size()) {
            filters.add_exact(args[++i]);
        } else if (a == "--exclude-file" && i + 1 < args.size()) {
            if (!load_exclude_file(paths[++i], filters)) {
                std::cerr << "cannot read exclude file: " << args[i] << '\n';
                return 2;
            }
        } else if (a == "--exclude-substr" && i + 1 < args.size()) {
            filters.add_substr(args[++i]);
        } else if (a == "--exclude-suffix" && i + 1 < args.size()) {
            filters.add_suffix(args[++i]);
        } else if (a == "--out" && i + 1 < args.size()) {
            out_path = paths[++i];
        } else if (!a.starts_with("-") && !root) {
            root = paths[i];
        } else {
            return usage();
        }
    }
    if (!root) {
        return usage();
    }

    const auto &rules = kind::builtin_ruleset();
    if (!rules) {
        std::cerr << "builtin ruleset failed: " << rules.error().message << '\n';
        return 1;
    }

    const EntryKind root_kind = classify_path(*root);
    if (root_kind == EntryKind::error || root_kind == EntryKind::skip) {
        std::cerr << "root is not an accessible regular file or directory\n";
        return 2;
    }

    std::ofstream file_out;
    std::ostream *out = &std::cout;
    if (out_path) {
        file_out.open(to_extended_path(*out_path), std::ios::binary | std::ios::trunc);
        if (!file_out) {
            std::cerr << "cannot open output file\n";
            return 1;
        }
        out = &file_out;
    }

    const auto t0 = std::chrono::steady_clock::now();
    Stats stats;
    Scratch scratch;
    scratch.head.reserve(static_cast<std::size_t>(rules->budget().head));
    scratch.tail.reserve(static_cast<std::size_t>(rules->budget().tail));
    scratch.line.reserve(512);

    if (root_kind == EntryKind::regular) {
        const std::string name = to_utf8(root->filename());
        const std::string rel = label.empty() ? name : (label + "/" + name);
        if (filters.is_excluded(rel, true)) {
            ++stats.skipped_excluded;
        } else {
            scan_file(*root, rel, *rules, *out, stats, scratch);
        }
    } else {
        struct DirFrame {
            fs::path path;
            std::string rel;
        };
        std::vector<DirFrame> stack;
        stack.push_back({*root, label});

        while (!stack.empty()) {
            DirFrame cur = std::move(stack.back());
            stack.pop_back();

            std::error_code ec;
            fs::directory_iterator it{to_extended_path(cur.path), ec};
            if (ec) {
                ++stats.errors;
                emit_error(*out, cur.rel.empty() ? "." : cur.rel, 0, "cannot list directory",
                           rules->ruleset_id(), scratch.line);
                continue;
            }

            struct Child {
                fs::path path;
                std::string rel;
                EntryKind kind;
            };
            std::vector<Child> children;
            for (const auto end = fs::directory_iterator{}; it != end; it.increment(ec)) {
                if (ec) {
                    ++stats.errors;
                    emit_error(*out, cur.rel.empty() ? "." : cur.rel, 0,
                               "directory iteration error", rules->ruleset_id(), scratch.line);
                    break;
                }
                const fs::path child_path = cur.path / it->path().filename();
                const std::string name = to_utf8(it->path().filename());
                std::string rel = cur.rel.empty() ? name : (cur.rel + "/" + name);
                const EntryKind ck = classify_path(child_path);
                if (ck == EntryKind::skip) {
                    ++stats.skipped_non_regular;
                    continue;
                }
                if (ck == EntryKind::error) {
                    ++stats.errors;
                    emit_error(*out, rel, 0, "cannot stat entry", rules->ruleset_id(),
                               scratch.line);
                    continue;
                }
                if (filters.is_excluded(rel, ck == EntryKind::regular)) {
                    ++stats.skipped_excluded;
                    continue;
                }
                children.push_back({child_path, std::move(rel), ck});
            }

            std::sort(children.begin(), children.end(),
                      [](const Child &a, const Child &b) { return a.rel < b.rel; });

            std::vector<DirFrame> subdirs;
            for (auto &child : children) {
                if (child.kind == EntryKind::regular) {
                    scan_file(child.path, child.rel, *rules, *out, stats, scratch);
                } else if (child.kind == EntryKind::directory) {
                    subdirs.push_back({std::move(child.path), std::move(child.rel)});
                }
            }
            for (auto rit = subdirs.rbegin(); rit != subdirs.rend(); ++rit) {
                stack.push_back(std::move(*rit));
            }
        }
    }

    out->flush();
    if (!(*out)) {
        std::cerr << "output write failed\n";
        return 1;
    }

    const auto wall_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    if (print_summary) {
        std::cerr << "{\"files\":" << stats.files << ",\"bytes\":" << stats.bytes
                  << ",\"errors\":" << stats.errors
                  << ",\"skipped_excluded\":" << stats.skipped_excluded
                  << ",\"skipped_non_regular\":" << stats.skipped_non_regular
                  << ",\"wall_ms\":" << wall_ms
                  << ",\"ruleset_id\":" << json_string(rules->ruleset_id()) << "}\n";
    }
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    std::ios::sync_with_stdio(false);
    std::vector<std::string> args;
    std::vector<fs::path> paths;
#ifdef _WIN32
    int count = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == nullptr) {
        return 1;
    }
    args.reserve(static_cast<std::size_t>(count));
    paths.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        paths.emplace_back(wide[i]);
        args.push_back(to_utf8(paths.back()));
    }
    LocalFree(wide);
    (void)argc;
    (void)argv;
#else
    args.reserve(static_cast<std::size_t>(argc));
    paths.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        args.emplace_back(argv[i]);
        paths.emplace_back(argv[i]);
    }
#endif
    return run(args, paths);
}
