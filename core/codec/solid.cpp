// SPDX-License-Identifier: GPL-3.0-or-later
// Solid frames (solid.hpp). Moved from codec/dictionary.cpp in the port plan's P1; the encoder
// and decoder code is unchanged, so the frames are byte for byte the same.
#include "codec/solid.hpp"

#include "codec/codec.hpp"

#include <lzma.h>
#define ZSTD_STATIC_LINKING_ONLY // ZSTD_sizeof_CCtx with stable buffers (solid_encoder_memory)
#include <zstd.h>
#include <zstd_errors.h>

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <utility>

namespace seedarc::experimental::codec {
namespace {
Error corrupt(std::string what) {
    return {ErrorCode::integrity_error, "corrupt solid frame: " + std::move(what)};
}
bool zstd_ok(std::size_t result) noexcept { return ZSTD_isError(result) == 0; }

// Same rule as the block adapter in codec.cpp (kept local so that file is unchanged).
int window_log_for(std::uint64_t size) noexcept {
    int log = 10;
    while (log < 31 && (std::uint64_t{1} << log) < size) {
        ++log;
    }
    return log;
}

struct CCtxDeleter {
    void operator()(ZSTD_CCtx *c) const noexcept { ZSTD_freeCCtx(c); }
};
struct DCtxDeleter {
    void operator()(ZSTD_DCtx *c) const noexcept { ZSTD_freeDCtx(c); }
};
} // namespace

std::expected<std::vector<std::byte>, Error> compress_solid(std::span<const std::byte> input,
                                                            std::uint32_t level) {
    if (input.empty() || input.size() > max_solid_bytes || !valid_block_codec(zstd_id, level)) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid solid input or level"});
    }
    std::unique_ptr<ZSTD_CCtx, CCtxDeleter> context{ZSTD_createCCtx()};
    if (!context) {
        return std::unexpected(Error{ErrorCode::resource_limit, "cannot create zstd context"});
    }
    const auto window =
        std::min<int>(static_cast<int>(max_solid_window_log), window_log_for(input.size()));
    if (!zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel,
                                        static_cast<int>(level))) ||
        !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_windowLog, window)) ||
        !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_checksumFlag, 0)) ||
        !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_contentSizeFlag, 1)) ||
        !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_nbWorkers, 0))) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot configure zstd encoder"});
    }
    std::vector<std::byte> out(ZSTD_compressBound(input.size()));
    const auto result =
        ZSTD_compress2(context.get(), out.data(), out.size(), input.data(), input.size());
    context.reset(); // before shrink_to_fit copies the result, as in compress_lzma2_sdk
    if (!zstd_ok(result)) {
        if (ZSTD_getErrorCode(result) == ZSTD_error_memory_allocation) { // as LZMA2 (REV-002 4.1)
            return std::unexpected(Error{ErrorCode::resource_limit, "zstd encoder out of memory"});
        }
        return std::unexpected(Error{ErrorCode::io_error, std::string{"zstd compression failed: "} +
                                                              ZSTD_getErrorName(result)});
    }
    out.resize(result);
    // The buffer was the bound, zero-filled and so resident; a frame waiting in the delivery
    // window or the write-time decode check should hold only its own bytes (REV-002 4.1 item 1).
    out.shrink_to_fit();
    return out;
}

std::expected<void, Error> decompress_solid(std::span<const std::byte> frame,
                                            std::span<std::byte> output) {
    if (frame.empty() || output.empty() || output.size() > max_solid_bytes) {
        return std::unexpected(corrupt("empty or oversized solid frame"));
    }
    // Review 2026-12-14 R1: single-shot decoding ignores ZSTD_d_windowLogMax (zstd applies it
    // to streaming only) and, depending on the build, accepts legacy frame formats. So the
    // header is checked here: a current zstd frame (its magic number, not skippable, not
    // legacy) whose window is at most 2^max_solid_window_log, as the writer makes them.
    ZSTD_frameHeader header{};
    if (ZSTD_getFrameHeader(&header, frame.data(), frame.size()) != 0 ||
        header.frameType != ZSTD_frame) {
        return std::unexpected(corrupt("not a zstd frame"));
    }
    if (header.windowSize > (std::uint64_t{1} << max_solid_window_log)) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "zstd solid frame window is too large"});
    }
    const auto size = ZSTD_findFrameCompressedSize(frame.data(), frame.size());
    if (!zstd_ok(size) || size != frame.size()) {
        return std::unexpected(corrupt("not exactly one zstd frame"));
    }
    const auto content = ZSTD_getFrameContentSize(frame.data(), frame.size());
    if (content == ZSTD_CONTENTSIZE_UNKNOWN || content == ZSTD_CONTENTSIZE_ERROR ||
        content != output.size()) {
        return std::unexpected(corrupt("zstd frame content size mismatch"));
    }
    if (ZSTD_getDictID_fromFrame(frame.data(), frame.size()) != 0) {
        return std::unexpected(corrupt("solid frame must not use a dictionary"));
    }
    const std::unique_ptr<ZSTD_DCtx, DCtxDeleter> context{ZSTD_createDCtx()};
    if (!context || !zstd_ok(ZSTD_DCtx_setParameter(context.get(), ZSTD_d_windowLogMax,
                                                    static_cast<int>(max_solid_window_log)))) {
        return std::unexpected(Error{ErrorCode::resource_limit, "cannot create zstd decoder"});
    }
    const auto result = ZSTD_decompressDCtx(context.get(), output.data(), output.size(),
                                            frame.data(), frame.size());
    if (!zstd_ok(result)) {
        if (ZSTD_getErrorCode(result) == ZSTD_error_frameParameter_windowTooLarge ||
            ZSTD_getErrorCode(result) == ZSTD_error_memory_allocation) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "zstd solid frame needs too much memory"});
        }
        return std::unexpected(corrupt(ZSTD_getErrorName(result)));
    }
    if (result != output.size()) {
        return std::unexpected(corrupt("zstd output size mismatch"));
    }
    return {};
}

std::expected<std::size_t, Error> decompress_solid_prefix(std::span<const std::byte> prefix,
                                                          std::span<std::byte> output) {
    if (prefix.empty() || output.empty() || output.size() > max_solid_bytes) {
        return std::unexpected(corrupt("empty or oversized solid frame"));
    }
    const std::unique_ptr<ZSTD_DCtx, DCtxDeleter> context{ZSTD_createDCtx()};
    if (!context || !zstd_ok(ZSTD_DCtx_setParameter(context.get(), ZSTD_d_windowLogMax,
                                                    static_cast<int>(max_solid_window_log)))) {
        return std::unexpected(Error{ErrorCode::resource_limit, "cannot create zstd decoder"});
    }
    ZSTD_inBuffer in{prefix.data(), prefix.size(), 0};
    ZSTD_outBuffer out{output.data(), output.size(), 0};
    while (in.pos < in.size && out.pos < out.size) {
        const auto before_in = in.pos, before_out = out.pos;
        const auto result = ZSTD_decompressStream(context.get(), &out, &in);
        if (!zstd_ok(result)) {
            if (ZSTD_getErrorCode(result) == ZSTD_error_frameParameter_windowTooLarge ||
                ZSTD_getErrorCode(result) == ZSTD_error_memory_allocation) {
                return std::unexpected(
                    Error{ErrorCode::resource_limit, "zstd solid frame needs too much memory"});
            }
            return std::unexpected(corrupt(ZSTD_getErrorName(result)));
        }
        if (result == 0 || (in.pos == before_in && out.pos == before_out)) {
            break; // frame complete, or no progress possible with this input
        }
    }
    return out.pos;
}

std::uint32_t solid_lzma2_dictionary(std::size_t size) noexcept {
    return static_cast<std::uint32_t>(
        std::clamp<std::size_t>(size, LZMA_DICT_SIZE_MIN, max_solid_bytes));
}

std::uint64_t lzma2_frame_bound(std::size_t size) noexcept {
    return std::uint64_t{lzma_block_buffer_bound(size)} + (std::uint64_t{1} << 20);
}

namespace {
// Raw LZMA2 decoder filter chain for `size` output bytes, with the memory check of codec.cpp.
// `dictionary`: 0 for one that covers the whole output.
std::expected<void, Error> lzma2_solid_filters(std::size_t size, lzma_options_lzma &options,
                                               std::array<lzma_filter, 2> &filters,
                                               std::uint32_t dictionary = 0) {
    options = {};
    options.dict_size = solid_lzma2_dictionary(size);
    if (dictionary != 0) {
        options.dict_size =
            std::clamp<std::uint32_t>(dictionary, LZMA_DICT_SIZE_MIN, options.dict_size);
    }
    filters = {{{LZMA_FILTER_LZMA2, &options}, {LZMA_VLI_UNKNOWN, nullptr}}};
    const auto memory = lzma_raw_decoder_memusage(filters.data());
    if (memory == UINT64_MAX || memory > std::uint64_t{options.dict_size} + (1U << 20)) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "LZMA2 frame needs too much memory"});
    }
    return {};
}
// About 50 ms of the slowest data.
constexpr std::size_t stop_check_bytes = std::size_t{1} << 20;
struct LzmaStreamEnd {
    lzma_stream *stream;
    ~LzmaStreamEnd() { lzma_end(stream); }
};
} // namespace

bool valid_solid_codec(std::uint32_t codec, std::uint32_t level) noexcept {
    return (codec == solid_zstd && valid_block_codec(zstd_id, level)) ||
           (codec == solid_lzma2 && valid_block_codec(lzma2_id, level));
}

bool valid_solid_dictionary(std::uint32_t codec, std::uint32_t dict_size) noexcept {
    return dict_size == 0 || (codec == solid_lzma2 && dict_size >= LZMA_DICT_SIZE_MIN &&
                              dict_size <= max_solid_bytes);
}

namespace {
// The LZMA2 encoder options compress_solid_codec uses for `size` input bytes.
std::expected<lzma_options_lzma, Error> lzma2_encoder_options(std::uint32_t level, bool extreme,
                                                              std::uint32_t dict_size,
                                                              std::size_t size) {
    lzma_options_lzma options{};
    if (lzma_lzma_preset(&options, level | (extreme ? LZMA_PRESET_EXTREME : 0U)) != 0) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid LZMA2 preset"});
    }
    if (dict_size != 0) {
        options.dict_size = dict_size;
    }
    options.dict_size = (std::min)(options.dict_size, solid_lzma2_dictionary(size));
    return options;
}
} // namespace

std::expected<std::vector<std::byte>, Error>
compress_solid_codec(std::uint32_t codec, std::uint32_t level, std::span<const std::byte> input,
                     bool extreme, std::uint32_t dict_size) {
    if (!valid_solid_codec(codec, level) || (extreme && codec != solid_lzma2) ||
        !valid_solid_dictionary(codec, dict_size) || input.empty() ||
        input.size() > max_solid_bytes) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid solid codec or input"});
    }
    if (codec == solid_zstd) {
        return compress_solid(input, level);
    }
    auto options = lzma2_encoder_options(level, extreme, dict_size, input.size());
    if (!options) {
        return std::unexpected(options.error());
    }
    const std::array<lzma_filter, 2> filters{
        {{LZMA_FILTER_LZMA2, &*options}, {LZMA_VLI_UNKNOWN, nullptr}}};
    std::vector<std::byte> out(static_cast<std::size_t>(lzma2_frame_bound(input.size())));
    std::size_t written = 0;
    const auto result = lzma_raw_buffer_encode(
        filters.data(), nullptr, reinterpret_cast<const std::uint8_t *>(input.data()), input.size(),
        reinterpret_cast<std::uint8_t *>(out.data()), &written, out.size());
    if (result == LZMA_MEM_ERROR || result == LZMA_MEMLIMIT_ERROR) {
        return std::unexpected(Error{ErrorCode::resource_limit, "LZMA2 encoder out of memory"});
    }
    if (result != LZMA_OK) {
        return std::unexpected(
            Error{ErrorCode::io_error, "LZMA2 solid compression failed: code " +
                                           std::to_string(static_cast<int>(result))});
    }
    out.resize(written);
    // The buffer was the bound, zero-filled and so resident; a frame waiting in the delivery
    // window or the write-time decode check should hold only its own bytes (REV-002 4.1 item 1).
    out.shrink_to_fit();
    return out;
}

std::expected<std::uint64_t, Error> solid_encoder_memory(std::uint32_t codec, std::uint32_t level,
                                                         std::uint64_t input_size, bool extreme,
                                                         std::uint32_t dict_size) {
    if (!valid_solid_codec(codec, level) || (extreme && codec != solid_lzma2) ||
        !valid_solid_dictionary(codec, dict_size) || input_size == 0 ||
        input_size > max_solid_bytes) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid solid codec or input"});
    }
    const auto size = static_cast<std::size_t>(input_size);
    if (codec == solid_zstd) {
        // ZSTD_estimateCCtxSize_usingCCtxParams cannot be used: it does not resolve zstd's
        // automatic long-distance matching (on for btopt+ with a 2^27 window), and with LDM set
        // explicitly it divides by its unadjusted LDM parameters (zstd 1.5.7: integer divide by
        // zero). Instead a context with compress_solid's exact parameters is initialised for
        // `size` bytes with stable buffers, as ZSTD_compress2 runs, and its size is read back.
        const std::unique_ptr<ZSTD_CCtx, CCtxDeleter> context{ZSTD_createCCtx()};
        if (!context) {
            return std::unexpected(Error{ErrorCode::resource_limit, "cannot create zstd context"});
        }
        const auto window =
            std::min<int>(static_cast<int>(max_solid_window_log), window_log_for(input_size));
        // Measured (REV-002 4.1 item 5, WSL, zstd 1.5.7): at most about 80 ms and 150 MB resident
        // for level 19 and a 1 GiB frame, once per pack; kept rather than an estimate that
        // trips the divide by zero above.
        std::array<std::byte, 64> sink{};
        ZSTD_outBuffer out{sink.data(), sink.size(), 0};
        ZSTD_inBuffer in{sink.data(), 0, 0};
        if (!zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel,
                                            static_cast<int>(level))) ||
            !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_windowLog, window)) ||
            !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_checksumFlag, 0)) ||
            !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_contentSizeFlag, 1)) ||
            !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_nbWorkers, 0)) ||
            !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_stableInBuffer, 1)) ||
            !zstd_ok(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_stableOutBuffer, 1)) ||
            !zstd_ok(ZSTD_CCtx_setPledgedSrcSize(context.get(), input_size))) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot size the zstd encoder"});
        }
        if (const auto init = ZSTD_compressStream2(context.get(), &out, &in, ZSTD_e_flush); // init
            !zstd_ok(init)) {
            return std::unexpected(
                ZSTD_getErrorCode(init) == ZSTD_error_memory_allocation
                    ? Error{ErrorCode::resource_limit, "zstd encoder out of memory"}
                    : Error{ErrorCode::io_error, "cannot size the zstd encoder"});
        }
        return std::uint64_t{ZSTD_sizeof_CCtx(context.get())} + ZSTD_compressBound(size);
    }
    auto options = lzma2_encoder_options(level, extreme, dict_size, size);
    if (!options) {
        return std::unexpected(options.error());
    }
    const std::array<lzma_filter, 2> filters{
        {{LZMA_FILTER_LZMA2, &*options}, {LZMA_VLI_UNKNOWN, nullptr}}};
    const auto state = lzma_raw_encoder_memusage(filters.data());
    if (state == UINT64_MAX) {
        return std::unexpected(Error{ErrorCode::io_error, "LZMA2 memory estimate failed"});
    }
    return state + lzma2_frame_bound(size);
}

std::uint32_t solid_frame_dictionary(std::uint32_t codec, std::uint32_t level, bool extreme,
                                     std::uint32_t dict_size, std::size_t size) noexcept {
    if (!valid_solid_codec(codec, level) || size == 0 || size > max_solid_bytes) {
        return 0;
    }
    if (codec == solid_zstd) {
        return std::uint32_t{1} << std::min(max_solid_window_log,
                                            static_cast<unsigned>(window_log_for(size)));
    }
    lzma_options_lzma options{};
    if (lzma_lzma_preset(&options, level | (extreme ? LZMA_PRESET_EXTREME : 0U)) != 0) {
        return 0;
    }
    return std::min(dict_size != 0 ? dict_size : options.dict_size, solid_lzma2_dictionary(size));
}

std::expected<std::uint64_t, Error>
solid_decoder_memory(std::uint32_t codec, std::uint64_t output_size, std::uint32_t dictionary) {
    if ((codec != solid_zstd && codec != solid_lzma2) || output_size == 0 ||
        output_size > max_solid_bytes) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid solid codec or size"});
    }
    const auto size = static_cast<std::size_t>(output_size);
    if (codec == solid_zstd) {
        return output_size + ZSTD_compressBound(size) + ZSTD_estimateDCtxSize();
    }
    lzma_options_lzma options{};
    std::array<lzma_filter, 2> filters{};
    if (auto ok = lzma2_solid_filters(size, options, filters, dictionary); !ok) {
        return std::unexpected(ok.error());
    }
    // The bound of both encoders' frames (compress_solid_codec, compress_lzma2_sdk).
    return output_size + lzma2_frame_bound(size) + lzma_raw_decoder_memusage(filters.data());
}

std::expected<void, Error>
decompress_solid_codec(std::uint32_t codec, std::span<const std::byte> frame,
                       std::span<std::byte> output, const std::stop_token &stop,
                       std::uint32_t dictionary, const DecodeWatch &watch) {
    if (codec == solid_zstd) {
        ZSTD_frameHeader header{};
        if (dictionary != 0 && ZSTD_getFrameHeader(&header, frame.data(), frame.size()) == 0 &&
            header.windowSize > dictionary) {
            return std::unexpected(corrupt("the frame needs a larger window than recorded"));
        }
        return decompress_solid(frame, output);
    }
    if (codec != solid_lzma2) {
        return std::unexpected(corrupt("unknown solid codec"));
    }
    if (frame.empty() || output.empty() || output.size() > max_solid_bytes) {
        return std::unexpected(corrupt("empty or oversized solid frame"));
    }
    lzma_options_lzma options{};
    std::array<lzma_filter, 2> filters{};
    if (auto ok = lzma2_solid_filters(output.size(), options, filters, dictionary); !ok) {
        return ok;
    }
    lzma_stream stream = LZMA_STREAM_INIT;
    if (lzma_raw_decoder(&stream, filters.data()) != LZMA_OK) {
        return std::unexpected(Error{ErrorCode::resource_limit, "cannot create LZMA2 decoder"});
    }
    const LzmaStreamEnd end{&stream};
    stream.next_in = reinterpret_cast<const std::uint8_t *>(frame.data());
    stream.avail_in = frame.size();
    stream.next_out = reinterpret_cast<std::uint8_t *>(output.data());
    // The output is given out in steps, to look for a stop between them.
    std::size_t left = output.size();
    auto result = LZMA_OK;
    while (result == LZMA_OK) {
        if (stop.stop_requested()) {
            return std::unexpected(Error{ErrorCode::cancelled, "decoding cancelled"});
        }
        const auto step = std::min(left, stop_check_bytes);
        stream.avail_out = step;
        const auto before_in = stream.avail_in;
        result = lzma_code(&stream, LZMA_RUN);
        const auto produced = step - stream.avail_out;
        left -= produced;
        if (watch) {
            watch(output.size() - left);
        }
        if (produced == 0 && stream.avail_in == before_in) {
            break; // no progress possible: truncated, or more data than the output holds
        }
    }
    if (result == LZMA_MEM_ERROR || result == LZMA_MEMLIMIT_ERROR) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "LZMA2 frame needs too much memory"});
    }
    // The end marker must be reached, with the whole frame used and the output full.
    if (result != LZMA_STREAM_END || stream.avail_in != 0 || left != 0) {
        return std::unexpected(corrupt("LZMA2 solid frame is invalid, truncated or has trailing "
                                       "bytes (code " +
                                       std::to_string(static_cast<int>(result)) + ")"));
    }
    return {};
}

std::expected<std::size_t, Error> decompress_solid_prefix_codec(std::uint32_t codec,
                                                                std::span<const std::byte> prefix,
                                                                std::span<std::byte> output,
                                                                const std::stop_token &stop) {
    if (codec == solid_zstd) {
        return decompress_solid_prefix(prefix, output);
    }
    if (codec != solid_lzma2) {
        return std::unexpected(corrupt("unknown solid codec"));
    }
    if (prefix.empty() || output.empty() || output.size() > max_solid_bytes) {
        return std::unexpected(corrupt("empty or oversized solid frame"));
    }
    lzma_options_lzma options{};
    std::array<lzma_filter, 2> filters{};
    if (auto ok = lzma2_solid_filters(output.size(), options, filters); !ok) {
        return std::unexpected(ok.error());
    }
    lzma_stream stream = LZMA_STREAM_INIT;
    if (lzma_raw_decoder(&stream, filters.data()) != LZMA_OK) {
        return std::unexpected(Error{ErrorCode::resource_limit, "cannot create LZMA2 decoder"});
    }
    const LzmaStreamEnd end{&stream};
    stream.next_in = reinterpret_cast<const std::uint8_t *>(prefix.data());
    stream.next_out = reinterpret_cast<std::uint8_t *>(output.data());
    stream.avail_out = output.size();
    auto left = prefix.size();
    while ((stream.avail_in > 0 || left > 0) && stream.avail_out > 0) {
        if (stream.avail_in == 0) {
            if (stop.stop_requested()) {
                return std::unexpected(Error{ErrorCode::cancelled, "decoding cancelled"});
            }
            stream.avail_in = std::min(left, stop_check_bytes);
            left -= stream.avail_in;
        }
        const auto before_in = stream.avail_in, before_out = stream.avail_out;
        const auto result = lzma_code(&stream, LZMA_RUN);
        if (result == LZMA_STREAM_END) {
            break;
        }
        if (result == LZMA_MEM_ERROR || result == LZMA_MEMLIMIT_ERROR) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "LZMA2 frame needs too much memory"});
        }
        if (result != LZMA_OK) {
            return std::unexpected(corrupt("LZMA2 solid frame is invalid (code " +
                                           std::to_string(static_cast<int>(result)) + ")"));
        }
        if (stream.avail_in == before_in && stream.avail_out == before_out) {
            break; // no progress possible with this input
        }
    }
    return output.size() - stream.avail_out;
}
} // namespace seedarc::experimental::codec
