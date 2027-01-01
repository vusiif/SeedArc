// SPDX-License-Identifier: GPL-3.0-or-later
// Memory that runs out while a compressed stream is read or written on two threads: the operation
// ends with an error and leaves nothing behind, whichever large allocation fails. Arguments: the
// fixtures of tests/foreign, a work directory.
#include "seedarc/foreign_archive.hpp"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <new>
#include <string>
#include <utility>

#ifdef _WIN32
#include <malloc.h>
#endif

namespace {
// The large allocation across all threads that fails, counted down; 0: none does. Small ones never
// do: 7-Zip ends the process when some of its own fail (CHandler::SetProperties is noexcept).
constexpr std::size_t large = 4096;
std::atomic<long> countdown{0};

bool should_fail(std::size_t size) noexcept {
    if (size < large) {
        return false;
    }
    long current = countdown.load(std::memory_order_relaxed);
    while (current > 0) {
        if (countdown.compare_exchange_weak(current, current - 1, std::memory_order_acq_rel,
                                            std::memory_order_relaxed)) {
            return current == 1;
        }
    }
    return false;
}

void *allocate(std::size_t size) {
    if (should_fail(size)) {
        throw std::bad_alloc{};
    }
    if (void *p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc{};
}

void *allocate_aligned(std::size_t size, std::align_val_t alignment) {
    if (should_fail(size)) {
        throw std::bad_alloc{};
    }
    const auto align = static_cast<std::size_t>(alignment);
    const std::size_t actual = size == 0 ? align : size;
#ifdef _WIN32
    if (void *p = _aligned_malloc(actual, align)) {
        return p;
    }
#else
    const std::size_t rounded = ((actual + align - 1) / align) * align;
    if (void *p = std::aligned_alloc(align, rounded)) {
        return p;
    }
#endif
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
void *operator new(std::size_t size, std::align_val_t alignment) {
    return allocate_aligned(size, alignment);
}
void *operator new[](std::size_t size, std::align_val_t alignment) {
    return allocate_aligned(size, alignment);
}
void *operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    try {
        return allocate_aligned(size, alignment);
    } catch (const std::bad_alloc &) {
        return nullptr;
    }
}
void *operator new[](std::size_t size, std::align_val_t alignment,
                     const std::nothrow_t &tag) noexcept {
    return operator new(size, alignment, tag);
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }
void operator delete(void *p, std::align_val_t) noexcept {
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}
void operator delete[](void *p, std::align_val_t a) noexcept { operator delete(p, a); }
void operator delete(void *p, std::size_t, std::align_val_t a) noexcept { operator delete(p, a); }
void operator delete[](void *p, std::size_t, std::align_val_t a) noexcept { operator delete(p, a); }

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
        countdown.store(n, std::memory_order_release);
        bool done = false;
        try {
            done = operation(out);
        } catch (const std::bad_alloc &) {
            std::cerr << "FAIL: " << name << " let std::bad_alloc escape, allocation " << n << '\n';
            clean = false;
        }
        const bool reached = countdown.exchange(0, std::memory_order_acq_rel) == 0;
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
            std::cout << name << ": " << n - 1 << " allocations, " << failed << " runs failed"
                      << std::endl; // kept if a later run ends the process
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
    const fs::path many = base / "many"; // enough entries for lists of them to be large
    fs::create_directories(many);
    for (int i = 0; i < 200; ++i) {
        std::ofstream(many / (std::to_string(i) + ".txt"), std::ios::binary) << i;
    }

    bool ok = every_failure("extract tar.gz", work, [&](const fs::path &out) {
        return extract_foreign_archive(fixtures / "tree.tar.gz", out).has_value();
    });
    ok = every_failure("list tar.gz", work,
                       [&](const fs::path &) {
                           return list_foreign_archive(fixtures / "tree.tar.gz").has_value();
                       }) &&
         ok;
    const std::pair<const char *, ForeignLayers> created[] = {
        {"create tar.gz", {ForeignFormat::gzip, ForeignFormat::tar}},
        {"create tar.zst", {ForeignFormat::zstd, ForeignFormat::tar}},
        {"create zip", {ForeignFormat::zip, {}}},
        {"create 7z", {ForeignFormat::seven_zip, {}}}};
    for (const auto &[name, format] : created) {
        ForeignCreateOptions options;
        options.format = format;
        options.tier = "fastest";
        // 7-Zip's zip writer lets a failure on a thread of its own end the process (known, needs a
        // patch to 7-Zip); on one thread the error comes back.
        options.threads = 1;
        ok = every_failure(name, work,
                           [&](const fs::path &out) {
                               const fs::path inputs[] = {input, many};
                               return create_foreign_archive(inputs, out, options).has_value();
                           }) &&
             ok;
    }
    fs::remove_all(base);
    return ok ? 0 : 1;
}
