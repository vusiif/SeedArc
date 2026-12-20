// SPDX-License-Identifier: GPL-3.0-or-later
// The capped allocators that 7-Zip patch 0007 gives the foreign decoders; see decoder_alloc.hpp.
// Built into the seedarc_7zip library, next to the code that refers to these names.
#include "decoder_alloc.hpp"

#include "Alloc.h"

#include <atomic>
#include <limits>

namespace {
std::atomic<std::uint64_t> cap{std::numeric_limits<std::uint64_t>::max()};
std::atomic<std::uint64_t> refused{0};
std::atomic<std::uint64_t> refused_size{0};

template <const ISzAlloc *Base> void *capped_alloc(ISzAllocPtr, size_t size) {
    if (static_cast<std::uint64_t>(size) > cap.load(std::memory_order_relaxed)) {
        refused_size.store(size, std::memory_order_relaxed);
        refused.fetch_add(1, std::memory_order_release);
        return nullptr; // the decoder reports SZ_ERROR_MEM / E_OUTOFMEMORY
    }
    return ISzAlloc_Alloc(Base, size);
}

template <const ISzAlloc *Base> void capped_free(ISzAllocPtr, void *address) {
    ISzAlloc_Free(Base, address);
}
} // namespace

// Global names, as patch 0007 declares them in the 7-Zip decoder sources.
extern const ISzAlloc g_SeedArc_DecAlloc = {capped_alloc<&g_Alloc>, capped_free<&g_Alloc>};
extern const ISzAlloc g_SeedArc_DecMidAlloc = {capped_alloc<&g_MidAlloc>, capped_free<&g_MidAlloc>};
extern const ISzAlloc g_SeedArc_DecBigAlloc = {capped_alloc<&g_BigAlloc>, capped_free<&g_BigAlloc>};
extern const ISzAlloc g_SeedArc_DecAlignedAlloc = {capped_alloc<&g_AlignedAlloc>,
                                                   capped_free<&g_AlignedAlloc>};

namespace seedarc::experimental::foreign {
void set_decoder_memory_limit(std::uint64_t bytes) noexcept {
    // The decoders add a little bookkeeping to the declared size (LZMA: 128 bytes), so a dictionary
    // exactly at the limit still passes.
    constexpr std::uint64_t slack = 4096;
    const auto most = std::numeric_limits<std::uint64_t>::max();
    cap.store(bytes > most - slack ? most : bytes + slack, std::memory_order_relaxed);
}

DecoderRefusals decoder_refusals() noexcept {
    DecoderRefusals r;
    r.count = refused.load(std::memory_order_acquire);
    r.last_size = refused_size.load(std::memory_order_relaxed);
    return r;
}
} // namespace seedarc::experimental::foreign
