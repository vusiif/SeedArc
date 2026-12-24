// SPDX-License-Identifier: GPL-3.0-or-later
// Caps on the memory 7-Zip's decoders may take (FMT-001, ADR-0023 D5).
//
// LZMA, LZMA2 (7z, zip, xz), zstd and PPMd decoders size their largest buffer from a value the
// archive declares: the dictionary, the window, the model. 7-Zip patch 0007 makes those decoders
// allocate through the allocators defined in decoder_alloc.cpp, which refuse any single block
// above one cap and any block that would take the bytes held by all of them together (every
// thread of a multithreaded LZMA2 / xz decoder has its own buffers) above a second cap, so a
// hostile archive cannot make us reserve gigabytes. Only the decoders of foreign archives use
// them: the SDK encoder of the recipes and liblzma (.sarc frames) do not.
#pragma once

#include <atomic>
#include <cstdint>

namespace seedarc::experimental::foreign {
// Sets the caps for every foreign decoder of the process: `block` (plus 4 KiB of decoder
// bookkeeping) for one allocation, `total` for all of them held at once. The last setting wins;
// every read passes its ForeignLimits.
void set_decoder_memory_limit(std::uint64_t block, std::uint64_t total) noexcept;

// How many allocations the caps have refused, the size of the last one, and whether that one was
// refused by the total (else by the block cap).
struct DecoderRefusals {
    std::uint64_t count = 0;
    std::uint64_t last_size = 0;
    bool last_by_total = false;
};

// Where refusals are noted. Several reads may run at once, and one must not take another's for its
// own: each read has a log, and its threads note there while a RefusalScope says so.
struct RefusalLog {
    std::atomic<std::uint64_t> count{0};
    std::atomic<std::uint64_t> last_size{0};
    std::atomic<bool> last_by_total{false};
};
class RefusalScope { // for the thread that makes it
  public:
    explicit RefusalScope(RefusalLog *log) noexcept;
    ~RefusalScope();
    RefusalScope(const RefusalScope &) = delete;
    RefusalScope &operator=(const RefusalScope &) = delete;

  private:
    RefusalLog *before_;
};
[[nodiscard]] RefusalLog *refusal_log() noexcept; // this thread's; null without a scope

// What `log` holds, null for the refusals on threads without one: 7-Zip's own, which its
// multithreaded LZMA2 and xz decoders start. Those cannot be told apart between reads.
[[nodiscard]] DecoderRefusals decoder_refusals(const RefusalLog *log) noexcept;

// The bytes the capped allocators hold right now (for tests).
[[nodiscard]] std::uint64_t decoder_memory_in_use() noexcept;
} // namespace seedarc::experimental::foreign
