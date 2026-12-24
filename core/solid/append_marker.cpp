// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/append_marker.hpp"

#include "seedarc/crc32c.hpp"
#include "solid/container_v2.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <ios>
#include <span>
#include <string_view>
#include <system_error>

namespace seedarc::experimental::solid {
namespace {
constexpr std::string_view marker_magic = "SARCAPN1";
constexpr std::size_t marker_size = 76;

std::uint64_t get_le(std::span<const std::byte> bytes) {
    std::uint64_t v = 0;
    for (std::size_t i = bytes.size(); i-- > 0;) {
        v = (v << 8) | std::to_integer<std::uint64_t>(bytes[i]);
    }
    return v;
}
} // namespace

std::filesystem::path marker_path(const std::filesystem::path &archive) {
    auto p = archive;
    p += ".seedarc-append";
    return p;
}

std::vector<std::byte> marker_bytes(const AppendMarker &marker) {
    std::vector<std::byte> b;
    for (const char c : marker_magic) {
        b.push_back(static_cast<std::byte>(c));
    }
    put(b, marker.archive.volume, 8);
    b.insert(b.end(), marker.archive.file.begin(), marker.archive.file.end());
    put(b, marker.size, 8);
    b.insert(b.end(), marker.fingerprint.begin(), marker.fingerprint.end());
    put(b, crc32c(b), 4);
    return b;
}

std::expected<std::optional<AppendMarker>, Error>
read_marker(const std::filesystem::path &archive) {
    const auto path = marker_path(archive);
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (status.type() == std::filesystem::file_type::not_found) {
        return std::nullopt;
    }
    const auto bad = [] {
        return std::unexpected(Error{ErrorCode::output_conflict,
                                     "the append marker beside the archive (its name with "
                                     ".seedarc-append) is not one of SeedArc's or is damaged"});
    };
    if (status.type() != std::filesystem::file_type::regular) {
        return bad();
    }
    std::ifstream in(path, std::ios::binary);
    std::array<std::byte, marker_size + 1> read{};
    in.read(reinterpret_cast<char *>(read.data()), static_cast<std::streamsize>(read.size()));
    if (in.bad() || !in.eof() || in.gcount() != static_cast<std::streamsize>(marker_size)) {
        return bad();
    }
    const auto b = std::span<const std::byte>{read}.first(marker_size);
    AppendMarker m;
    m.archive.volume = get_le(b.subspan(8, 8));
    std::ranges::copy(b.subspan(16, 16), m.archive.file.begin());
    m.size = get_le(b.subspan(32, 8));
    std::ranges::copy(b.subspan(40, 32), m.fingerprint.begin());
    if (!std::ranges::equal(marker_bytes(m), b)) { // the magic and the checksum too
        return bad();
    }
    return m;
}

bool marker_fits(const AppendMarker &marker, const Index &index) {
    return std::ranges::any_of(index.additions, [&](const Addition &a) {
        return a.aux_offset + a.aux_bytes + footer_v2_bytes == marker.size &&
               a.fingerprint == marker.fingerprint;
    });
}
} // namespace seedarc::experimental::solid
