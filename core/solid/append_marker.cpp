// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/append_marker.hpp"

#include "filesystem/append_file.hpp"
#include "seedarc/crc32c.hpp"
#include "solid/container_v2.hpp"
#include "solid/encryption.hpp"
#include "solid/pack.hpp"
#include "solid/volumes.hpp"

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
constexpr std::string_view volumes_magic = "SARCAPN2";
constexpr std::size_t marker_size = 76;
constexpr std::size_t volumes_marker_size = 80;

std::uint64_t get_le(std::span<const std::byte> bytes) {
    std::uint64_t v = 0;
    for (std::size_t i = bytes.size(); i-- > 0;) {
        v = (v << 8) | std::to_integer<std::uint64_t>(bytes[i]);
    }
    return v;
}

std::expected<std::optional<AppendMarker>, Error> read(const std::filesystem::path &path,
                                                       bool volumes) {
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
    const auto size = volumes ? volumes_marker_size : marker_size;
    std::ifstream in(path, std::ios::binary);
    std::array<std::byte, volumes_marker_size + 1> bytes{};
    in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size + 1));
    if (in.bad() || !in.eof() || in.gcount() != static_cast<std::streamsize>(size)) {
        return bad();
    }
    const auto b = std::span<const std::byte>{bytes}.first(size);
    AppendMarker m;
    m.archive.volume = get_le(b.subspan(8, 8));
    std::ranges::copy(b.subspan(16, 16), m.archive.file.begin());
    m.size = get_le(b.subspan(32, 8));
    std::ranges::copy(b.subspan(40, 32), m.fingerprint.begin());
    if (volumes) {
        m.volumes = static_cast<std::uint32_t>(get_le(b.subspan(72, 4)));
    }
    if (!std::ranges::equal(marker_bytes(m), b)) { // the magic and the checksum too
        return bad();
    }
    return m;
}
} // namespace

std::filesystem::path marker_path(const std::filesystem::path &archive) {
    auto p = archive;
    p += ".seedarc-append";
    return p;
}

std::vector<std::byte> marker_bytes(const AppendMarker &marker) {
    std::vector<std::byte> b;
    for (const char c : marker.volumes != 0 ? volumes_magic : marker_magic) {
        b.push_back(static_cast<std::byte>(c));
    }
    put(b, marker.archive.volume, 8);
    b.insert(b.end(), marker.archive.file.begin(), marker.archive.file.end());
    put(b, marker.size, 8);
    b.insert(b.end(), marker.fingerprint.begin(), marker.fingerprint.end());
    if (marker.volumes != 0) {
        put(b, marker.volumes, 4);
    }
    put(b, crc32c(b), 4);
    return b;
}

std::expected<std::optional<AppendMarker>, Error>
read_marker(const std::filesystem::path &archive) {
    return read(marker_path(archive), false);
}

std::filesystem::path volume_marker_path(const std::filesystem::path &volume) {
    constexpr std::size_t part = 5; // ".part"
    auto name = volume_names_for(utf8(volume.filename())).before;
    name.resize(name.size() - part);
    return marker_path(volume.parent_path() /
                       std::filesystem::path{std::u8string{name.begin(), name.end()}});
}

std::expected<std::optional<AppendMarker>, Error>
read_volume_marker(const std::filesystem::path &volume) {
    return read(volume_marker_path(volume), true);
}

std::expected<void, Error> write_marker(const std::filesystem::path &path,
                                        const AppendMarker &marker) {
    const auto bytes = marker_bytes(marker);
    auto out = begin_output(path);
    if (!out) {
        return std::unexpected(out.error());
    }
    if (auto r = out->append(bytes); !r) {
        return r;
    }
    return out->commit(bytes.size());
}

std::expected<void, Error> remove_marker(const std::filesystem::path &path) {
    const auto id = internal::AppendFile::identity_of(path);
    if (!id) {
        return std::unexpected(id.error());
    }
    const auto directory = SafeOutputDirectory::open_existing(path.parent_path());
    if (!directory) {
        return std::unexpected(directory.error());
    }
    return directory->remove_owned_child(utf8(path.filename()), *id, false);
}

bool marker_fits(const AppendMarker &marker, const Index &index) {
    return marker_fits(marker, ends_of(index));
}

std::vector<AdditionEnd> ends_of(const Index &index) {
    std::vector<AdditionEnd> ends;
    ends.reserve(index.additions.size());
    for (const auto &a : index.additions) {
        ends.push_back({addition_end(a), a.fingerprint});
    }
    return ends;
}

std::vector<AdditionEnd> ends_of(const EncryptedArchive &archive) {
    std::vector<AdditionEnd> ends;
    for (const auto &s : archive.segments()) {
        ends.push_back({s.end(), head_digest(s.head)});
    }
    return ends;
}

bool marker_fits(const AppendMarker &marker, std::span<const AdditionEnd> ends) {
    return std::ranges::any_of(ends, [&](const AdditionEnd &e) {
        return e.at == marker.size && e.fingerprint == marker.fingerprint;
    });
}
} // namespace seedarc::experimental::solid
