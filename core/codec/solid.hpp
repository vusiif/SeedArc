// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Solid frames (ADR-0006, ADR-0007, ADR-0011): one compressed stream over a whole frame of
// concatenated file data, Zstandard or raw LZMA2. Part of the internal codec boundary (ADR-0003):
// no zstd / liblzma header or error code escapes it. Not installed and not a public API.
// Promoted from codec::research in the port plan's P1 (docs/core-port-plan.md); the bytes are
// unchanged. The LZMA SDK encoder for the same frame form is in lzma_sdk.hpp.

#include "seedarc/error.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <span>
#include <stop_token>
#include <vector>

namespace seedarc::experimental::codec {
// Zstandard frames: window min(27, ceil(log2(size))), content size recorded, no dictionary, no
// checksum. Decoding refuses larger windows, several frames, trailing bytes and a content size
// that differs from output.size().
inline constexpr unsigned max_solid_window_log = 27;
inline constexpr std::size_t max_solid_bytes = std::size_t{1} << 30;

// Solid codec values of the recipe: solid_zstd (levels 1-19) and solid_lzma2 (one raw LZMA2
// stream, liblzma preset 0-9, end marker required). Decoding needs no recorded parameters: the
// LZMA2 dictionary is sized to the output, which bounds every match distance, and memory is
// checked before allocation.
inline constexpr std::uint32_t solid_zstd = 0;
inline constexpr std::uint32_t solid_lzma2 = 1;
[[nodiscard]] bool valid_solid_codec(std::uint32_t codec, std::uint32_t level) noexcept;
// `dict_size` (LZMA2 only, ADR-0011): 0 keeps the preset's dictionary; otherwise
// LZMA_DICT_SIZE_MIN..max_solid_bytes. Encoder-only, and capped at the input size.
[[nodiscard]] bool valid_solid_dictionary(std::uint32_t codec, std::uint32_t dict_size) noexcept;
// The LZMA2 dictionary that covers every match distance of `size` decoded bytes: what the
// decoder uses, and the cap on every encoder's dictionary.
[[nodiscard]] std::uint32_t solid_lzma2_dictionary(std::size_t size) noexcept;
// The bytes a decoder must be able to look back in the frame an encoder with these settings makes
// of `size` bytes: LZMA2, the dictionary compress_solid_codec and compress_lzma2_sdk both use;
// Zstandard, the window. Format version 2 records it per frame (ADR-0030). 0: invalid settings.
[[nodiscard]] std::uint32_t solid_frame_dictionary(std::uint32_t codec, std::uint32_t level,
                                                   bool extreme, std::uint32_t dict_size,
                                                   std::size_t size) noexcept;

// Output bytes that hold any raw LZMA2 stream liblzma's encoder makes of `size` bytes
// (<= max_solid_bytes). lzma_block_buffer_bound alone does not: it counts one 3-byte header per
// 64 KiB, but the encoder ends a chunk once it has 64 KiB - 4097 compressed bytes, which is about
// 60.5 KiB of random data, so from about 23 MiB on the headers did not fit. A stored chunk adds 3
// bytes; one that compressed is smaller than its input, so adds less than its 6-byte header and
// covers over 61 000 bytes. No LZMA symbol costs more than 64 bits per input byte (a coded bit at
// most 6.05), so a chunk that is not the last covers over 7 KiB: under 450 KiB of headers for
// max_solid_bytes, and 1 MiB is enough. compress_lzma2_sdk leaves the same room.
[[nodiscard]] std::uint64_t lzma2_frame_bound(std::size_t size) noexcept;

// The Zstandard frame by itself (solid_zstd at `level`).
[[nodiscard]] std::expected<std::vector<std::byte>, Error>
compress_solid(std::span<const std::byte> input, std::uint32_t level);
[[nodiscard]] std::expected<void, Error> decompress_solid(std::span<const std::byte> frame,
                                                          std::span<std::byte> output);

// One frame by codec. `extreme` (LZMA2 only, ADR-0007) adds LZMA_PRESET_EXTREME: an encoder-only
// search option, the frame decodes with decompress_solid_codec unchanged. A stop (ErrorCode::
// cancelled) is looked for within an LZMA2 frame, which can take many seconds; a Zstandard frame
// is decoded in one go. `dictionary`: 0, or what solid_frame_dictionary gave; a frame that looks
// back further is then refused, and the LZMA2 decoder allocates no more than that.
[[nodiscard]] std::expected<std::vector<std::byte>, Error>
compress_solid_codec(std::uint32_t codec, std::uint32_t level, std::span<const std::byte> input,
                     bool extreme = false, std::uint32_t dict_size = 0);
// `watch`, when set, is called on the calling thread between the steps of an LZMA2 frame with the
// bytes decoded so far; it must not throw.
using DecodeWatch = std::function<void(std::uint64_t decoded)>;
[[nodiscard]] std::expected<void, Error>
decompress_solid_codec(std::uint32_t codec, std::span<const std::byte> frame,
                       std::span<std::byte> output, const std::stop_token &stop = {},
                       std::uint32_t dictionary = 0, const DecodeWatch &watch = {});

// DEV-039: bytes one compress_solid_codec call over `input_size` bytes allocates besides the
// input itself: the library's own encoder-state estimate for exactly the parameters that call
// uses, plus the output buffer, which is zero-filled and so resident. For worker-count budgets;
// not a hard limit.
[[nodiscard]] std::expected<std::uint64_t, Error>
solid_encoder_memory(std::uint32_t codec, std::uint32_t level, std::uint64_t input_size,
                     bool extreme = false, std::uint32_t dict_size = 0);

// ADR-0013 amendment 2: bytes decoding one frame of `output_size` bytes holds at once, at worst:
// the output, the frame read whole at its largest possible stored size (incompressible data), and
// the decoder state (LZMA2: a dictionary of the output size, solid_lzma2_dictionary; Zstandard:
// one context, decoding straight into the output). The same for every recipe of the codec: the
// decoder needs no recorded parameters. For the decode-memory constraint; not a hard limit.
// `dictionary` as in decompress_solid_codec.
[[nodiscard]] std::expected<std::uint64_t, Error>
solid_decoder_memory(std::uint32_t codec, std::uint64_t output_size, std::uint32_t dictionary = 0);

// Partial recovery (DEV-017): streams a possibly truncated frame (`prefix` is its first bytes)
// into `output` and returns how many leading bytes were produced. Same limits as the full
// decoders; never writes past output.size(); stops when `output` is full, the stream ends or no
// progress is possible. The produced bytes carry no checksum of their own: callers verify every
// file they cut out of them.
[[nodiscard]] std::expected<std::size_t, Error>
decompress_solid_prefix(std::span<const std::byte> prefix, std::span<std::byte> output);
[[nodiscard]] std::expected<std::size_t, Error>
decompress_solid_prefix_codec(std::uint32_t codec, std::span<const std::byte> prefix,
                              std::span<std::byte> output, const std::stop_token &stop = {});
} // namespace seedarc::experimental::codec
