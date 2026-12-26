// SPDX-License-Identifier: GPL-3.0-or-later
// Memory that runs out while a compressed stream is read or written on two threads: the operation
// ends with an error and leaves nothing behind, whichever large allocation fails. Arguments: the
// fixtures of tests/foreign, a work directory.
#include "seedarc/foreign_archive.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <new>
#include <string>

namespace {
// The large allocation of this thread that fails, counted down; 0: none does. Small ones never do:
// 7-Zip ends the process when some of its own fail (CHandler::SetProperties is noexcept).
constexpr std::size_t large = 4096;
thread_local long countdown = 0;

void *allocate(std::size_t size) {
    if (size >= large && countdown > 0 && --countdown == 0) {
        throw std::bad_alloc{};
    }
    if (void *p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc{};
}
} // namespace

void *operator new(std::size_t size) { return allocate(size); }
void *operator new[](std::size_t size) { return allocate(size); }
// The library's own may be a sanitizer's, whose memory is not from malloc.
void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
    try {
        return allocate(size);
    } catch (const std::bad_alloc &) {
        return nullptr;
    }
}
void *operator new[](std::size_t size, const std::nothrow_t &tag) noexcept {
    return operator new(size, tag);
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

namespace {
namespace fs = std::filesystem;
using namespace seedarc::experimental;

// Runs `operation` with its first, second, ... allocation failing until one run needs no more.
bool every_failure(const char *name, const fs::path &work,
                   const std::function<bool(const fs::path &)> &operation) {
    const fs::path out = work / "out";
    long failed = 0;
    bool clean = true;
    for (long n = 1; n < 100'000; ++n) {
        countdown = n;
        bool done = false;
        try {
            done = operation(out);
        } catch (const std::bad_alloc &) { // passed on by a caller outside the stream
        }
        const bool reached = countdown == 0;
        countdown = 0;
        if (!done) {
            ++failed;
            if (!fs::is_empty(work)) {
                std::cerr << "FAIL: " << name << " left something behind, allocation " << n << '\n';
                for (const auto &e : fs::recursive_directory_iterator(work)) {
                    std::cerr << "  " << e.path().string() << '\n';
                }
                fs::remove_all(work);
                fs::create_directories(work);
                clean = false;
            }
        }
        fs::remove_all(out);
        if (!reached) {
            std::cout << name << ": " << n - 1 << " allocations, " << failed << " runs failed\n";
            return clean && done && failed > 0;
        }
    }
    std::cerr << "FAIL: " << name << " never ends\n";
    return false;
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        return 2;
    }
    const fs::path fixtures = argv[1];
    const fs::path base = argv[2];
    fs::remove_all(base);
    const fs::path work = base / "work";
    fs::create_directories(work);
    const fs::path input = base / "input.txt";
    std::ofstream(input, std::ios::binary) << std::string(100'000, 'x');

    bool ok = every_failure("extract tar.gz", work, [&](const fs::path &out) {
        return extract_foreign_archive(fixtures / "tree.tar.gz", out).has_value();
    });
    ok = every_failure("list tar.gz", work,
                       [&](const fs::path &) {
                           return list_foreign_archive(fixtures / "tree.tar.gz").has_value();
                       }) &&
         ok;
    for (const auto format : {ForeignFormat::gzip, ForeignFormat::zstd}) {
        ForeignCreateOptions options;
        options.format = {format, ForeignFormat::tar};
        options.tier = "fastest";
        ok = every_failure(format == ForeignFormat::gzip ? "create tar.gz" : "create tar.zst", work,
                           [&](const fs::path &out) {
                               const fs::path inputs[] = {input};
                               return create_foreign_archive(inputs, out, options).has_value();
                           }) &&
             ok;
    }
    fs::remove_all(base);
    return ok ? 0 : 1;
}
