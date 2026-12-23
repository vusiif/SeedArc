// SPDX-License-Identifier: GPL-3.0-or-later
#include "foreign/embedded.hpp"

#include "foreign/run.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace seedarc::experimental::foreign {
namespace {
using Bytes = std::span<const std::byte>;

template <std::size_t N> using Signature = std::array<unsigned char, N>;
constexpr Signature<4> zip_local{0x50, 0x4B, 0x03, 0x04};
constexpr Signature<4> zip_end{0x50, 0x4B, 0x05, 0x06};
constexpr Signature<4> zip64_locator{0x50, 0x4B, 0x06, 0x07};
constexpr Signature<4> zip64_end{0x50, 0x4B, 0x06, 0x06};
constexpr Signature<6> seven_zip{0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C};
constexpr Signature<8> rar5{0x52, 0x61, 0x72, 0x21, 0x1A, 0x07, 0x01, 0x00};
constexpr Signature<7> rar4{0x52, 0x61, 0x72, 0x21, 0x1A, 0x07, 0x00};
// container.cpp's magics: a SeedArc archive (and the research one) is never searched.
constexpr Signature<8> seedarc_magic{'S', 'E', 'E', 'D', 'A', 'R', 'C', '1'};
constexpr Signature<8> research_magic{'S', 'A', 'D', 'X', 'R', '0', '0', '4'};

constexpr std::size_t zip_end_bytes = 22;
constexpr std::size_t zip64_locator_bytes = 20;
constexpr std::size_t zip64_end_bytes = 56; // without extensible data
constexpr std::size_t seven_zip_start_bytes = 32;
constexpr std::size_t scan_piece = std::size_t{1} << 20;
constexpr std::uint64_t rar5_max_header = std::uint64_t{2} << 20; // the RAR 5 header size limit

template <std::size_t N> bool matches(Bytes b, std::size_t at, const Signature<N> &sig) {
    return at <= b.size() && b.size() - at >= N &&
           std::ranges::equal(b.subspan(at, N), sig, {},
                              [](std::byte x) { return static_cast<unsigned char>(x); });
}

std::uint64_t le(Bytes b, std::size_t at, std::size_t n) {
    std::uint64_t v = 0;
    for (std::size_t i = n; i-- > 0;) {
        v = (v << 8) | static_cast<std::uint64_t>(b[at + i]);
    }
    return v;
}

// CRC-32 (IEEE, as zip, 7z and RAR 5 use it), for the few short headers checked here.
std::uint32_t crc32(Bytes b) {
    std::uint32_t c = 0xFFFFFFFFU;
    for (const auto x : b) {
        c ^= static_cast<std::uint32_t>(x);
        for (int k = 0; k < 8; ++k) {
            c = (c >> 1) ^ (0xEDB88320U & (0U - (c & 1U)));
        }
    }
    return ~c;
}

// Exactly `n` bytes at `at`, or nothing when the file ends first.
std::expected<std::optional<std::vector<std::byte>>, Error>
read_exact(const ReadAt &read_at, std::uint64_t at, std::size_t n) {
    std::vector<std::byte> out(n);
    const auto got = read_at(at, out);
    if (!got) {
        return std::unexpected(got.error());
    }
    if (*got != n) {
        return std::nullopt;
    }
    return out;
}

// The zip's first byte, from its end record (which must end the file). Its offsets count from that
// byte; one that counts them from the start of the file (a self-extractor adjusted by zip -A)
// starts at 0 and is not found here.
std::expected<std::optional<std::uint64_t>, Error> zip_start(const ReadAt &read_at,
                                                             std::uint64_t size) {
    if (size < zip_end_bytes + zip_local.size()) {
        return std::nullopt;
    }
    const auto tail_bytes = static_cast<std::size_t>(std::min<std::uint64_t>(size, 0xFFFF + 22));
    const auto tail_at = size - tail_bytes;
    auto tail = read_exact(read_at, tail_at, tail_bytes);
    if (!tail || !*tail) {
        return tail ? std::expected<std::optional<std::uint64_t>, Error>{std::nullopt}
                    : std::unexpected(tail.error());
    }
    const Bytes t{**tail};
    for (std::size_t i = t.size() - zip_end_bytes + 1; i-- > 0;) {
        if (!matches(t, i, zip_end) || i + zip_end_bytes + le(t, i + 20, 2) != t.size()) {
            continue;
        }
        const std::uint64_t end = tail_at + i;
        if (le(t, i + 4, 2) != 0 || le(t, i + 6, 2) != 0) {
            return std::nullopt; // a volume of a split zip
        }
        std::uint64_t cd_size = le(t, i + 12, 4);
        std::uint64_t cd_offset = le(t, i + 16, 4);
        std::uint64_t cd_end = end;
        std::uint64_t base = 0;
        if (cd_size == 0xFFFFFFFFU || cd_offset == 0xFFFFFFFFU || le(t, i + 8, 2) == 0xFFFFU ||
            le(t, i + 10, 2) == 0xFFFFU) {
            // zip64: its locator just before the end record, its own end record before that.
            if (end < zip64_locator_bytes + zip64_end_bytes) {
                return std::nullopt;
            }
            auto locator = read_exact(read_at, end - zip64_locator_bytes, zip64_locator_bytes);
            if (!locator) {
                return std::unexpected(locator.error());
            }
            const auto record_at = end - zip64_locator_bytes - zip64_end_bytes;
            auto record = read_exact(read_at, record_at, zip64_end_bytes);
            if (!record) {
                return std::unexpected(record.error());
            }
            if (!*locator || !*record || !matches(Bytes{**locator}, 0, zip64_locator) ||
                !matches(Bytes{**record}, 0, zip64_end)) {
                return std::nullopt;
            }
            const auto recorded_at = le(Bytes{**locator}, 8, 8);
            if (recorded_at > record_at) {
                return std::nullopt;
            }
            base = record_at - recorded_at;
            cd_size = le(Bytes{**record}, 40, 8);
            cd_offset = le(Bytes{**record}, 48, 8);
            cd_end = record_at;
            if (cd_offset > cd_end - base || cd_size != cd_end - base - cd_offset) {
                return std::nullopt;
            }
        } else {
            if (cd_size > cd_end || cd_offset > cd_end - cd_size) {
                return std::nullopt;
            }
            base = cd_end - cd_size - cd_offset;
        }
        if (base == 0) {
            return std::nullopt;
        }
        auto first = read_exact(read_at, base, zip_local.size());
        if (!first) {
            return std::unexpected(first.error());
        }
        // A local header, or an empty archive's end record right there.
        if (*first &&
            (matches(Bytes{**first}, 0, zip_local) ||
             (cd_size == 0 && base == cd_end &&
              (matches(Bytes{**first}, 0, zip_end) || matches(Bytes{**first}, 0, zip64_end))))) {
            return base;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

// A 7z start header at `at`: version 0.x, its CRC, and the header it points to inside the file.
std::expected<bool, Error> seven_zip_at(const ReadAt &read_at, std::uint64_t size,
                                        std::uint64_t at) {
    auto h = read_exact(read_at, at, seven_zip_start_bytes);
    if (!h || !*h) {
        return h ? std::expected<bool, Error>{false} : std::unexpected(h.error());
    }
    const Bytes b{**h};
    if (b[6] != std::byte{0} || crc32(b.subspan(12, 20)) != le(b, 8, 4)) {
        return false;
    }
    const auto next_offset = le(b, 12, 8);
    const auto next_size = le(b, 20, 8);
    const auto room = size - at - seven_zip_start_bytes;
    return next_offset <= room && next_size <= room - next_offset &&
           (next_size != 0 || next_offset == 0);
}

// A RAR 5 main archive header after the signature at `at`, with its CRC.
std::expected<bool, Error> rar5_at(const ReadAt &read_at, std::uint64_t at) {
    std::array<std::byte, 4 + 3> start{};
    const auto got = read_at(at + rar5.size(), start);
    if (!got) {
        return std::unexpected(got.error());
    }
    // The header size: a vint of at most 3 bytes (the format caps headers at 2 MiB).
    std::uint64_t header = 0;
    std::size_t vint = 0;
    for (std::size_t i = 4; i < *got && i < start.size(); ++i) {
        const auto x = static_cast<std::uint64_t>(start[i]);
        header |= (x & 0x7FU) << (7 * (i - 4));
        if ((x & 0x80U) == 0) {
            vint = i - 3;
            break;
        }
    }
    if (vint == 0 || header == 0 || header > rar5_max_header) {
        return false;
    }
    const auto total = 4 + vint + static_cast<std::size_t>(header);
    auto h = read_exact(read_at, at + rar5.size(), total);
    if (!h || !*h) {
        return h ? std::expected<bool, Error>{false} : std::unexpected(h.error());
    }
    const Bytes b{**h};
    // The header type follows the size: 1, the main archive header.
    return crc32(b.subspan(4)) == le(b, 0, 4) && b[4 + vint] == std::byte{1};
}

// A RAR 4 main header (type 0x73, 13 bytes or a few more) after the marker at `at`, with its CRC:
// the low 16 bits of the CRC-32 of the rest. A comment inside it (flag 2, RAR 2) makes it longer
// but is not covered.
std::expected<bool, Error> rar4_at(const ReadAt &read_at, std::uint64_t at) {
    auto h = read_exact(read_at, at + rar4.size(), 13);
    if (!h || !*h) {
        return h ? std::expected<bool, Error>{false} : std::unexpected(h.error());
    }
    const Bytes start{**h};
    const bool comment = (le(start, 3, 2) & 2) != 0;
    const auto covered = comment ? 13 : static_cast<std::size_t>(le(start, 5, 2));
    if (start[2] != std::byte{0x73} || covered < 13 || covered > 64) {
        return false;
    }
    auto whole = read_exact(read_at, at + rar4.size(), covered);
    if (!whole || !*whole) {
        return whole ? std::expected<bool, Error>{false} : std::unexpected(whole.error());
    }
    return (crc32(Bytes{**whole}.subspan(2)) & 0xFFFFU) == le(start, 0, 2);
}

// The first 7z or RAR start in [1, max_prefix] that passes its header check.
std::expected<std::optional<Embedded>, Error> scan(const ReadAt &read_at, std::uint64_t size,
                                                   std::uint64_t max_prefix, std::stop_token stop) {
    const auto last = std::min(size, max_prefix);
    std::vector<std::byte> piece(scan_piece + rar5.size() - 1);
    for (std::uint64_t at = 1; at <= last; at += scan_piece) {
        if (stop.stop_requested()) {
            return std::unexpected(cancelled());
        }
        const auto got = read_at(at, piece);
        if (!got) {
            return std::unexpected(got.error());
        }
        const Bytes b{piece.data(), *got};
        const auto here = static_cast<std::size_t>(
            std::min<std::uint64_t>({scan_piece, b.size(), last - at + 1}));
        for (std::size_t i = 0; i < here; ++i) {
            const auto x = static_cast<unsigned char>(b[i]);
            if (x != 0x37 && x != 0x52) {
                continue;
            }
            const auto where = at + i;
            std::optional<Embedded::Kind> kind;
            std::expected<bool, Error> ok = false;
            if (matches(b, i, seven_zip)) {
                kind = Embedded::Kind::seven_zip;
                ok = seven_zip_at(read_at, size, where);
            } else if (matches(b, i, rar5)) {
                kind = Embedded::Kind::rar;
                ok = rar5_at(read_at, where);
            } else if (matches(b, i, rar4)) {
                kind = Embedded::Kind::rar;
                ok = rar4_at(read_at, where);
            }
            if (!ok) {
                return std::unexpected(ok.error());
            }
            if (kind && *ok) {
                return Embedded{*kind, where};
            }
        }
        if (*got < piece.size()) {
            break; // the end of the file
        }
    }
    return std::nullopt;
}
} // namespace

std::expected<std::optional<Embedded>, Error>
find_embedded(const ReadAt &read_at, std::uint64_t size, std::span<const std::byte> head,
              std::uint64_t max_prefix, std::stop_token stop) {
    if (matches(head, 0, seedarc_magic) || matches(head, 0, research_magic)) {
        return std::nullopt;
    }
    auto zip = zip_start(read_at, size);
    if (!zip) {
        return std::unexpected(zip.error());
    }
    if (*zip) {
        return Embedded{Embedded::Kind::zip, **zip};
    }
    return scan(read_at, size, max_prefix, std::move(stop));
}
} // namespace seedarc::experimental::foreign
