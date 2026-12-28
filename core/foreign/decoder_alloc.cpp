// SPDX-License-Identifier: GPL-3.0-or-later
// The capped allocators that 7-Zip patch 0007 gives the foreign decoders; see decoder_alloc.hpp.
// Built into the seedarc_7zip library, next to the code that refers to these names.
#include "decoder_alloc.hpp"

#include "Alloc.h"

#include <algorithm>
#include <atomic>
#include <limits>
#include <mutex>
#include <new>
#include <unordered_map>

namespace {
using seedarc::experimental::foreign::RefusedBy;
constexpr auto unlimited = std::numeric_limits<std::uint64_t>::max();
std::atomic<std::uint64_t> block_cap{unlimited};
std::atomic<std::uint64_t> total_cap{unlimited};
seedarc::experimental::foreign::RefusalLog stray;
thread_local seedarc::experimental::foreign::RefusalLog *own = nullptr;

// The blocks handed out and their sizes: the allocator's free gets no size. Decoders allocate a
// few large buffers per stream or block, so a lock per call costs nothing measurable.
std::mutex held_lock;
std::unordered_map<void *, std::uint64_t> held;
std::uint64_t held_bytes = 0; // includes reservations whose allocation is under way

void note_refusal(std::uint64_t size, RefusedBy by) {
    auto &log = own != nullptr ? *own : stray;
    log.last_size.store(size, std::memory_order_relaxed);
    log.last_by.store(by, std::memory_order_relaxed);
    log.count.fetch_add(1, std::memory_order_release);
}

template <const ISzAlloc *Base> void *capped_alloc(ISzAllocPtr, size_t size) {
    const auto bytes = static_cast<std::uint64_t>(size);
    if (bytes > block_cap.load(std::memory_order_relaxed)) {
        note_refusal(bytes, RefusedBy::block);
        return nullptr; // the decoder reports SZ_ERROR_MEM / E_OUTOFMEMORY
    }
    {
        const std::scoped_lock lock(held_lock);
        const auto cap = total_cap.load(std::memory_order_relaxed);
        if (bytes > cap - std::min(held_bytes, cap)) {
            note_refusal(bytes, RefusedBy::total);
            return nullptr;
        }
        held_bytes += bytes; // reserved before the (possibly slow) allocation
    }
    void *address = ISzAlloc_Alloc(Base, size);
    const std::scoped_lock lock(held_lock);
    if (address == nullptr) {
        held_bytes -= bytes;
        return nullptr;
    }
    try {
        held.emplace(address, bytes);
    } catch (const std::bad_alloc &) {
        held_bytes -= bytes;
        ISzAlloc_Free(Base, address);
        return nullptr;
    }
    return address;
}

template <const ISzAlloc *Base> void capped_free(ISzAllocPtr, void *address) {
    if (address == nullptr) {
        return;
    }
    {
        const std::scoped_lock lock(held_lock);
        if (const auto it = held.find(address); it != held.end()) {
            held_bytes -= it->second;
            held.erase(it);
        }
    }
    ISzAlloc_Free(Base, address);
}
} // namespace

// Patch 0010 declares it in 7zIn.cpp: may the header being read take `total` bytes in all?
extern bool SeedArc_AllowHeaderMemory(unsigned long long total) noexcept {
    if (total <= block_cap.load(std::memory_order_relaxed)) {
        return true;
    }
    note_refusal(total, RefusedBy::header);
    return false;
}

// Global names, as patch 0007 declares them in the 7-Zip decoder sources.
extern const ISzAlloc g_SeedArc_DecAlloc = {capped_alloc<&g_Alloc>, capped_free<&g_Alloc>};
extern const ISzAlloc g_SeedArc_DecMidAlloc = {capped_alloc<&g_MidAlloc>, capped_free<&g_MidAlloc>};
extern const ISzAlloc g_SeedArc_DecBigAlloc = {capped_alloc<&g_BigAlloc>, capped_free<&g_BigAlloc>};
extern const ISzAlloc g_SeedArc_DecAlignedAlloc = {capped_alloc<&g_AlignedAlloc>,
                                                   capped_free<&g_AlignedAlloc>};

namespace seedarc::experimental::foreign {
void set_decoder_memory_limit(std::uint64_t block, std::uint64_t total) noexcept {
    // The decoders add a little bookkeeping to the declared size (LZMA: 128 bytes), so a dictionary
    // exactly at the limit still passes.
    constexpr std::uint64_t slack = 4096;
    block_cap.store(block > unlimited - slack ? unlimited : block + slack,
                    std::memory_order_relaxed);
    total_cap.store(total, std::memory_order_relaxed);
}

RefusalScope::RefusalScope(RefusalLog *log) noexcept : before_(own) { own = log; }
RefusalScope::~RefusalScope() { own = before_; }
RefusalLog *refusal_log() noexcept { return own; }

DecoderRefusals decoder_refusals(const RefusalLog *log) noexcept {
    const auto &from = log != nullptr ? *log : stray;
    DecoderRefusals r;
    r.count = from.count.load(std::memory_order_acquire);
    r.last_size = from.last_size.load(std::memory_order_relaxed);
    r.last_by = from.last_by.load(std::memory_order_relaxed);
    return r;
}

std::uint64_t decoder_memory_in_use() noexcept {
    const std::scoped_lock lock(held_lock);
    return held_bytes;
}
} // namespace seedarc::experimental::foreign
