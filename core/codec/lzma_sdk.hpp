// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// LZMA2 encoder from the LZMA SDK 26.06 (7-Zip, public domain; third_party/lzma-sdk with the two
// SeedArc patches), ADR-0012. Part of the codec boundary in libseedarc since the port plan's P1
// (before that, research targets only). It writes a raw LZMA2 stream, the same frame form as
// compress_solid_codec (solid.hpp), so decompress_solid_codec (liblzma) reads it unchanged. The
// bytes differ from liblzma's: the recipe's encoder field says which encoder wrote a frame, and the
// strict Seed locks it (ADR-0012).
//
// The configuration is fixed by the encoder value "SDK 26.06 mf2": the match finder in its own
// thread (DEV-054: different bytes from the single-threaded match finder, each deterministic,
// independent of cores and load) and one LZMA2 stream per frame (no block mode). A different SDK
// version or configuration would be a new encoder value, never a change to this one.

#include "seedarc/error.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <span>
#include <vector>

namespace seedarc::experimental::codec {
// The search settings are liblzma's for `level` / `extreme` (lzma_lzma_preset: mode, match
// finder, nice length, depth, lc / lp / pb), mapped one to one; `dict_size` as for
// compress_solid_codec (0 = the preset's, then capped at the input size). Preset 0 uses liblzma's
// HC3 match finder, which the SDK lacks, and is rejected (unsupported_feature).
//
// Research only (block-split-r0): `block_bytes` > 0 splits the stream into LZMA2 blocks of that
// many input bytes, each starting with a dictionary reset, encoded by up to `block_threads`
// threads. The bytes depend on `block_bytes` and not on `block_threads`. Every Seed means
// block_bytes = 0 (one block); nothing in the product passes anything else.
//
// `watch`, when set, is called with the input bytes encoded so far, about every 2 MiB or less;
// returning false stops the encoder (ErrorCode::cancelled). It must not throw. It never changes
// the bytes.
using EncodeWatch = std::function<bool(std::uint64_t encoded)>;
[[nodiscard]] std::expected<std::vector<std::byte>, Error>
compress_lzma2_sdk(std::uint32_t level, bool extreme, std::uint32_t dict_size,
                   std::span<const std::byte> input, std::uint64_t block_bytes = 0,
                   unsigned block_threads = 1, const EncodeWatch &watch = {});
// Budget estimate for --jobs auto: liblzma's encoder-state estimate for the same settings (above
// the SDK's measured peak, DEV-054 / DEV-057) plus the output buffer. Not a hard limit.
[[nodiscard]] std::expected<std::uint64_t, Error>
lzma2_sdk_encoder_memory(std::uint32_t level, bool extreme, std::uint32_t dict_size,
                         std::uint64_t input_size);
// True when compress_lzma2_sdk accepts `level` / `extreme` (every LZMA2 preset except 0).
[[nodiscard]] bool lzma2_sdk_supports(std::uint32_t level, bool extreme) noexcept;
} // namespace seedarc::experimental::codec
