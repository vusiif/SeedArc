// SPDX-License-Identifier: GPL-3.0-or-later
// Volumes (seed-append-r1 7.6), included inside append4_study.cpp's anonymous namespace (moved verbatim, REF-001).
// ---- volumes (seed-append-r1 7.6) ---------------------------------------------------------------
// A volume set cuts the logical v4 byte stream into files vol-NNNNN.sadv. Each volume:
//   fixed header (60) | carry | CRC32C(fixed header + carry) (4) | data
// fixed header: magic, version, volume index, archive id, logical start, data length, nominal
// volume size, CRC32C of the whole previous volume file (0 for volume 0), carry mode, carry
// length. The carry repeats logical byte ranges from before the volume (the GEN record of the
// generation in effect, and with "dicts" its dictionaries) so the volume can be used when the
// earlier volumes are missing. Records keep their logical offsets, so nothing else changes.
// An append writes new volumes only; existing volume files are never opened for writing.
constexpr Tag volume_magic{'S', 'A', 'D', 'X', 'V', 'O', 'L', '4'};
constexpr std::uint32_t volume_version = 1;
constexpr std::size_t volume_fixed = 60;
constexpr std::uint64_t min_volume_bytes = 4096;
constexpr std::uint32_t max_volumes = 10000;
constexpr std::uint64_t max_logical = 2ULL << 30;
constexpr std::size_t max_carry = std::size_t{1} << 24;
enum : std::uint32_t { carry_none = 0, carry_gen = 1, carry_dicts = 2 };
constexpr std::array<const char *, 3> carry_names{"none", "gen", "dicts"};

// Deterministic archive identity: FNV-1a 64 over the header, the GEN record of generation 0 and
// its dictionaries (bytes an append never changes). Distinguishes unrelated archives; not a
// security property.
std::uint64_t archive_id(std::span<const std::byte> logical, const Model &m) {
    std::uint64_t h = 1469598103934665603ULL;
    const auto n = std::min<std::uint64_t>(logical.size(), m.data_start.front());
    for (const auto b : logical.first(static_cast<std::size_t>(n))) {
        h = (h ^ std::to_integer<std::uint64_t>(b)) * 1099511628211ULL;
    }
    return h;
}
std::string volume_name(std::uint32_t index) {
    auto digits = std::to_string(index);
    return "vol-" + std::string(5 - std::min<std::size_t>(5, digits.size()), '0') + digits +
           ".sadv";
}
std::optional<std::uint32_t> volume_index_of(std::string_view name) {
    if (name.size() != 14 || !name.starts_with("vol-") || !name.ends_with(".sadv")) {
        return std::nullopt;
    }
    const auto n = number(name.substr(4, 5));
    return n && *n < max_volumes ? std::optional{static_cast<std::uint32_t>(*n)} : std::nullopt;
}

struct Volume {
    std::uint32_t index = 0;
    std::uint64_t id = 0, start = 0, nominal = 0;
    std::uint32_t prev_crc = 0, carry_mode = carry_none;
    std::vector<std::pair<std::uint64_t, std::vector<std::byte>>> carry;
    std::vector<std::byte> data;
    std::uint32_t file_crc = 0; // CRC32C of the whole volume file
    std::uint64_t end() const { return start + data.size(); }
};

std::vector<std::byte> volume_file(const Volume &v) {
    std::vector<std::byte> carry;
    put(carry, v.carry.size(), 4);
    for (const auto &[off, bytes] : v.carry) {
        put(carry, off, 8);
        put(carry, bytes.size(), 4);
        carry.insert(carry.end(), bytes.begin(), bytes.end());
    }
    std::vector<std::byte> out(volume_magic.size());
    std::memcpy(out.data(), volume_magic.data(), volume_magic.size());
    put(out, volume_version, 4);
    put(out, v.index, 4);
    put(out, v.id, 8);
    put(out, v.start, 8);
    put(out, v.data.size(), 8);
    put(out, v.nominal, 8);
    put(out, v.prev_crc, 4);
    put(out, v.carry_mode, 4);
    put(out, carry.size(), 4);
    out.insert(out.end(), carry.begin(), carry.end());
    put(out, seedarc::experimental::crc32c(out), 4);
    out.insert(out.end(), v.data.begin(), v.data.end());
    return out;
}

std::expected<Volume, Error> parse_volume(std::span<const std::byte> file) {
    const auto vbad = [](const char *what) {
        return std::unexpected(
            Error{ErrorCode::integrity_error, std::string{"research volume v4: "} + what});
    };
    if (file.size() < volume_fixed + 8 ||
        std::memcmp(file.data(), volume_magic.data(), volume_magic.size()) != 0) {
        return vbad("bad magic");
    }
    Reader r{file, volume_magic.size()};
    const auto ver = r.get(4), index = r.get(4), id = r.get(8), start = r.get(8), len = r.get(8),
               nominal = r.get(8), prev = r.get(4), mode = r.get(4), carry_len = r.get(4);
    if (!carry_len || *ver != volume_version || *index >= max_volumes || *mode > carry_dicts ||
        *carry_len > max_carry || *nominal < min_volume_bytes || *nominal > max_logical ||
        *len == 0 || *len > *nominal || *start > max_logical || max_logical - *start < *len ||
        file.size() - volume_fixed - 4 < *carry_len ||
        file.size() - volume_fixed - 4 - *carry_len != *len) {
        return vbad("bad header");
    }
    const auto head = file.first(volume_fixed + static_cast<std::size_t>(*carry_len));
    Reader c{file, head.size()};
    if (c.get(4) != seedarc::experimental::crc32c(head)) {
        return vbad("header checksum mismatch");
    }
    Volume v;
    v.index = static_cast<std::uint32_t>(*index);
    v.id = *id;
    v.start = *start;
    v.nominal = *nominal;
    v.prev_crc = static_cast<std::uint32_t>(*prev);
    v.carry_mode = static_cast<std::uint32_t>(*mode);
    Reader k{head, volume_fixed};
    const auto count = k.get(4);
    if (!count || *count > 64) {
        return vbad("bad carry");
    }
    for (std::uint64_t i = 0; i < *count; ++i) {
        const auto off = k.get(8), n = k.get(4);
        if (!n || *n == 0 || head.size() - k.at < *n || *off >= *start || *off > max_logical) {
            return vbad("bad carry range");
        }
        v.carry.emplace_back(
            *off, std::vector<std::byte>{head.begin() + static_cast<std::ptrdiff_t>(k.at),
                                         head.begin() + static_cast<std::ptrdiff_t>(k.at + *n)});
        k.at += static_cast<std::size_t>(*n);
    }
    if (k.at != head.size() || (v.carry_mode == carry_none && !v.carry.empty())) {
        return vbad("bad carry");
    }
    const auto data = file.subspan(head.size() + 4);
    v.data.assign(data.begin(), data.end());
    v.file_crc = seedarc::experimental::crc32c(file);
    return v;
}

// The logical ranges a volume starting at `s` carries: the container header, the GEN record of
// the last generation that starts before `s`, plus (mode "dicts") every dictionary it uses.
std::vector<std::pair<std::uint64_t, std::uint64_t>> carry_ranges(const Model &m, std::uint64_t s,
                                                                  std::uint32_t mode) {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
    const Gen *in_effect = nullptr;
    for (const auto &g : m.gens) {
        if (g.record_offset < s) {
            in_effect = &g;
        }
    }
    if (mode == carry_none || in_effect == nullptr) {
        return ranges;
    }
    ranges.emplace_back(0, header_bytes); // the container header (flags, redundancy level)
    ranges.emplace_back(in_effect->record_offset,
                        in_effect->record_offset + record_overhead + in_effect->body.size());
    if (mode == carry_dicts) {
        for (const auto &grp : in_effect->groups) {
            const auto range = std::pair{grp.dict_offset, grp.dict_offset + grp.dict_size};
            if (grp.dict_size != 0 && std::ranges::find(ranges, range) == ranges.end()) {
                ranges.push_back(range);
            }
        }
    }
    std::erase_if(ranges, [&](const auto &r) { return r.first >= s; });
    return ranges;
}

// Volumes covering logical bytes [from, end) of `logical`, numbered from `first_index`.
std::expected<std::vector<Volume>, Error> make_volumes(std::span<const std::byte> logical,
                                                       const Model &m, std::uint64_t from,
                                                       std::uint32_t first_index,
                                                       std::uint64_t nominal, std::uint32_t mode,
                                                       std::uint32_t prev_crc) {
    if (m.header.revision == 5) {
        return std::unexpected(bad("volumes are not implemented for solid strategy revision 5"));
    }
    if (logical.size() > max_logical) {
        return std::unexpected(Error{ErrorCode::resource_limit, "archive too large for volumes"});
    }
    const auto id = archive_id(logical, m);
    std::vector<Volume> out;
    auto index = first_index;
    for (auto s = from; s < logical.size(); s += nominal, ++index) {
        if (index >= max_volumes) {
            return std::unexpected(Error{ErrorCode::resource_limit, "too many volumes"});
        }
        Volume v;
        v.index = index;
        v.id = id;
        v.start = s;
        v.nominal = nominal;
        v.prev_crc = prev_crc;
        v.carry_mode = mode;
        const auto len = std::min<std::uint64_t>(nominal, logical.size() - s);
        const auto data =
            logical.subspan(static_cast<std::size_t>(s), static_cast<std::size_t>(len));
        v.data.assign(data.begin(), data.end());
        for (const auto &[b, e] : carry_ranges(m, s, mode)) {
            const auto r =
                logical.subspan(static_cast<std::size_t>(b), static_cast<std::size_t>(e - b));
            v.carry.emplace_back(b, std::vector<std::byte>{r.begin(), r.end()});
        }
        auto file = volume_file(v);
        prev_crc = seedarc::experimental::crc32c(file);
        v.file_crc = prev_crc;
        out.push_back(std::move(v));
    }
    return out;
}

// A volume directory as found: present volumes by index, checked for consistency where
// neighbors are both present (same archive, chained CRCs, contiguous logical ranges).
struct VolumeSet {
    std::map<std::uint32_t, Volume> volumes;
    std::uint64_t id = 0, nominal = 0;
    std::uint32_t carry_mode = carry_none;
};
std::expected<VolumeSet, Error> read_volumes(const fs::path &dir,
                                             std::optional<std::uint32_t> skip = std::nullopt) {
    VolumeSet set;
    std::error_code ec;
    std::uint64_t total = 0;
    for (fs::directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
        if (ec) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot list the volume directory"});
        }
        const auto index = volume_index_of(utf8(it->path().filename()));
        if (!index || it->is_symlink() || !it->is_regular_file() || index == skip) {
            continue;
        }
        auto file = read_file(it->path());
        if (!file) {
            return std::unexpected(file.error());
        }
        total += file->size();
        if (total > max_logical + max_volumes * (max_carry + volume_fixed)) {
            return std::unexpected(Error{ErrorCode::resource_limit, "volumes too large"});
        }
        auto v = parse_volume(*file);
        if (!v) {
            return std::unexpected(v.error());
        }
        if (v->index != *index) {
            return std::unexpected(bad("volume number differs from its file name"));
        }
        set.volumes.emplace(*index, std::move(*v));
    }
    if (set.volumes.empty()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "no volumes found"});
    }
    const auto &any = set.volumes.begin()->second;
    set.id = any.id;
    set.nominal = any.nominal;
    set.carry_mode = any.carry_mode;
    const Volume *prev = nullptr;
    for (const auto &[index, v] : set.volumes) {
        if (v.id != set.id || v.nominal != set.nominal || v.carry_mode != set.carry_mode) {
            return std::unexpected(bad("volumes belong to different archives or settings"));
        }
        if (index == 0 && (v.start != 0 || v.prev_crc != 0)) {
            return std::unexpected(bad("bad first volume"));
        }
        if (prev != nullptr &&
            (v.start < prev->end() || (prev->index + 1 == index &&
                                       (v.start != prev->end() || v.prev_crc != prev->file_crc)))) {
            return std::unexpected(bad("volumes out of order or not chained"));
        }
        prev = &v;
    }
    return set;
}
bool complete(const VolumeSet &set) {
    return set.volumes.size() == set.volumes.rbegin()->first + 1;
}
// The logical stream with what is present (volume data and carried ranges); holes are zero.
std::expected<std::pair<std::vector<std::byte>, Presence>, Error> assemble(const VolumeSet &set) {
    std::uint64_t size = 0;
    for (const auto &v : set.volumes | std::views::values) {
        size = std::max(size, v.end());
    }
    if (size > max_logical) {
        return std::unexpected(Error{ErrorCode::resource_limit, "archive too large"});
    }
    std::vector<std::byte> logical(static_cast<std::size_t>(size));
    Presence present;
    for (const auto &v : set.volumes | std::views::values) {
        std::ranges::copy(v.data, logical.begin() + static_cast<std::ptrdiff_t>(v.start));
        present.add(v.start, v.end());
    }
    for (const auto &v : set.volumes | std::views::values) {
        for (const auto &[off, bytes] : v.carry) {
            if (off > size || size - off < bytes.size()) {
                continue; // refers past what we have: of no use here
            }
            // Where the range is already present, the copy must agree; then fill the rest.
            const auto end = off + bytes.size();
            for (const auto &[b, e] : present.runs) {
                const auto lo = std::max(b, off), hi = std::min(e, end);
                if (lo < hi && !std::equal(bytes.begin() + static_cast<std::ptrdiff_t>(lo - off),
                                           bytes.begin() + static_cast<std::ptrdiff_t>(hi - off),
                                           logical.begin() + static_cast<std::ptrdiff_t>(lo))) {
                    return std::unexpected(bad("carried copy differs from the volume data"));
                }
            }
            std::ranges::copy(bytes, logical.begin() + static_cast<std::ptrdiff_t>(off));
            present.add(off, end);
        }
    }
    return std::pair{std::move(logical), std::move(present)};
}
std::expected<std::vector<std::byte>, Error> join(const VolumeSet &set) {
    if (!complete(set)) {
        return std::unexpected(Error{ErrorCode::integrity_error, "volume set is incomplete"});
    }
    auto a = assemble(set);
    if (!a) {
        return std::unexpected(a.error());
    }
    // The joined stream must be a valid container whose identity is the one in the volumes.
    auto m = parse(a->first);
    if (!m) {
        return std::unexpected(m.error());
    }
    if (archive_id(a->first, *m) != set.id) {
        return std::unexpected(bad("volumes do not match their archive id"));
    }
    return std::move(a->first);
}
std::expected<void, Error> write_volumes(const fs::path &dir, const std::vector<Volume> &vols) {
    for (const auto &v : vols) {
        if (fs::exists(dir / volume_name(v.index))) {
            return std::unexpected(Error{ErrorCode::output_conflict, "volume exists"});
        }
    }
    for (const auto &v : vols) {
        if (auto r = write_new(dir / volume_name(v.index), volume_file(v)); !r) {
            return std::unexpected(r.error());
        }
    }
    return {};
}
