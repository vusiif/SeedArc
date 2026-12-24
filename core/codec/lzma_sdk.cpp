// SPDX-License-Identifier: GPL-3.0-or-later
#include "codec/lzma_sdk.hpp"

#include "codec/solid.hpp"

#include <lzma.h>

extern "C" {
#include "Alloc.h"
#include "Lzma2Enc.h"
}

#include <algorithm>
#include <array>
#include <memory>
#include <string>

namespace seedarc::experimental::codec {
namespace {
// Fixed by the encoder value "SDK 26.06 mf2" (lzma_sdk.hpp): match finder in its own thread, one
// LZMA2 stream, one block thread.
constexpr int match_finder_threads = 2;

struct EncoderDeleter {
    void operator()(CLzma2Enc *p) const noexcept { Lzma2Enc_Destroy(p); }
};

// The SDK's progress interface (its first member, as the SDK's own thunks have it).
struct WatchProgress {
    ICompressProgress vt;
    const EncodeWatch *watch;
};
SRes report_progress(ICompressProgressPtr p, UInt64 in, UInt64) {
    const auto &self = *reinterpret_cast<const WatchProgress *>(p);
    // (UInt64)-1: not known
    return in == ~UInt64{0} || (*self.watch)(in) ? SZ_OK : SZ_ERROR_PROGRESS;
}

bool has_sdk_match_finder(lzma_match_finder mf) noexcept {
    return mf == LZMA_MF_HC4 || mf == LZMA_MF_BT2 || mf == LZMA_MF_BT3 || mf == LZMA_MF_BT4;
}

bool is_binary_tree(lzma_match_finder mf) noexcept {
    return mf == LZMA_MF_BT2 || mf == LZMA_MF_BT3 || mf == LZMA_MF_BT4;
}

// liblzma's settings for the preset, with the dictionary rule of compress_solid_codec.
std::expected<lzma_options_lzma, Error>
preset_options(std::uint32_t level, bool extreme, std::uint32_t dict_size, std::uint64_t size) {
    if (!valid_solid_codec(solid_lzma2, level) || !valid_solid_dictionary(solid_lzma2, dict_size) ||
        size == 0 || size > max_solid_bytes) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "invalid LZMA SDK level, dictionary or input"});
    }
    lzma_options_lzma options{};
    if (lzma_lzma_preset(&options, level | (extreme ? LZMA_PRESET_EXTREME : 0U)) != 0) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid LZMA2 preset"});
    }
    if (!has_sdk_match_finder(options.mf)) {
        return std::unexpected(
            Error{ErrorCode::unsupported_feature,
                  "the LZMA SDK has no equivalent of this preset's match finder"});
    }
    if (dict_size != 0) {
        options.dict_size = dict_size;
    }
    const auto cap = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(size, LZMA_DICT_SIZE_MIN, max_solid_bytes));
    options.dict_size = (std::min)(options.dict_size, cap);
    return options;
}
} // namespace

bool lzma2_sdk_supports(std::uint32_t level, bool extreme) noexcept {
    lzma_options_lzma options{};
    return valid_solid_codec(solid_lzma2, level) &&
           lzma_lzma_preset(&options, level | (extreme ? LZMA_PRESET_EXTREME : 0U)) == 0 &&
           has_sdk_match_finder(options.mf);
}

std::expected<std::vector<std::byte>, Error>
compress_lzma2_sdk(std::uint32_t level, bool extreme, std::uint32_t dict_size,
                   std::span<const std::byte> input, std::uint64_t block_bytes,
                   unsigned block_threads, const EncodeWatch &watch) {
    if (block_threads < 1 || block_threads > 16 || (block_bytes != 0 && block_bytes < (1U << 20))) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "invalid LZMA SDK block size or thread count"});
    }
    const auto options = preset_options(level, extreme, dict_size, input.size());
    if (!options) {
        return std::unexpected(options.error());
    }
    const bool bt = is_binary_tree(options->mf);
    CLzma2EncProps props;
    Lzma2EncProps_Init(&props);
    props.lzmaProps.level = static_cast<int>(level);
    props.lzmaProps.dictSize = options->dict_size;
    props.lzmaProps.lc = static_cast<int>(options->lc);
    props.lzmaProps.lp = static_cast<int>(options->lp);
    props.lzmaProps.pb = static_cast<int>(options->pb);
    props.lzmaProps.algo = options->mode == LZMA_MODE_FAST ? 0 : 1;
    props.lzmaProps.fb = static_cast<int>(options->nice_len);
    props.lzmaProps.btMode = bt ? 1 : 0;
    props.lzmaProps.numHashBytes = static_cast<int>(options->mf & 0x0F);
    // liblzma's depth 0 means automatic: 16 + nice / 2 for binary trees, 4 + nice / 4 for hash
    // chains.
    props.lzmaProps.mc = options->depth != 0
                             ? options->depth
                             : (bt ? 16 + options->nice_len / 2 : 4 + options->nice_len / 4);
    props.lzmaProps.numThreads = match_finder_threads;
    props.lzmaProps.reduceSize = input.size();
    // One block unless research asks for more (lzma_sdk.hpp); the block threads never change the
    // bytes.
    const bool blocks = block_bytes != 0 && block_bytes < input.size();
    const int threads = blocks ? static_cast<int>(block_threads) : 1;
    props.blockSize = blocks ? block_bytes : LZMA2_ENC_PROPS_BLOCK_SIZE_SOLID;
    props.numBlockThreads_Max = threads;
    props.numBlockThreads_Reduced = threads;
    props.numTotalThreads = match_finder_threads * threads;

    std::unique_ptr<CLzma2Enc, EncoderDeleter> encoder{Lzma2Enc_Create(&g_Alloc, &g_BigAlloc)};
    if (!encoder) {
        return std::unexpected(Error{ErrorCode::resource_limit, "LZMA SDK encoder out of memory"});
    }
    if (Lzma2Enc_SetProps(encoder.get(), &props) != SZ_OK) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "LZMA SDK rejected the settings"});
    }
    Lzma2Enc_SetDataSize(encoder.get(), input.size());
    // LZMA2 stores incompressible chunks raw; liblzma's block bound plus 1 MiB covers its framing.
    std::vector<std::byte> out(lzma_block_buffer_bound(input.size()) + (std::size_t{1} << 20));
    std::size_t written = out.size();
    WatchProgress progress{{report_progress}, &watch};
    const auto result = Lzma2Enc_Encode2(
        encoder.get(), nullptr, reinterpret_cast<Byte *>(out.data()), &written, nullptr,
        reinterpret_cast<const Byte *>(input.data()), input.size(), watch ? &progress.vt : nullptr);
    // Give back the match finder and dictionary before shrink_to_fit copies the result: with the
    // encoder alive, that copy raised the peak of single-frame tiers by one archive
    // (rev002-servers).
    encoder.reset();
    if (result == SZ_ERROR_PROGRESS && watch) {
        return std::unexpected(Error{ErrorCode::cancelled, "packing cancelled"});
    }
    if (result == SZ_ERROR_MEM) {
        return std::unexpected(Error{ErrorCode::resource_limit, "LZMA SDK encoder out of memory"});
    }
    if (result != SZ_OK || written > out.size()) {
        return std::unexpected(Error{ErrorCode::io_error, "LZMA SDK compression failed: code " +
                                                              std::to_string(result)});
    }
    out.resize(written);
    // The buffer was the bound, zero-filled and so resident; a frame waiting in the delivery
    // window or the write-time decode check should hold only its own bytes (REV-002 4.1 item 1).
    out.shrink_to_fit();
    return out;
}

std::expected<std::uint64_t, Error> lzma2_sdk_encoder_memory(std::uint32_t level, bool extreme,
                                                             std::uint32_t dict_size,
                                                             std::uint64_t input_size) {
    auto options = preset_options(level, extreme, dict_size, input_size);
    if (!options) {
        return std::unexpected(options.error());
    }
    const std::array<lzma_filter, 2> filters{
        {{LZMA_FILTER_LZMA2, &*options}, {LZMA_VLI_UNKNOWN, nullptr}}};
    const auto state = lzma_raw_encoder_memusage(filters.data());
    if (state == UINT64_MAX) {
        return std::unexpected(Error{ErrorCode::io_error, "LZMA2 memory estimate failed"});
    }
    return state + lzma_block_buffer_bound(static_cast<std::size_t>(input_size)) +
           (std::uint64_t{1} << 20);
}
} // namespace seedarc::experimental::codec
