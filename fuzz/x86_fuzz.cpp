// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: the per-file x86 filter of seed mapping revision 5 (codec/x86_filter.hpp,
// ADR-0019) by itself: the classifier that decides from a file's head, and the in-place encode /
// decode pair (review 2026-12-14 R29). Input: byte 0 picks how the file is built, the rest is
// `tail`.
//   * mode 0: the file is `tail` padded with zero bytes to at least x86_head_bytes + 1, so any
//     bytes reach the classifier as a head;
//   * modes 1-3: a synthetic head of x86_head_bytes bytes that the header's rule accepts (1 PE,
//     2 ELF, 3 Mach-O; bit 2 of byte 0 picks i386 over x86-64 for PE and ELF, bit 3 picks ELF
//     type 3 over 2), then `tail` as the body, which may be empty.
// Properties: the classifier accepts the synthetic heads exactly when the file is longer than the
// head; where it accepts, encode leaves the head and size as they are, is deterministic, and
// decode(encode(file)) == file byte for byte. Decode also runs on the untransformed file, as the
// reader runs it on whatever a frame decodes to; only the sanitizers judge that call.
// fuzz/make_x86_seeds.py writes the seeds (synthetic bytes only, nothing taken from real binaries).
#include "codec/x86_filter.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

using namespace seedarc::experimental;

namespace {
void require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

void put(std::vector<std::byte> &b, std::size_t at, std::uint32_t value, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        b[at + i] = static_cast<std::byte>((value >> (8 * i)) & 0xff);
    }
}

// A head the rule in x86_filter.hpp accepts, every other byte zero.
std::vector<std::byte> synthetic_head(std::uint8_t mode) {
    std::vector<std::byte> head(codec::x86_head_bytes);
    const bool i386 = (mode & 4) != 0;
    switch (mode & 3) {
    case 1: { // PE: "MZ", e_lfanew -> "PE\0\0" + machine
        constexpr std::size_t pe = 0x80;
        put(head, 0, 0x5a4d, 2);
        put(head, 0x3c, pe, 4);
        put(head, pe, 0x00004550, 4);
        put(head, pe + 4, i386 ? 0x014c : 0x8664, 2);
        break;
    }
    case 2: // ELF: "\x7fELF", e_type, e_machine
        put(head, 0, 0x464c457f, 4);
        put(head, 16, (mode & 8) != 0 ? 3 : 2, 2);
        put(head, 18, i386 ? 3 : 62, 2);
        break;
    default: // Mach-O thin 64-bit, x86-64
        put(head, 0, 0xfeedfacf, 4);
        put(head, 4, 0x01000007, 4);
        break;
    }
    return head;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    if (size < 1) {
        return 0;
    }
    const std::uint8_t mode = data[0];
    const std::span<const std::byte> tail{reinterpret_cast<const std::byte *>(data + 1), size - 1};

    std::vector<std::byte> file;
    if ((mode & 3) == 0) {
        file.assign(tail.begin(), tail.end());
        file.resize(std::max(file.size(), codec::x86_head_bytes + 1));
    } else {
        file = synthetic_head(mode);
        file.insert(file.end(), tail.begin(), tail.end());
        require(codec::x86_filter_applies(file) == !tail.empty());
    }

    if (!codec::x86_filter_applies(file)) {
        return 0;
    }
    std::vector<std::byte> encoded = file;
    codec::x86_filter_encode(encoded);
    require(encoded.size() == file.size());
    require(std::equal(file.begin(), file.begin() + codec::x86_head_bytes, encoded.begin()));
    // The decoder classifies the encoded file by the same head.
    require(codec::x86_filter_applies(encoded));

    std::vector<std::byte> again = file;
    codec::x86_filter_encode(again);
    require(again == encoded);

    codec::x86_filter_decode(encoded);
    require(encoded == file);

    // Bytes that never went through the encoder, as a corrupt or hostile frame delivers them.
    std::vector<std::byte> untrusted = file;
    codec::x86_filter_decode(untrusted);
    require(untrusted.size() == file.size());
    require(std::equal(file.begin(), file.begin() + codec::x86_head_bytes, untrusted.begin()));
    return 0;
}
