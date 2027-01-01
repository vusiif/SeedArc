// SPDX-License-Identifier: GPL-3.0-or-later
// Memory that runs out on a decoding thread of a .sarc archive: verify ends with an error, also
// when the error's own message finds no memory (REV-0101 L5: that ended the process). Argument: a
// work directory.
#include "seedarc/solid_archive.hpp"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <random>
#include <string>

namespace {
// The allocation off the main thread that fails, counted down; the `in_a_row` next ones of that
// thread fail with it. 0: none does.
std::atomic<long> countdown{0};
std::atomic<int> in_a_row{0};
std::atomic<bool> off_main_thread{false}; // set while threads other than the main one may fail
thread_local bool main_thread = false;
thread_local int still_failing = 0;

bool should_fail() noexcept {
    if (!off_main_thread.load(std::memory_order_relaxed) || main_thread) {
        return false;
    }
    if (still_failing > 0) {
        --still_failing;
        return true;
    }
    long current = countdown.load(std::memory_order_relaxed);
    while (current > 0) {
        if (countdown.compare_exchange_weak(current, current - 1, std::memory_order_acq_rel,
                                            std::memory_order_relaxed)) {
            if (current == 1) {
                still_failing = in_a_row.load(std::memory_order_relaxed);
            }
            return current == 1;
        }
    }
    return false;
}

void *allocate(std::size_t size) noexcept {
    return should_fail() ? nullptr : std::malloc(size == 0 ? 1 : size);
}
} // namespace

void *operator new(std::size_t size) {
    if (void *p = allocate(size)) {
        return p;
    }
    throw std::bad_alloc{};
}
void *operator new[](std::size_t size) { return operator new(size); }
// The library's own may be a sanitizer's, whose memory is not from malloc.
void *operator new(std::size_t size, const std::nothrow_t &) noexcept { return allocate(size); }
void *operator new[](std::size_t size, const std::nothrow_t &) noexcept { return allocate(size); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    using namespace seedarc::experimental;
    if (argc != 2) {
        return 2;
    }
    main_thread = true;
    const fs::path work = argv[1];
    fs::remove_all(work);
    fs::create_directories(work);
    const fs::path input = work / "a.txt";
    const fs::path first = work / "first.sarc";
    const fs::path archive = work / "a.sarc";
    std::minstd_rand random{1};
    const auto write = [&] {
        std::ofstream out(input, std::ios::binary);
        for (int i = 0; i < 20'000; ++i) {
            out.put(static_cast<char>('a' + random() % 8));
        }
    };
    PackOptions pack;
    pack.recipe = find_tier("medium").value().recipe;
    write();
    const bool packed = pack_tree(input, first, pack).has_value();
    write();
    pack.into = "more"; // the second of the two frames
    if (!packed || !append_tree(first, input, archive, pack)) {
        std::cerr << "FAIL: cannot make the archive\n";
        return 1;
    }
    VerifyOptions options;
    options.jobs = 2;
    const auto described = describe_archive(archive);
    if (!described || described->frames < 2) {
        std::cerr << "FAIL: the archive needs two frames to be decoded on threads\n";
        return 1;
    }
    bool ok = true;
    for (int more = 0; more < 4; ++more) {
        long failed = 0;
        for (long n = 1; n < 100'000; ++n) {
            in_a_row = more;
            countdown = n;
            off_main_thread = true;
            const auto result = verify_archive(archive, options);
            off_main_thread = false;
            const bool reached = countdown.exchange(0) == 0;
            if (!result) {
                ++failed;
                if (result.error().code != seedarc::ErrorCode::resource_limit) {
                    std::cerr << "FAIL: allocation " << n << ": " << result.error().message << '\n';
                    ok = false;
                }
            }
            if (!reached) {
                std::cout << 1 + more << " in a row: " << n - 1 << " allocations, " << failed
                          << " runs failed\n";
                ok = ok && result.has_value() && failed > 0;
                break;
            }
        }
    }
    std::error_code ignored;
    fs::remove_all(work, ignored);
    return ok ? 0 : 1;
}
