// SPDX-License-Identifier: GPL-3.0-or-later
#include "codec/jpeg.hpp"

#include <brunsli/brunsli_decode.h>
#include <brunsli/brunsli_encode.h>
#include <brunsli/jpeg_data_reader.h>
#include <brunsli/jpeg_data_writer.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <exception>
#include <new>
#include <string>
#include <string_view>
#include <utility>

namespace seedarc::experimental::codec {
namespace {
using brunsli::JPEGData;

Error damaged(std::string_view what) {
    return {ErrorCode::integrity_error, "jpeg: " + std::string{what}};
}
Error no_memory() { return {ErrorCode::resource_limit, "jpeg: out of memory"}; }

const std::uint8_t *bytes_of(std::span<const std::byte> s) noexcept {
    return reinterpret_cast<const std::uint8_t *>(s.data());
}

struct Sampling {
    std::uint32_t h = 1;
    std::uint32_t v = 1;
};

// Every component's blocks, padded to whole MCUs. Width and height at most 65535, up to four
// components with factors of at most 16: below 2^64 with room, but maybe over 2^32.
std::uint64_t block_count(std::uint32_t width, std::uint32_t height,
                          std::span<const Sampling> parts) noexcept {
    std::uint64_t h = 1, v = 1, per_mcu = 0;
    for (const auto &p : parts) {
        h = std::max<std::uint64_t>(h, p.h);
        v = std::max<std::uint64_t>(v, p.v);
        per_mcu += std::uint64_t{p.h} * p.v;
    }
    return ((width + 8 * h - 1) / (8 * h)) * ((height + 8 * v - 1) / (8 * v)) * per_mcu;
}

std::uint64_t block_count(const JPEGData &jpg) {
    std::array<Sampling, brunsli::kMaxComponents> parts;
    const auto n = std::min(jpg.components.size(), parts.size());
    for (std::size_t i = 0; i < n; ++i) {
        parts[i] = {static_cast<std::uint32_t>(jpg.components[i].h_samp_factor),
                    static_cast<std::uint32_t>(jpg.components[i].v_samp_factor)};
    }
    return block_count(static_cast<std::uint32_t>(jpg.width),
                       static_cast<std::uint32_t>(jpg.height), std::span{parts}.first(n));
}

// Reads the fixed part of a stream without the library.
class Cursor {
  public:
    explicit Cursor(std::span<const std::byte> bytes) : bytes_(bytes) {}

    [[nodiscard]] bool take(std::uint8_t wanted) noexcept {
        if (bytes_.empty() || std::to_integer<std::uint8_t>(bytes_.front()) != wanted) {
            return false;
        }
        bytes_ = bytes_.subspan(1);
        return true;
    }
    // A number of up to 9 groups of 7 bits, the lowest first.
    [[nodiscard]] std::optional<std::uint64_t> number() noexcept {
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < 9 && i < bytes_.size(); ++i) {
            const auto b = std::to_integer<std::uint64_t>(bytes_[i]);
            value |= (b & 0x7f) << (7 * i);
            if ((b & 0x80) == 0) {
                bytes_ = bytes_.subspan(i + 1);
                return value;
            }
        }
        return std::nullopt;
    }
    // The body of the section `tag`, which must come next.
    [[nodiscard]] std::optional<std::span<const std::byte>> section(std::uint8_t tag) noexcept {
        if (!take(static_cast<std::uint8_t>(tag << 3 | 2))) {
            return std::nullopt;
        }
        const auto size = number();
        if (!size || *size > bytes_.size()) {
            return std::nullopt;
        }
        const auto body = bytes_.first(static_cast<std::size_t>(*size));
        bytes_ = bytes_.subspan(body.size());
        return body;
    }
    // The value `tag`, which must come next.
    [[nodiscard]] std::optional<std::uint64_t> value(std::uint8_t tag) noexcept {
        return take(static_cast<std::uint8_t>(tag << 3)) ? number() : std::nullopt;
    }
    [[nodiscard]] bool empty() const noexcept { return bytes_.empty(); }

  private:
    std::span<const std::byte> bytes_;
};

// The section with the markers starts with six bits each (less 0xc0), the lowest bits first, up to
// the end marker.
bool few_markers(std::span<const std::byte> structure) noexcept {
    const auto bits = std::min(structure.size() * 8, max_jpeg_markers * 6);
    for (std::size_t at = 0; at + 6 <= bits; at += 6) {
        auto word = std::to_integer<unsigned>(structure[at / 8]);
        if (at / 8 + 1 < structure.size()) {
            word |= std::to_integer<unsigned>(structure[at / 8 + 1]) << 8;
        }
        if (((word >> (at % 8)) & 63) == 0xd9 - 0xc0) {
            return true;
        }
    }
    return false;
}

// The blocks of a stream laid out exactly as the pinned library writes it: signature, header with
// its four values, then every section once, in order, and nothing else.
std::expected<std::uint64_t, Error> stream_blocks(std::span<const std::byte> stream) {
    constexpr std::array<std::uint8_t, 6> signature{0x0a, 0x04, 0x42, 0xd2, 0xd5, 0x4e};
    if (stream.size() < signature.size() ||
        std::memcmp(stream.data(), signature.data(), signature.size()) != 0) {
        return std::unexpected(damaged("not a stream of ours"));
    }
    Cursor sections{stream.subspan(signature.size())};
    const auto header = sections.section(2);
    if (!header) {
        return std::unexpected(damaged("no header"));
    }
    Cursor c{*header};
    const auto width = c.value(1);
    const auto height = width ? c.value(2) : std::nullopt;
    const auto version = height ? c.value(3) : std::nullopt;
    const auto factors = version ? c.value(4) : std::nullopt;
    if (!factors || !c.empty()) {
        return std::unexpected(damaged("unexpected header"));
    }
    if (*version >> 2 != 2) { // 0: old context model, 1: a JPEG kept as it is
        return std::unexpected(damaged("unexpected version"));
    }
    const auto parts = static_cast<std::size_t>(*version & 3) + 1;
    if (*width == 0 || *width > brunsli::kMaxDimPixels || *height == 0 ||
        *height > brunsli::kMaxDimPixels || *factors >> (8 * parts) != 0) {
        return std::unexpected(damaged("unexpected dimensions"));
    }
    std::array<Sampling, brunsli::kMaxComponents> sampling;
    for (std::size_t i = 0; i < parts; ++i) {
        sampling[i] = {static_cast<std::uint32_t>(*factors >> (8 * i + 4) & 15) + 1,
                       static_cast<std::uint32_t>(*factors >> (8 * i) & 15) + 1};
    }
    const auto structure = sections.section(4);
    if (!structure || structure->size() > max_jpeg_structure || !few_markers(*structure)) {
        return std::unexpected(damaged("unexpected structure"));
    }
    for (const auto tag :
         std::array<std::uint8_t, 5>{3, 5, 6, 7, 8}) { // metadata, quantization, histograms, DC, AC
        if (!sections.section(tag)) {
            return std::unexpected(damaged("a section is missing"));
        }
    }
    if (!sections.empty()) {
        return std::unexpected(damaged("data after the stream"));
    }
    return block_count(static_cast<std::uint32_t>(*width), static_cast<std::uint32_t>(*height),
                       std::span{sampling}.first(parts));
}

struct Output {
    std::span<std::byte> left;
};
std::size_t write_output(void *data, const std::uint8_t *bytes, std::size_t size) {
    auto &left = static_cast<Output *>(data)->left;
    if (size > left.size()) {
        return 0; // more than the file: WriteJpeg stops
    }
    std::memcpy(left.data(), bytes, size);
    left = left.subspan(size);
    return size;
}

std::uint64_t encoder_memory(const JPEGData &jpg, std::uint64_t raw, std::uint32_t blocks) {
    std::uint64_t words = 0, nonzero = 0;
    for (const auto &c : jpg.components) {
        const std::uint64_t b = c.num_blocks;
        std::uint64_t sampled = 0;
        for (std::uint64_t k = 0; k < b; ++k) {
            const auto block = std::span{c.coeffs}.subspan(static_cast<std::size_t>(k * 64), 64);
            const auto ac = static_cast<std::uint64_t>(
                std::ranges::count_if(block.subspan(1), [](auto v) { return v != 0; }));
            nonzero += ac;
            if (k % 5 == 0) {
                sampled += ac + (block[0] != 0 ? 1U : 0U);
            }
        }
        words += 2 * (b < 1024 ? 64 * b : 5 * sampled) + 1024 + 3 * b;
    }
    return jpeg_encoder_memory(raw, blocks, words, nonzero);
}
} // namespace

std::expected<std::optional<JpegStream>, Error>
compress_jpeg(std::span<const std::byte> file, const JpegLimits &limits,
              const std::function<void(std::uint64_t)> &memory) {
    const std::optional<JpegStream> as_it_is;
    if (file.empty()) {
        return as_it_is;
    }
    try {
        JpegStream out;
        {
            // The dimensions first: they alone decide what reading the rest allocates.
            JPEGData head;
            if (!brunsli::ReadJpeg(bytes_of(file), file.size(), brunsli::JPEG_READ_HEADER, &head)) {
                return as_it_is;
            }
            const auto blocks = block_count(head);
            if (blocks == 0 || blocks > UINT32_MAX) {
                return as_it_is;
            }
            out.blocks = static_cast<std::uint32_t>(blocks);
            if (jpeg_decoder_memory(file.size(), 0, out.blocks) > limits.decode_memory) {
                return as_it_is;
            }
        }
        {
            JPEGData jpg;
            if (!brunsli::ReadJpeg(bytes_of(file), file.size(), brunsli::JPEG_READ_ALL, &jpg)) {
                return as_it_is;
            }
            const auto needed = encoder_memory(jpg, file.size(), out.blocks);
            if (needed > limits.encode_memory) {
                return as_it_is;
            }
            if (memory) {
                memory(needed);
            }
            // The library splits its sections by the room there is, so this size is part of the
            // rule (ADR-0038 section 4.5).
            out.bytes.resize(file.size());
            auto size = out.bytes.size();
            if (!brunsli::BrunsliEncodeJpeg(jpg, reinterpret_cast<std::uint8_t *>(out.bytes.data()),
                                            &size) ||
                size >= file.size()) {
                return as_it_is;
            }
            out.bytes.resize(size);
        }
        std::vector<std::byte> restored(file.size());
        if (auto r = decompress_jpeg(out.bytes, restored, out.blocks, limits); !r) {
            if (r.error().code == ErrorCode::resource_limit) {
                return std::unexpected(std::move(r.error()));
            }
            return as_it_is;
        }
        if (!std::ranges::equal(restored, file)) {
            return as_it_is;
        }
        out.bytes.shrink_to_fit();
        return std::optional{std::move(out)};
    } catch (const std::bad_alloc &) {
        return std::unexpected(no_memory());
    } catch (const std::exception &) {
        return as_it_is;
    }
}

std::expected<void, Error> decompress_jpeg(std::span<const std::byte> stream,
                                           std::span<std::byte> output, std::uint32_t blocks,
                                           const JpegLimits &limits) {
    // Not resource_limit, which means that this computer lacks memory: no writer makes this.
    if (jpeg_decoder_memory(output.size(), stream.size(), blocks) > limits.decode_memory) {
        return std::unexpected(damaged("the image is larger than allowed"));
    }
    const auto counted = stream_blocks(stream);
    if (!counted) {
        return std::unexpected(counted.error());
    }
    if (*counted == 0 || *counted != blocks) {
        return std::unexpected(damaged("the image is not the size on record"));
    }
    try {
        JPEGData jpg;
        brunsli::BrunsliDecodeOptions options;
        options.max_uncompressed_metadata_size = output.size() + (std::size_t{1} << 20);
        if (brunsli::BrunsliDecodeJpeg(bytes_of(stream), stream.size(), &jpg, options) !=
            brunsli::BRUNSLI_OK) {
            return std::unexpected(damaged("the stream does not decode"));
        }
        Output out{output};
        if (!brunsli::WriteJpeg(jpg, brunsli::JPEGOutput{write_output, &out}) ||
            !out.left.empty()) {
            return std::unexpected(damaged("the stream gives another file"));
        }
        return {};
    } catch (const std::bad_alloc &) {
        return std::unexpected(no_memory());
    } catch (const std::exception &) {
        return std::unexpected(damaged("the stream does not decode"));
    }
}
} // namespace seedarc::experimental::codec
