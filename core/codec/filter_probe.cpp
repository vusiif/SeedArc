// SPDX-License-Identifier: GPL-3.0-or-later
#include "codec/filter_probe.hpp"

#include <lzma.h>

#include <array>
#include <cstdint>
#include <string>

namespace seedarc::experimental::codec::research {
namespace {
struct Chain {
    lzma_options_lzma options{};
    std::array<lzma_filter, 3> filters{};
    explicit Chain(bool x86) {
        lzma_lzma_preset(&options, 0);
        std::size_t i = 0;
        if (x86) {
            filters[i++] = {LZMA_FILTER_X86, nullptr};
        }
        filters[i++] = {LZMA_FILTER_LZMA2, &options};
        filters[i] = {LZMA_VLI_UNKNOWN, nullptr};
    }
};

Error failed(const char *what, lzma_ret r) {
    return {r == LZMA_MEM_ERROR ? ErrorCode::resource_limit : ErrorCode::io_error,
            std::string{what} + ": liblzma code " + std::to_string(static_cast<int>(r))};
}

// Encodes `input` with the chain `x86_on_encode` and decodes it with the other chain.
std::expected<std::vector<std::byte>, Error> round(std::span<const std::byte> input,
                                                   bool x86_on_encode) {
    if (input.size() > max_filter_bytes) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "filter input too large"});
    }
    if (input.empty()) {
        return std::vector<std::byte>{};
    }
    const Chain enc{x86_on_encode}, dec{!x86_on_encode};
    std::vector<std::byte> packed(lzma_block_buffer_bound(input.size()));
    std::size_t packed_size = 0;
    auto r = lzma_raw_buffer_encode(enc.filters.data(), nullptr,
                                    reinterpret_cast<const std::uint8_t *>(input.data()), input.size(),
                                    reinterpret_cast<std::uint8_t *>(packed.data()), &packed_size,
                                    packed.size());
    if (r != LZMA_OK) {
        return std::unexpected(failed("BCJ probe encode", r));
    }
    std::vector<std::byte> out(input.size());
    std::size_t in_pos = 0, out_pos = 0;
    r = lzma_raw_buffer_decode(dec.filters.data(), nullptr,
                               reinterpret_cast<const std::uint8_t *>(packed.data()), &in_pos,
                               packed_size, reinterpret_cast<std::uint8_t *>(out.data()), &out_pos,
                               out.size());
    if (r != LZMA_OK || in_pos != packed_size || out_pos != out.size()) {
        return std::unexpected(failed("BCJ probe decode", r));
    }
    return out;
}
} // namespace

std::expected<std::vector<std::byte>, Error> bcj_x86_forward(std::span<const std::byte> input) {
    return round(input, true);
}

std::expected<std::vector<std::byte>, Error> bcj_x86_inverse(std::span<const std::byte> input) {
    return round(input, false);
}

std::size_t bcj_x86_encode_in_place(std::uint32_t start_offset, std::span<std::byte> buf) noexcept {
    return lzma_bcj_x86_encode(start_offset, reinterpret_cast<std::uint8_t *>(buf.data()), buf.size());
}

std::size_t bcj_x86_decode_in_place(std::uint32_t start_offset, std::span<std::byte> buf) noexcept {
    return lzma_bcj_x86_decode(start_offset, reinterpret_cast<std::uint8_t *>(buf.data()), buf.size());
}
} // namespace seedarc::experimental::codec::research
