// SPDX-License-Identifier: GPL-3.0-or-later
// A cap on the memory 7-Zip's decoders may take for one block (FMT-001, ADR-0023 D5).
//
// LZMA, LZMA2 (7z, zip, xz), zstd and PPMd decoders size their largest buffer from a value the
// archive declares: the dictionary, the window, the model. 7-Zip patch 0007 makes those decoders
// allocate through the allocators defined in decoder_alloc.cpp, which refuse any single block
// above the cap, so a hostile archive cannot make us reserve gigabytes. Only the decoders of
// foreign archives use them: the SDK encoder of the recipes and liblzma (.sarc frames) do not.
#pragma once

#include <cstdint>

namespace seedarc::experimental::foreign {
// Sets the cap (`bytes` plus 4 KiB of decoder bookkeeping) for every foreign decoder of the
// process. The last setting wins; every read passes its ForeignLimits::max_dictionary_bytes.
void set_decoder_memory_limit(std::uint64_t bytes) noexcept;

// How many allocations the cap has refused so far, and the size of the last one.
struct DecoderRefusals {
    std::uint64_t count = 0;
    std::uint64_t last_size = 0;
};
[[nodiscard]] DecoderRefusals decoder_refusals() noexcept;
} // namespace seedarc::experimental::foreign
