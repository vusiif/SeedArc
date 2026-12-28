// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Shared by the seedarc_solid_tests sources (REF-002): the failure count, small helpers, the
// directory-tree helpers and the test groups that main() calls.
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/decode.hpp"
#include "solid/encode.hpp"
#include "solid/recipe.hpp"
#include "test_fixture.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace solid_test {
using seedarc::ErrorCode;
using namespace seedarc::experimental;
namespace fs = std::filesystem;

inline int failures = 0;

// Member by member: GCC's -Wmissing-field-initializers flags aggregate initialisation that leaves
// out members, designated or not, and PackOptions grows.
inline PackOptions pack_options(std::string recipe, std::optional<unsigned> jobs) {
    PackOptions options;
    options.recipe = std::move(recipe);
    options.jobs = jobs;
    return options;
}

inline void check(bool condition, const std::string &description) {
    if (!condition) {
        std::cerr << "FAIL: " << description << '\n';
        ++failures;
    }
}

template <class T>
void check_code(const std::expected<T, seedarc::Error> &result, ErrorCode code,
                const std::string &description) {
    if (result || result.error().code != code) {
        std::cerr << "FAIL: " << description << " (got "
                  << (result ? std::string{"success"} : result.error().message) << ")\n";
        ++failures;
    }
}

inline fs::path u8path(std::string_view utf8) {
    return fs::path{std::u8string{utf8.begin(), utf8.end()}};
}

// A file that cannot be opened reads as empty, so the comparison that uses it fails; the line
// below says which file and why, instead of leaving a bare content mismatch.
inline std::vector<char> read_all(const fs::path &path) {
    errno = 0;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        const int code = errno;
        std::cerr << "NOTE: cannot open " << path.filename().string() << " (errno " << code << ": "
                  << std::generic_category().message(code) << ")\n";
    }
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

inline void write_all(const fs::path &path, const std::vector<char> &bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

inline std::vector<char> text(std::string_view line, std::size_t times) {
    std::vector<char> out;
    for (std::size_t i = 0; i < times; ++i) {
        const auto n = std::to_string(i);
        out.insert(out.end(), line.begin(), line.end());
        out.insert(out.end(), n.begin(), n.end());
        out.push_back('\n');
    }
    return out;
}

inline std::vector<char> noise(std::size_t size, std::uint64_t seed) {
    std::vector<char> out(size);
    for (auto &c : out) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        c = static_cast<char>(seed >> 56);
    }
    return out;
}

// `size` bytes of a repeated 4 KiB noise block, with the block index stamped into each block so
// that no two blocks are equal: large but cheap to compress, so tests of files above the 16 MiB
// frame limit stay fast under sanitizers.
inline std::vector<char> blocks(std::size_t size, std::uint64_t seed) {
    const auto unit = noise(4096, seed);
    std::vector<char> out(size);
    for (std::size_t at = 0; at < size; at += unit.size()) {
        const auto n = std::min(unit.size(), size - at);
        std::copy_n(unit.begin(), n, out.begin() + static_cast<std::ptrdiff_t>(at));
        const auto block = at / unit.size();
        for (std::size_t k = 0; k < 8 && k < n; ++k) {
            out[at + k] = static_cast<char>(block >> (8 * k));
        }
    }
    return out;
}

inline void put_le(std::vector<char> &b, std::size_t at, std::uint32_t v, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        b[at + i] = static_cast<char>((v >> (8 * i)) & 0xff);
    }
}

enum class Head {
    pe_x64,
    pe_i386,
    pe_arm64,
    elf_exec_x64,
    elf_dyn_i386,
    elf_rel_x64,
    elf_aarch64,
    macho_x64,
    macho_arm64,
    none
};

// ADR-0019 x86 samples, made here rather than kept as binaries (solid_filter_tests, splice).
// `size` bytes: noise with many E8 (call rel32) instructions to a few fixed targets, so the x86
// filter turns them into repeated absolute values; then the head of the given kind.
inline std::vector<char> x86_image(Head head, std::size_t size, std::uint64_t seed) {
    auto out = noise(size, seed);
    for (std::size_t at = 64; at + 5 <= size; at += 23) {
        const std::uint32_t target = 0x1000U * static_cast<std::uint32_t>(1 + (at / 23) % 5);
        out[at] = static_cast<char>(0xe8);
        put_le(out, at + 1, target - static_cast<std::uint32_t>(at + 5), 4);
    }
    const auto pe = [&](std::uint32_t machine) {
        out[0] = 'M';
        out[1] = 'Z';
        put_le(out, 0x3c, 0x80, 4);
        std::memcpy(out.data() + 0x80, "PE\0\0", 4);
        put_le(out, 0x84, machine, 2);
    };
    const auto elf = [&](std::uint32_t type, std::uint32_t machine) {
        std::memcpy(out.data(),
                    "\x7f"
                    "ELF",
                    4);
        put_le(out, 16, type, 2);
        put_le(out, 18, machine, 2);
    };
    const auto macho = [&](std::uint32_t cpu) {
        std::memcpy(out.data(), "\xcf\xfa\xed\xfe", 4);
        put_le(out, 4, cpu, 4);
    };
    switch (head) {
    case Head::pe_x64:
        pe(0x8664);
        break;
    case Head::pe_i386:
        pe(0x014c);
        break;
    case Head::pe_arm64:
        pe(0xaa64);
        break;
    case Head::elf_exec_x64:
        elf(2, 62);
        break;
    case Head::elf_dyn_i386:
        elf(3, 3);
        break;
    case Head::elf_rel_x64:
        elf(1, 62);
        break;
    case Head::elf_aarch64:
        elf(3, 183);
        break;
    case Head::macho_x64:
        macho(0x01000007);
        break;
    case Head::macho_arm64:
        macho(0x0100000c);
        break;
    case Head::none:
        out[0] = 'X';
        break;
    }
    return out;
}

// A small tree: duplicates, an empty file, non-ASCII names, incompressible data, three groups.
inline void make_tree(const fs::path &root) {
    const auto line = text("alpha beta gamma ", 400);
    write_all(root / "a" / "x.txt", line);
    write_all(root / "a" / "dup.txt", line);
    write_all(root / u8path("b/空.bin"), {});
    write_all(root / u8path("b/中文/深.txt"), text("中文 数据 ", 300));
    write_all(root / "c.dat", noise(100 * 1024, 7));
}

#if defined(_WIN32) || defined(__linux__)
// Relative path -> contents of every regular file below root; directories listed with a '/'.
// A name that is gone when opened is skipped: after a deletion some Windows hosts briefly list a
// foreign "<NAME>.tmp" that can never be opened (test_fixture.hpp, STATUS DEV-011); it was seen
// here as INNER.SARC.tmp after tree/inner.sarc was removed. A real file can always be opened.
inline std::map<std::string, std::vector<char>> snapshot(const fs::path &root) {
    std::map<std::string, std::vector<char>> out;
    for (const auto &e : fs::recursive_directory_iterator(root)) {
        if (test_fixture::vanished(e.path())) {
            continue;
        }
        const auto u = fs::relative(e.path(), root).generic_u8string();
        std::string name{reinterpret_cast<const char *>(u.data()), u.size()};
        if (e.is_directory()) {
            out[name + "/"];
        } else {
            out[name] = read_all(e.path());
        }
    }
    return out;
}

// Like check(got == want), but a mismatch names each differing entry with both sizes.
inline void check_same_tree(const std::map<std::string, std::vector<char>> &got,
                            const std::map<std::string, std::vector<char>> &want,
                            const std::string &description) {
    if (got == want) {
        return;
    }
    check(false, description);
    std::set<std::string> names;
    for (const auto *side : {&got, &want}) {
        for (const auto &entry : *side) {
            names.insert(entry.first);
        }
    }
    for (const auto &name : names) {
        const auto g = got.find(name);
        const auto w = want.find(name);
        if (g == got.end() || w == want.end() || g->second != w->second) {
            std::cerr << "  differs: " << name << " got "
                      << (g == got.end() ? std::string{"absent"}
                                         : std::to_string(g->second.size()) + " B")
                      << ", want "
                      << (w == want.end() ? std::string{"absent"}
                                          : std::to_string(w->second.size()) + " B")
                      << '\n';
        }
    }
}

inline bool leftovers(const fs::path &dir) {
    for (const auto &e : fs::directory_iterator(dir)) {
        if (e.path().filename().string().starts_with(".seedarc-")) {
            return true;
        }
    }
    return false;
}

void archive_tests(const fs::path &work);
// ADR-0019: the x86 filter rule, and archives when `work` is given.
void filter_tests(const fs::path *work);
// ADR-0022: mapping revision 6 KindProbe store routing and store_group = 0xff.
void store_tests(const fs::path &work);
void dedup_tests(const fs::path &work);
void deep_tests(const fs::path &work);
void split_tests(const fs::path &work);
void parallel_decode_tests(const fs::path &work);
void progress_tests(const fs::path &work);
void generation_tests(const fs::path &work);
// ADR-0020: splice and split.
void splice_tests(const fs::path &work);
// ADR-0021: remove files from an archive.
void remove_plan_tests();
void remove_tests(const fs::path &work);
// ADR-0030: format version 2.
void format_2_tests(const fs::path &work);
void photo_tests(const fs::path &work);            // solid_photo_tests.cpp (ADR-0038)
void move_2_tests(const fs::path &work);           // solid_move_2_tests.cpp
void name_taken_tests(const fs::path &work);       // solid_name_taken_tests.cpp
void append_in_place_tests(const fs::path &work);  // solid_append_in_place_tests.cpp
void salvage_tests(const fs::path &work);          // solid_salvage_tests.cpp
void volume_tests(const fs::path &work);           // solid_volume_tests.cpp
void recovery_tests(const fs::path &work);         // solid_recovery_tests.cpp
void encryption_tests(const fs::path &work);       // solid_encryption_tests.cpp
void encryption_write_tests(const fs::path &work); // solid_encryption_write_tests.cpp
void encryption_outer_tests(const fs::path &work); // solid_encryption_outer_tests.cpp
void write_encryption_seeds(const fs::path &dir);  // there too
void many_files_tests(const fs::path &work);
void input_file_tests(const fs::path &work);
void input_names_tests(const fs::path &work);
#endif
} // namespace solid_test
