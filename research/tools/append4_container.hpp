// SPDX-License-Identifier: GPL-3.0-or-later
// Container header, model, records, scanning, trailer, and parse, included inside append4_study.cpp's anonymous namespace (moved verbatim, REF-001).
// ---- header -------------------------------------------------------------------------------------
struct Header {
    std::uint32_t flags = 0;
    std::uint32_t redundancy = red_off;
    std::uint32_t checkpoint_bytes = 0;
    std::uint32_t revision = version;
    bool seed() const { return (flags & flag_seed) != 0; }
    bool solid() const { return (flags & flag_solid) != 0; }
    bool zstd_trailer() const { return (flags & flag_zstd_trailer) != 0; }
    bool explicit_groups() const { return !seed() && !solid(); }
};
std::vector<std::byte> header_of(const Header &h) {
    std::vector<std::byte> out(magic.size());
    std::memcpy(out.data(), magic.data(), magic.size());
    put(out, h.revision, 4);
    put(out, chunk, 4);
    put(out, level, 4);
    put(out, h.flags, 4);
    put(out, h.redundancy, 4);
    put(out, h.checkpoint_bytes, 4);
    return out; // exactly header_bytes
}
std::expected<Header, Error> parse_header(std::span<const std::byte> bytes) {
    if (bytes.size() < header_bytes || std::memcmp(bytes.data(), magic.data(), magic.size()) != 0) {
        return std::unexpected(bad("bad magic"));
    }
    Reader r{bytes, magic.size()};
    const auto ver = r.get(4), ck = r.get(4), lv = r.get(4), flags = r.get(4), red = r.get(4),
               cpb = r.get(4);
    const bool strong = ver && *ver == 5;
    if (!cpb || (*ver != version && !strong) || *ck != chunk || *lv != level ||
        (*flags & ~(strong ? 7ULL : 3ULL)) != 0 || (!strong && *flags == (flag_seed | flag_solid)) ||
        (strong && ((*flags & flag_solid) == 0 || *red != red_off)) || *red > red_file ||
        (*red == red_checkpoint) != (*cpb != 0) ||
        (*cpb != 0 && (*cpb < min_checkpoint_bytes || *cpb > max_checkpoint_bytes))) {
        return std::unexpected(bad("bad header"));
    }
    return Header{static_cast<std::uint32_t>(*flags), static_cast<std::uint32_t>(*red),
                  static_cast<std::uint32_t>(*cpb), static_cast<std::uint32_t>(*ver)};
}

// ---- the container model ------------------------------------------------------------------------
struct GenGroup {
    std::uint64_t dict_offset = 0;
    std::uint32_t dict_size = 0;
    std::uint32_t dict_crc = 0;
    bool operator==(const GenGroup &) const = default;
};
struct Gen {
    std::uint32_t index = 0;
    std::uint32_t first_file = 0;
    std::uint32_t files_after = 0; // trailer only
    std::uint64_t record_offset = 0;
    bool has_seed = false;
    std::uint16_t mapping_revision = seed_revision;
    Plan plan;
    std::optional<RecipeFields> recipe; // solid-recipe-r1 (mapping revision 3) only
    Grouping grouping;
    std::vector<GenGroup> groups;
    std::vector<std::byte> body; // the GEN record body as written
};
struct Entry {
    std::string path;
    std::uint64_t size = 0;
    std::uint32_t gen = 0;
    std::uint8_t group = 0;
    std::vector<Block> blocks;      // block mode
    std::uint32_t frame = 0;        // solid mode
    std::uint64_t frame_offset = 0; // solid mode
    std::uint32_t file_crc = 0;     // solid mode
    bool operator==(const Entry &) const = default;
};
struct Frame {
    std::uint64_t offset = 0, stored = 0, raw = 0;
    std::uint32_t gen = 0;
    std::uint8_t group = 0;
    bool operator==(const Frame &) const = default;
};
struct Model {
    Header header;
    std::vector<Gen> gens;
    std::vector<std::uint64_t> data_start; // per generation: after its record and new dictionaries
    std::vector<Entry> entries;
    std::vector<Frame> frames;
    std::uint64_t trailer_offset = 0;
    std::uint64_t trailer_raw_bytes = 0;          // the trailer before ADR-0010 compression
    std::array<std::uint64_t, 4> record_bytes{}; // per record type (from the cross-check scan)
};

std::uint8_t group_of(const Gen &g, std::string_view path, std::uint64_t size) {
    return g.grouping.of(g.plan.rule, path, size);
}

// ---- records ------------------------------------------------------------------------------------
void put_record(std::vector<std::byte> &out, RecordType type, std::span<const std::byte> body) {
    const auto tag = as_bytes(record_tags[type]);
    out.insert(out.end(), tag.begin(), tag.end());
    put(out, body.size(), 4);
    out.insert(out.end(), body.begin(), body.end());
    put(out, seedarc::experimental::crc32c(body), 4);
}
struct Record {
    RecordType type;
    std::span<const std::byte> body;
    std::size_t end;
};
// `base` is the absolute container offset of bytes[0] (non-zero when only a window was read).
std::optional<Record> read_record(std::span<const std::byte> bytes, std::size_t at,
                                  std::uint64_t base = 0) {
    if (at > bytes.size() || bytes.size() - at < record_overhead) {
        return std::nullopt;
    }
    std::optional<RecordType> type;
    for (std::size_t i = 0; i < record_tags.size(); ++i) {
        if (std::memcmp(bytes.data() + at, record_tags[i].data(), 8) == 0) {
            type = static_cast<RecordType>(i);
        }
    }
    Reader r{bytes, at + 8};
    const auto len = r.get(4);
    if (!type || !len || *len < 8 || *len > max_record_body ||
        bytes.size() - at - record_overhead < *len) {
        return std::nullopt;
    }
    const auto body = bytes.subspan(at + 12, static_cast<std::size_t>(*len));
    Reader c{bytes, at + 12 + static_cast<std::size_t>(*len)};
    Reader self{body, 0};
    if (c.get(4) != seedarc::experimental::crc32c(body) || self.get(8) != base + at) {
        return std::nullopt;
    }
    return Record{*type, body, at + record_overhead + static_cast<std::size_t>(*len)};
}
// The first valid record at or after `from` (its position goes to `where`).
std::optional<Record> find_record(std::span<const std::byte> bytes, std::size_t from,
                                  std::size_t &where) {
    const auto sadx = as_bytes(magic).first(4);
    for (std::size_t pos = from; pos < bytes.size();) {
        const auto it = std::search(bytes.begin() + static_cast<std::ptrdiff_t>(pos), bytes.end(),
                                    sadx.begin(), sadx.end());
        if (it == bytes.end()) {
            break;
        }
        pos = static_cast<std::size_t>(it - bytes.begin());
        if (auto r = read_record(bytes, pos)) {
            where = pos;
            return r;
        }
        ++pos;
    }
    return std::nullopt;
}

std::vector<std::byte> gen_body(const Gen &g) {
    std::vector<std::byte> b;
    put(b, g.record_offset, 8);
    put(b, g.index, 4);
    put(b, g.first_file, 4);
    if (g.mapping_revision == solid_recipe_revision && g.recipe) {
        const SolidRecipe r{g.plan, *g.recipe};
        put(b, g.has_seed ? solid_recipe_revision : 0, 2);
        if (g.has_seed) {
            put(b, 4, 2);
            put(b, encode_recipe_seed(r), 4);
        } else {
            const auto words = encode_recipe_explicit(r);
            put(b, 8, 2);
            put(b, words[0], 4);
            put(b, words[1], 4);
        }
    } else if (g.mapping_revision == solid_seed_revision) {
        put(b, g.has_seed ? solid_seed_revision : 0, 2);
        put(b, 4, 2);
        put(b, g.has_seed ? encode_solid_seed(g.plan) : encode_solid_explicit(g.plan), 4);
    } else if (g.has_seed) {
        put(b, seed_revision, 2);
        put(b, 4, 2);
        put(b, encode_seed(g.plan), 4);
    } else {
        put(b, 0, 2);
        put(b, 0, 2);
    }
    put(b, g.grouping.keys.size(), 4);
    for (const auto &[key, id] : g.grouping.keys) {
        put_text(b, key);
        b.push_back(static_cast<std::byte>(id));
    }
    put(b, g.groups.size(), 4);
    for (const auto &grp : g.groups) {
        put(b, grp.dict_offset, 8);
        put(b, grp.dict_size, 4);
        put(b, grp.dict_crc, 4);
    }
    return b;
}
std::expected<Gen, Error> parse_gen_body(std::span<const std::byte> body, const Header &h) {
    Reader r{body, 0};
    Gen g;
    const auto self = r.get(8), index = r.get(4), first = r.get(4), rev = r.get(2), len = r.get(2);
    if (!len || *index >= max_generations || *first > max_files) {
        return std::unexpected(bad("bad generation record"));
    }
    g.record_offset = *self;
    g.index = static_cast<std::uint32_t>(*index);
    g.first_file = static_cast<std::uint32_t>(*first);
    const bool recipe_seed = h.revision == 5 && h.seed() && *rev == solid_recipe_revision;
    const bool recipe_explicit = h.revision == 5 && !h.seed() && *rev == 0 && *len == 8;
    if (recipe_seed || recipe_explicit) {
        std::optional<SolidRecipe> recipe;
        if (recipe_seed) {
            const auto value = *len == 4 ? r.get(4) : std::nullopt;
            recipe = value ? decode_recipe_seed(static_cast<std::uint32_t>(*value)) : std::nullopt;
        } else {
            const auto word0 = r.get(4), word1 = r.get(4);
            recipe = word1 ? decode_recipe_explicit(static_cast<std::uint32_t>(*word0),
                                                    static_cast<std::uint32_t>(*word1))
                           : std::nullopt;
        }
        if (!recipe) {
            return std::unexpected(bad("bad solid recipe record"));
        }
        g.has_seed = h.seed();
        g.mapping_revision = solid_recipe_revision;
        g.plan = recipe->plan;
        g.recipe = recipe->fields;
    } else if (h.revision == 5) {
        const auto value = r.get(4);
        const auto plan =
            value ? (h.seed() ? decode_solid_seed(static_cast<std::uint32_t>(*value))
                              : decode_solid_explicit(static_cast<std::uint32_t>(*value)))
                  : std::nullopt;
        if (*rev != (h.seed() ? solid_seed_revision : 0) || *len != 4 || !plan) {
            return std::unexpected(bad("bad solid strategy record"));
        }
        g.has_seed = h.seed();
        g.mapping_revision = solid_seed_revision;
        g.plan = *plan;
    } else if (h.seed()) {
        const auto seed = r.get(4);
        const auto plan = seed ? decode_seed(static_cast<std::uint32_t>(*seed)) : std::nullopt;
        if (*rev != seed_revision || *len != 4 || !plan || canonical(*plan) != *plan) {
            return std::unexpected(bad("bad seed record"));
        }
        g.has_seed = true;
        g.plan = *plan;
    } else if (*rev != 0 || *len != 0) {
        return std::unexpected(bad("unexpected seed record"));
    }
    const auto nkeys = r.get(4);
    if (!nkeys || *nkeys >= max_groups) {
        return std::unexpected(bad("bad key table"));
    }
    std::set<std::uint8_t> ids;
    for (std::uint64_t i = 0; i < *nkeys; ++i) {
        auto key = get_text(r, 0);
        const auto id = r.get(1);
        if (!key || !id || !ids.insert(static_cast<std::uint8_t>(*id)).second ||
            !g.grouping.keys.emplace(std::move(*key), static_cast<std::uint8_t>(*id)).second) {
            return std::unexpected(bad("bad key"));
        }
    }
    const auto ngroups = r.get(4);
    // Distinct ids with the largest equal to nkeys - 1 cover the range [0, nkeys - 1].
    if (!ngroups || *ngroups == 0 || *ngroups > max_groups || *nkeys != *ngroups - 1 ||
        (!ids.empty() && *ids.rbegin() != *nkeys - 1) ||
        ((g.has_seed || h.revision == 5) && *ngroups > g.plan.k)) {
        return std::unexpected(bad("key table does not name every group but the last"));
    }
    g.grouping.other = static_cast<std::uint8_t>(*ngroups - 1);
    for (std::uint64_t i = 0; i < *ngroups; ++i) {
        const auto off = r.get(8), size = r.get(4), crc = r.get(4);
        if (!crc || *size > research::max_dictionary_bytes || (h.revision == 5 && *size != 0) ||
            (*size == 0 && (*off != 0 || *crc != 0))) {
            return std::unexpected(bad("bad group table"));
        }
        g.groups.push_back(
            {*off, static_cast<std::uint32_t>(*size), static_cast<std::uint32_t>(*crc)});
    }
    if (r.at != body.size()) {
        return std::unexpected(bad("trailing bytes in a generation record"));
    }
    g.body.assign(body.begin(), body.end());
    return g;
}

// Checks where a generation's dictionaries are: new ones directly after its record, in group
// order; inherited ones before the record (and, when `earlier` is given, equal to a group of an
// earlier generation). Every dictionary must be present (below `limit`) with a matching CRC.
// Returns where the generation's data starts.
std::expected<std::uint64_t, Error> check_gen_dicts(std::span<const std::byte> bytes, const Gen &g,
                                                    std::uint64_t record_end,
                                                    const std::vector<Gen> *earlier) {
    auto cursor = record_end;
    for (const auto &grp : g.groups) {
        if (grp.dict_size == 0) {
            continue;
        }
        if (grp.dict_offset >= record_end) {
            if (grp.dict_offset != cursor) {
                return std::unexpected(bad("new dictionaries are not laid out after the record"));
            }
            cursor += grp.dict_size;
        } else {
            bool known = earlier == nullptr;
            if (earlier != nullptr) {
                for (const auto &e : *earlier) {
                    known = known || std::ranges::find(e.groups, grp) != e.groups.end();
                }
            }
            if (grp.dict_offset < header_bytes || grp.dict_offset > g.record_offset ||
                g.record_offset - grp.dict_offset < grp.dict_size || !known) {
                return std::unexpected(bad("bad inherited dictionary"));
            }
        }
        if (grp.dict_offset > bytes.size() || bytes.size() - grp.dict_offset < grp.dict_size) {
            return std::unexpected(bad("dictionary outside the container"));
        }
        const auto dict = bytes.subspan(static_cast<std::size_t>(grp.dict_offset), grp.dict_size);
        if (seedarc::experimental::crc32c(dict) != grp.dict_crc) {
            return std::unexpected(bad("dictionary checksum mismatch"));
        }
    }
    return cursor;
}

// Per-file description shared by FIL records and CKP listings (offsets are implicit).
void put_file_info(std::vector<std::byte> &b, const Entry &e, bool explicit_groups) {
    put_text(b, e.path);
    put(b, e.size, 8);
    if (explicit_groups) {
        b.push_back(static_cast<std::byte>(e.group));
    }
    put(b, e.blocks.size(), 4);
    for (const auto &blk : e.blocks) {
        put(b, blk.stored, 4);
        b.push_back(static_cast<std::byte>(blk.kind));
        put(b, blk.crc, 4);
    }
}
// Reads one file description; the block offsets are laid out from `data_at`.
std::expected<Entry, Error> read_file_info(Reader &r, const Gen &g, const Header &h,
                                           std::uint64_t data_at) {
    Entry e;
    auto path = get_text(r, 1);
    const auto size = path ? r.get(8) : std::nullopt;
    if (!size || *size > max_input) {
        return std::unexpected(bad("bad file description"));
    }
    e.path = std::move(*path);
    e.size = *size;
    e.gen = g.index;
    if (h.explicit_groups()) {
        const auto grp = r.get(1);
        if (!grp || *grp >= g.groups.size()) {
            return std::unexpected(bad("bad file group"));
        }
        e.group = static_cast<std::uint8_t>(*grp);
    } else {
        e.group = group_of(g, e.path, e.size);
    }
    const bool has_dict = g.groups[e.group].dict_size != 0;
    const auto nblocks = r.get(4);
    if (!nblocks || *nblocks != (*size + chunk - 1) / chunk) {
        return std::unexpected(bad("bad block count"));
    }
    for (std::uint64_t b = 0; b < *nblocks; ++b) {
        const auto stored = r.get(4), kind = r.get(1), crc = r.get(4);
        const auto raw = std::min<std::uint64_t>(chunk, *size - b * chunk);
        if (!crc || *kind > kind_zstd_dict || *stored == 0 || *stored > raw ||
            (*kind == kind_store) != (*stored == raw) || (*kind == kind_zstd_dict && !has_dict) ||
            (*kind == kind_zstd && has_dict)) {
            return std::unexpected(bad("bad block"));
        }
        e.blocks.push_back({data_at, static_cast<std::uint32_t>(*stored),
                            static_cast<std::uint8_t>(*kind), static_cast<std::uint32_t>(*crc)});
        data_at += *stored;
    }
    return e;
}

// ---- scanning the records (front to back, no trailer needed) ------------------------------------
// Which logical bytes are really there (a volume set with missing volumes has zero-filled holes).
// Without one, every byte is present.
struct Presence {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> runs; // sorted, merged [begin, end)
    void add(std::uint64_t begin, std::uint64_t end) {
        runs.emplace_back(begin, end);
        std::ranges::sort(runs);
        std::vector<std::pair<std::uint64_t, std::uint64_t>> merged;
        for (const auto &r : runs) {
            if (!merged.empty() && r.first <= merged.back().second) {
                merged.back().second = std::max(merged.back().second, r.second);
            } else {
                merged.push_back(r);
            }
        }
        runs = std::move(merged);
    }
    // How many bytes from `at` are present without a hole.
    std::uint64_t run(std::uint64_t at) const {
        for (const auto &[b, e] : runs) {
            if (at >= b && at < e) {
                return e - at;
            }
        }
        return 0;
    }
    bool covers(std::uint64_t at, std::uint64_t len) const { return len == 0 || run(at) >= len; }
};
bool covered(const Presence *p, std::uint64_t at, std::uint64_t len) {
    return p == nullptr || p->covers(at, len);
}
bool blocks_present(const Presence *p, const std::vector<Block> &blocks) {
    return std::ranges::all_of(blocks,
                               [&](const Block &b) { return covered(p, b.offset, b.stored); });
}

struct Scan {
    std::map<std::uint32_t, Gen> gens;
    std::map<std::uint32_t, std::uint64_t> data_start;
    std::map<std::uint32_t, Entry> entries; // by file index
    std::vector<Frame> frames;
    std::vector<std::vector<std::byte>> frame_raw;
    std::vector<std::size_t> frame_produced; // leading bytes decoded (decode mode)
    std::vector<std::pair<std::uint32_t, std::uint32_t>> checkpoints; // (first file, count)
    std::array<std::uint64_t, 4> record_bytes{};
};

std::expected<void, Error> add_entry(Scan &s, std::uint64_t index, Entry e) {
    if (index >= max_files) {
        return std::unexpected(bad("file index out of range"));
    }
    const auto [it, inserted] = s.entries.emplace(static_cast<std::uint32_t>(index), e);
    if (!inserted && it->second != e) {
        return std::unexpected(bad("conflicting records for one file"));
    }
    return {};
}

// Walks `bytes` from the header, accepting every valid record and skipping anything else (data
// in off / checkpoint mode, superseded trailers, damage). With `decode`, solid frames are
// decoded as far as they are present.
std::expected<Scan, Error> scan(std::span<const std::byte> bytes, const Header &h, bool decode,
                                const Presence *presence = nullptr) {
    Scan s;
    std::size_t p = header_bytes;
    std::uint64_t region_start = p; // where the data covered by the next CKP may start
    while (true) {
        std::size_t q = 0;
        const auto r = find_record(bytes, p, q);
        if (!r) {
            break;
        }
        Reader b{r->body, 8};
        p = q + 1; // where to look next if this record turns out unusable
        if (r->type == rec_gen) {
            auto g = parse_gen_body(r->body, h);
            if (!g || s.gens.contains(g->index)) {
                continue;
            }
            const auto ds = check_gen_dicts(bytes, *g, r->end, nullptr);
            s.record_bytes[rec_gen] += r->end - q;
            if (!ds) {
                p = r->end; // its dictionaries are cut or damaged: its data cannot be decoded
                region_start = p;
                continue;
            }
            s.data_start[g->index] = *ds;
            s.gens.emplace(g->index, std::move(*g));
            p = static_cast<std::size_t>(*ds);
            region_start = p;
            continue;
        }
        const auto gen = b.get(4);
        if (!gen || !s.gens.contains(static_cast<std::uint32_t>(*gen))) {
            continue;
        }
        const auto &g = s.gens.at(static_cast<std::uint32_t>(*gen));
        if (r->type == rec_file && !h.solid() && h.redundancy == red_file) {
            const auto index = b.get(4);
            if (!index) {
                continue;
            }
            auto e = read_file_info(b, g, h, r->end);
            if (!e || b.at != r->body.size()) {
                continue;
            }
            std::uint64_t stored = 0;
            for (const auto &blk : e->blocks) {
                stored += blk.stored;
            }
            s.record_bytes[rec_file] += r->end - q;
            if (r->end + stored > bytes.size()) {
                break; // the file's data is cut off, and so is everything after it
            }
            if (auto a = add_entry(s, *index, std::move(*e)); !a) {
                return std::unexpected(a.error());
            }
            p = static_cast<std::size_t>(r->end + stored);
            region_start = p;
        } else if (r->type == rec_checkpoint && !h.solid() && h.redundancy == red_checkpoint) {
            const auto first = b.get(4), nfiles = b.get(4), covered = b.get(8), raw_len = b.get(4);
            if (!raw_len || *nfiles == 0 || *nfiles > max_files || *covered < region_start ||
                *covered > q || *raw_len == 0 || *raw_len > max_record_body) {
                continue;
            }
            std::vector<std::byte> listing(static_cast<std::size_t>(*raw_len));
            if (!research::decompress_solid(r->body.subspan(b.at), listing)) {
                continue;
            }
            Reader l{listing, 0};
            std::vector<Entry> es;
            auto at = *covered;
            for (std::uint64_t i = 0; i < *nfiles; ++i) {
                auto e = read_file_info(l, g, h, at);
                if (!e) {
                    break;
                }
                for (const auto &blk : e->blocks) {
                    at += blk.stored;
                }
                es.push_back(std::move(*e));
            }
            if (es.size() != *nfiles || l.at != listing.size() || at != q) {
                continue; // must describe exactly the data between `covered` and itself
            }
            for (std::size_t i = 0; i < es.size(); ++i) {
                if (auto a = add_entry(s, *first + i, std::move(es[i])); !a) {
                    return std::unexpected(a.error());
                }
            }
            s.checkpoints.emplace_back(static_cast<std::uint32_t>(*first),
                                       static_cast<std::uint32_t>(*nfiles));
            s.record_bytes[rec_checkpoint] += r->end - q;
            p = r->end;
            region_start = p;
        } else if (r->type == rec_frame && h.solid() && h.redundancy != red_off) {
            const auto grp = b.get(1), raw = b.get(8), stored = b.get(8), nfiles = b.get(4);
            if (!nfiles || *grp >= g.groups.size() || *raw == 0 ||
                *raw > max_frame_raw || *stored == 0 || *nfiles > max_files) {
                continue;
            }
            std::vector<std::pair<std::uint64_t, Entry>> es;
            for (std::uint64_t i = 0; i < *nfiles; ++i) {
                const auto index = b.get(4);
                auto path = index ? get_text(b, 1) : std::nullopt;
                const auto size = path ? b.get(8) : std::nullopt;
                const auto off = size ? b.get(8) : std::nullopt;
                const auto crc = off ? b.get(4) : std::nullopt;
                if (!crc || *off > *raw || *raw - *off < *size) {
                    break;
                }
                Entry e;
                e.path = std::move(*path);
                e.size = *size;
                e.gen = g.index;
                e.group = static_cast<std::uint8_t>(*grp);
                e.frame = static_cast<std::uint32_t>(s.frames.size());
                e.frame_offset = *off;
                e.file_crc = static_cast<std::uint32_t>(*crc);
                es.emplace_back(*index, std::move(e));
            }
            if (es.size() != *nfiles || b.at != r->body.size()) {
                continue;
            }
            auto avail = std::min<std::uint64_t>(*stored, bytes.size() - r->end);
            if (presence != nullptr) {
                avail = std::min(avail, presence->run(r->end)); // decode only up to a hole
            }
            s.frames.push_back({r->end, *stored, *raw, g.index, static_cast<std::uint8_t>(*grp)});
            s.frame_raw.emplace_back();
            s.frame_produced.push_back(0);
            if (decode && avail > 0) {
                auto &out = s.frame_raw.back();
                out.resize(static_cast<std::size_t>(*raw));
                const auto in = bytes.subspan(r->end, static_cast<std::size_t>(avail));
                const auto codec = g.recipe ? g.recipe->codec : research::solid_zstd;
                if (avail == *stored) {
                    if (research::decompress_solid_codec(codec, in, out)) {
                        s.frame_produced.back() = out.size();
                    }
                } else if (auto n = research::decompress_solid_prefix_codec(codec, in, out)) {
                    s.frame_produced.back() = *n;
                }
            }
            for (auto &[index, e] : es) {
                if (auto a = add_entry(s, index, std::move(e)); !a) {
                    return std::unexpected(a.error());
                }
            }
            s.record_bytes[rec_frame] += r->end - q;
            p = static_cast<std::size_t>(r->end + avail);
            region_start = p;
        }
    }
    return s;
}

// ---- trailer ------------------------------------------------------------------------------------
std::vector<std::byte> trailer_bytes(const Model &m) {
    std::vector<std::byte> t;
    put(t, seedarc::experimental::crc32c(header_of(m.header)),
        4); // the header has no CRC of its own
    put(t, m.entries.size(), 4);
    put(t, m.gens.size(), 4);
    for (const auto &g : m.gens) {
        put(t, g.record_offset, 8);
        put(t, g.files_after, 4);
        put(t, g.body.size(), 4);
        t.insert(t.end(), g.body.begin(), g.body.end());
    }
    if (m.header.explicit_groups()) {
        for (const auto &e : m.entries) {
            t.push_back(static_cast<std::byte>(e.group));
        }
    }
    for (const auto &e : m.entries) {
        put_text(t, e.path);
        put(t, e.size, 8);
        if (m.header.solid()) {
            put(t, e.frame, 4);
            put(t, e.frame_offset, 8);
            put(t, e.file_crc, 4);
        } else {
            put(t, e.blocks.size(), 4);
            for (const auto &b : e.blocks) {
                put(t, b.offset, 8);
                put(t, b.stored, 4);
                t.push_back(static_cast<std::byte>(b.kind));
                put(t, b.crc, 4);
            }
        }
    }
    if (m.header.solid()) {
        put(t, m.frames.size(), 4);
        for (const auto &f : m.frames) {
            put(t, f.offset, 8);
            put(t, f.stored, 8);
            put(t, f.raw, 8);
            put(t, f.gen, 4);
            t.push_back(static_cast<std::byte>(f.group));
        }
    }
    return t;
}
// ADR-0010 stored form of a trailer: `raw length (8) | one zstd-19 frame` (content size
// recorded, no checksum, no dictionary); the footer CRC covers these stored bytes.
std::expected<std::vector<std::byte>, Error> zstd_trailer_encode(std::span<const std::byte> raw) {
    if (raw.empty() || raw.size() > max_trailer_raw) {
        return std::unexpected(Error{ErrorCode::resource_limit, "trailer too large to compress"});
    }
    auto frame = research::compress_solid(raw, trailer_zstd_level);
    if (!frame) {
        return std::unexpected(frame.error());
    }
    std::vector<std::byte> stored;
    stored.reserve(8 + frame->size());
    put(stored, raw.size(), 8);
    stored.insert(stored.end(), frame->begin(), frame->end());
    return stored;
}
// The reverse: the raw length must be within max_trailer_raw before the buffer is allocated,
// and the rest must be exactly one zstd frame of exactly that content size (no dictionary,
// bounded window, nothing after it; research::decompress_solid checks all of these).
std::expected<std::vector<std::byte>, Error> zstd_trailer_decode(std::span<const std::byte> stored) {
    Reader r{stored, 0};
    const auto raw = r.get(8);
    if (!raw || *raw == 0 || stored.size() == 8) {
        return std::unexpected(bad("bad compressed trailer"));
    }
    if (*raw > max_trailer_raw) {
        return std::unexpected(Error{ErrorCode::resource_limit, "trailer too large"});
    }
    std::vector<std::byte> out(static_cast<std::size_t>(*raw));
    if (auto d = research::decompress_solid(stored.subspan(8), out); !d) {
        return std::unexpected(Error{ErrorCode::integrity_error,
                                     "research container v4: bad compressed trailer: " + d.error().message});
    }
    return out;
}
// The trailer as parse_index reads it: the stored bytes themselves, or their decoded form.
struct TrailerView {
    std::vector<std::byte> decoded;
    std::span<const std::byte> bytes;
};
std::expected<TrailerView, Error> trailer_view(const Header &h, std::span<const std::byte> stored) {
    TrailerView v;
    if (!h.zstd_trailer()) {
        v.bytes = stored;
        return v;
    }
    auto d = zstd_trailer_decode(stored);
    if (!d) {
        return std::unexpected(d.error());
    }
    v.decoded = std::move(*d);
    v.bytes = v.decoded;
    return v;
}
// Appends the trailer (stored as the header says) and the footer. `base`: the container bytes
// already written before `out` (the streaming writer keeps only the tail in memory).
std::expected<void, Error> finish_container(std::vector<std::byte> &out, Model &m, std::uint64_t base = 0) {
    m.trailer_offset = base + out.size();
    auto t = trailer_bytes(m);
    m.trailer_raw_bytes = t.size();
    if (m.header.zstd_trailer()) {
        auto stored = zstd_trailer_encode(t);
        if (!stored) {
            return std::unexpected(stored.error());
        }
        t = std::move(*stored);
    }
    if (t.size() > std::numeric_limits<std::uint32_t>::max()) {
        return std::unexpected(Error{ErrorCode::resource_limit, "trailer too large"});
    }
    out.insert(out.end(), t.begin(), t.end());
    put(out, m.trailer_offset, 8);
    put(out, t.size(), 4);
    put(out, seedarc::experimental::crc32c(t), 4);
    const auto f = as_bytes(footer_magic);
    out.insert(out.end(), f.begin(), f.end());
    return {};
}

// The footer's view of the trailer.
struct FooterInfo {
    std::uint64_t trailer_offset = 0, trailer_size = 0;
    std::uint32_t trailer_crc = 0;
};
// `footer` is the last footer_bytes of a container of `container_size` bytes.
std::expected<FooterInfo, Error> parse_footer(std::span<const std::byte> footer,
                                              std::uint64_t container_size) {
    if (footer.size() != footer_bytes || container_size < header_bytes + footer_bytes ||
        std::memcmp(footer.data() + footer_bytes - footer_magic.size(), footer_magic.data(),
                    footer_magic.size()) != 0) {
        return std::unexpected(bad("bad footer magic"));
    }
    Reader f{footer, 0};
    const auto toff = f.get(8), tsize = f.get(4), tcrc = f.get(4);
    const auto footer_at = container_size - footer_bytes;
    if (!tcrc || *toff < header_bytes || *toff > footer_at || footer_at - *toff != *tsize) {
        return std::unexpected(bad("bad footer"));
    }
    return FooterInfo{*toff, *tsize, static_cast<std::uint32_t>(*tcrc)};
}

// ADR-0006 §2.4: a recipe generation's frames must be exactly what the writer's greedy rule
// gives for its recipe (per group, files in generation order, flush before a file that does not
// fit; an all-empty frame holds one zero byte). Otherwise, the label could disagree with the data.
std::expected<void, Error> check_recipe_frames(const Model &m, const Gen &g) {
    const auto limit = recipe_frame_limit(*g.recipe);
    std::vector<std::size_t> own;
    for (std::size_t i = 0; i < m.frames.size(); ++i) {
        if (m.frames[i].gen == g.index) {
            own.push_back(i);
        }
    }
    const auto mismatch = [] {
        return std::unexpected(bad("solid frames do not follow the generation's recipe"));
    };
    // ADR-0008 dedup: every file counts towards the frame budget; only non-alias files add frame
    // bytes and must be laid out in order. An alias is any entry not at the next in-order position;
    // it must repeat (frame, offset, size, CRC) of an earlier non-alias, non-empty entry of the
    // same generation and group. Without dedup no alias is allowed.
    std::size_t next = 0;
    for (std::size_t grp = 0; grp < g.groups.size(); ++grp) {
        std::uint64_t joined = 0, budget = 0;
        bool any = false;
        std::map<std::pair<std::uint32_t, std::uint64_t>, const Entry *> placed;
        const auto flush = [&] {
            if (!any) {
                return true;
            }
            if (next >= own.size()) {
                return false;
            }
            const auto &f = m.frames[own[next]];
            if (f.group != grp || f.raw != std::max<std::uint64_t>(joined, 1)) {
                return false;
            }
            ++next;
            joined = 0;
            budget = 0;
            any = false;
            return true;
        };
        for (std::uint32_t i = g.first_file; i < g.files_after; ++i) {
            const auto &e = m.entries[i];
            if (e.group != grp) {
                continue;
            }
            if (e.size > limit || (e.size > limit - budget && !flush())) {
                return mismatch();
            }
            if (next >= own.size()) {
                return mismatch();
            }
            any = true;
            budget += e.size;
            if (e.frame == own[next] && e.frame_offset == joined) {
                if (e.size > 0) {
                    placed.emplace(std::pair{e.frame, e.frame_offset}, &e);
                }
                joined += e.size;
                continue;
            }
            const auto first = placed.find({e.frame, e.frame_offset});
            if (!g.recipe->dedup || e.size == 0 || first == placed.end() || first->second->size != e.size ||
                first->second->file_crc != e.file_crc) {
                return mismatch();
            }
        }
        if (!flush()) {
            return mismatch();
        }
    }
    if (next != own.size()) {
        return mismatch();
    }
    return {};
}

// A GEN record fetched from wherever the container lives (offsets absolute).
struct GenRecord {
    std::vector<std::byte> body;
    std::uint64_t end = 0;
};
using GenFetch = std::function<std::optional<GenRecord>(std::uint64_t offset)>;

// Interprets a checksum-verified trailer. Every GEN record is fetched at the offset the trailer
// names and must equal its trailer copy; dictionaries are checked inside `dict_bytes` (the
// container prefix before the trailer; an empty span when only an index was read, which fails
// closed for any generation that has dictionaries). This step needs no payload bytes; parse()
// adds the cross-check against a scan of every record.
std::expected<Model, Error> parse_index(const Header &header, std::uint32_t header_crc,
                                        std::span<const std::byte> trailer,
                                        std::uint64_t trailer_offset, const GenFetch &fetch_gen,
                                        std::span<const std::byte> dict_bytes,
                                        double *manifest_ms = nullptr) {
    Model m;
    m.header = header;
    m.trailer_offset = trailer_offset;
    const auto &h = m.header;
    Reader t{trailer, 0};
    const auto hcrc = t.get(4), count = t.get(4), ngens = t.get(4);
    if (!ngens || *hcrc != header_crc || *count > max_files || *ngens == 0 ||
        *ngens > max_generations) {
        return std::unexpected(bad("bad counts"));
    }
    std::uint32_t prev_after = 0;
    for (std::uint64_t i = 0; i < *ngens; ++i) {
        const auto off = t.get(8), after = t.get(4), blen = t.get(4);
        if (!blen || *blen > max_record_body || trailer.size() - t.at < *blen) {
            return std::unexpected(bad("bad generation entry"));
        }
        const auto copy = trailer.subspan(t.at, static_cast<std::size_t>(*blen));
        t.at += static_cast<std::size_t>(*blen);
        const auto rec = *off < trailer_offset ? fetch_gen(*off) : std::nullopt;
        if (!rec || !std::ranges::equal(rec->body, copy)) {
            return std::unexpected(bad("generation record differs from its trailer copy"));
        }
        auto g = parse_gen_body(copy, h);
        if (!g) {
            return std::unexpected(g.error());
        }
        if (g->index != i || g->first_file != prev_after || *after <= prev_after ||
            *after > *count || (!m.gens.empty() && *off < m.data_start.back())) {
            return std::unexpected(bad("bad generation order"));
        }
        const auto ds = check_gen_dicts(dict_bytes, *g, rec->end, &m.gens);
        if (!ds) {
            return std::unexpected(ds.error());
        }
        g->files_after = static_cast<std::uint32_t>(*after);
        prev_after = g->files_after;
        m.data_start.push_back(*ds);
        m.gens.push_back(std::move(*g));
    }
    if (prev_after != *count) {
        return std::unexpected(bad("generations do not cover every file"));
    }
    const auto region_end = [&](std::uint32_t gi) {
        return gi + 1 < m.gens.size() ? m.gens[gi + 1].record_offset : m.trailer_offset;
    };
    std::vector<std::uint8_t> explicit_groups;
    if (h.explicit_groups()) {
        if (trailer.size() - t.at < *count) {
            return std::unexpected(bad("truncated group bytes"));
        }
        for (std::uint64_t i = 0; i < *count; ++i) {
            explicit_groups.push_back(static_cast<std::uint8_t>(*t.get(1)));
        }
    }
    std::uint64_t total = 0;
    std::vector<std::string> paths;
    std::uint32_t gi = 0;
    for (std::uint64_t i = 0; i < *count; ++i) {
        while (i >= m.gens[gi].files_after) {
            ++gi;
        }
        const auto &g = m.gens[gi];
        Entry e;
        auto path = get_text(t, 1);
        const auto size = path ? t.get(8) : std::nullopt;
        if (!size || *size > max_input) {
            return std::unexpected(bad("bad entry"));
        }
        e.path = std::move(*path);
        e.size = *size;
        e.gen = gi;
        total += e.size;
        if (h.solid()) {
            const auto frame = t.get(4), off = t.get(8), crc = t.get(4);
            if (!crc) {
                return std::unexpected(bad("bad solid entry"));
            }
            e.frame = static_cast<std::uint32_t>(*frame);
            e.frame_offset = *off;
            e.file_crc = static_cast<std::uint32_t>(*crc);
        } else {
            e.group = h.seed() ? group_of(g, e.path, e.size)
                               : explicit_groups[static_cast<std::size_t>(i)];
            if (e.group >= g.groups.size()) {
                return std::unexpected(bad("bad file group"));
            }
            const bool has_dict = g.groups[e.group].dict_size != 0;
            const auto blocks = t.get(4);
            if (!blocks || *blocks != (*size + chunk - 1) / chunk) {
                return std::unexpected(bad("bad block count"));
            }
            for (std::uint64_t b = 0; b < *blocks; ++b) {
                const auto off = t.get(8), stored = t.get(4), kind = t.get(1), crc = t.get(4);
                const auto raw = std::min<std::uint64_t>(chunk, *size - b * chunk);
                if (!crc || *kind > kind_zstd_dict || *stored == 0 || *stored > raw ||
                    (*kind == kind_store) != (*stored == raw) ||
                    (*kind == kind_zstd_dict && !has_dict) || (*kind == kind_zstd && has_dict) ||
                    *off < m.data_start[gi] || *off > region_end(gi) ||
                    region_end(gi) - *off < *stored) {
                    return std::unexpected(bad("bad block"));
                }
                e.blocks.push_back({*off, static_cast<std::uint32_t>(*stored),
                                    static_cast<std::uint8_t>(*kind),
                                    static_cast<std::uint32_t>(*crc)});
            }
        }
        paths.push_back(e.path);
        m.entries.push_back(std::move(e));
    }
    if (total > max_input) {
        return std::unexpected(Error{ErrorCode::resource_limit, "container content too large"});
    }
    if (h.solid()) {
        const auto nframes = t.get(4);
        if (!nframes || *nframes > max_files) {
            return std::unexpected(bad("bad frame count"));
        }
        for (std::uint64_t i = 0; i < *nframes; ++i) {
            const auto off = t.get(8), stored = t.get(8), raw = t.get(8), fgen = t.get(4),
                       group = t.get(1);
            if (!group || *fgen >= m.gens.size() || *group >= m.gens[*fgen].groups.size() ||
                *off < m.data_start[*fgen] ||
                *off > region_end(static_cast<std::uint32_t>(*fgen)) ||
                region_end(static_cast<std::uint32_t>(*fgen)) - *off < *stored || *stored == 0 ||
                *raw == 0 || *raw > max_frame_raw) {
                return std::unexpected(bad("bad frame"));
            }
            m.frames.push_back({*off, *stored, *raw, static_cast<std::uint32_t>(*fgen),
                                static_cast<std::uint8_t>(*group)});
        }
        for (auto &e : m.entries) {
            if (e.frame >= m.frames.size() || m.frames[e.frame].gen != e.gen ||
                e.frame_offset > m.frames[e.frame].raw ||
                m.frames[e.frame].raw - e.frame_offset < e.size) {
                return std::unexpected(bad("solid entry outside its frame"));
            }
            e.group = m.frames[e.frame].group;
            if (h.revision == 5 && e.group != group_of(m.gens[e.gen], e.path, e.size)) {
                return std::unexpected(bad("solid strategy and frame group disagree"));
            }
        }
        for (const auto &g : m.gens) {
            if (g.recipe) {
                if (auto ok = check_recipe_frames(m, g); !ok) {
                    return std::unexpected(ok.error());
                }
            }
        }
    }
    if (t.at != trailer.size()) {
        return std::unexpected(bad("trailing bytes in the trailer"));
    }
    const auto manifest_start = wall_ms();
    if (auto ok = check_manifest(paths); !ok) {
        return std::unexpected(ok.error());
    }
    if (manifest_ms != nullptr) {
        *manifest_ms = wall_ms() - manifest_start;
    }
    return m;
}

// Bounded, strict parse of the whole container (footer -> trailer -> records), cross-checked
// against a scan of the records; any difference is an error.
std::expected<Model, Error> parse(std::span<const std::byte> bytes) {
    auto header = parse_header(bytes);
    if (!header) {
        return std::unexpected(header.error());
    }
    if (bytes.size() < header_bytes + footer_bytes) {
        return std::unexpected(bad("bad footer magic"));
    }
    const auto footer = parse_footer(bytes.last(footer_bytes), bytes.size());
    if (!footer) {
        return std::unexpected(footer.error());
    }
    const auto trailer = bytes.subspan(static_cast<std::size_t>(footer->trailer_offset),
                                       static_cast<std::size_t>(footer->trailer_size));
    if (seedarc::experimental::crc32c(trailer) != footer->trailer_crc) {
        return std::unexpected(bad("trailer checksum mismatch"));
    }
    const auto view = trailer_view(*header, trailer);
    if (!view) {
        return std::unexpected(view.error());
    }
    const auto body_bytes = bytes.first(static_cast<std::size_t>(footer->trailer_offset));
    const GenFetch fetch = [&](std::uint64_t off) -> std::optional<GenRecord> {
        const auto rec = read_record(body_bytes, static_cast<std::size_t>(off));
        if (!rec || rec->type != rec_gen) {
            return std::nullopt;
        }
        return GenRecord{{rec->body.begin(), rec->body.end()}, rec->end};
    };
    auto parsed = parse_index(*header, seedarc::experimental::crc32c(bytes.first(header_bytes)),
                              view->bytes, footer->trailer_offset, fetch, body_bytes);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    auto &m = *parsed;
    m.trailer_raw_bytes = view->bytes.size();
    const auto &h = m.header;
    // Cross-check: the records must describe exactly what the trailer says.
    auto s = scan(body_bytes, h, false);
    if (!s) {
        return std::unexpected(s.error());
    }
    if (s->gens.size() != m.gens.size()) {
        return std::unexpected(bad("generation records differ from the trailer"));
    }
    for (const auto &g : m.gens) {
        const auto it = s->gens.find(g.index);
        if (it == s->gens.end() || it->second.body != g.body) {
            return std::unexpected(bad("generation records differ from the trailer"));
        }
    }
    const bool listed = h.redundancy != red_off;
    if (s->entries.size() != (listed ? m.entries.size() : 0) ||
        s->frames != (listed ? m.frames : std::vector<Frame>{})) {
        return std::unexpected(bad("redundancy records differ from the trailer"));
    }
    for (const auto &[index, e] : s->entries) {
        if (index >= m.entries.size() || m.entries[index] != e) {
            return std::unexpected(bad("redundancy records differ from the trailer"));
        }
    }
    if (h.redundancy == red_checkpoint && !h.solid()) {
        // Checkpoints must sit where the header's checkpoint size puts them. (Solid mode has
        // one FRM record per frame at every level but off.)
        std::vector<std::pair<std::uint32_t, std::uint32_t>> want;
        for (const auto &g : m.gens) {
            std::uint32_t first = g.first_file;
            std::uint64_t pending = 0;
            for (std::uint32_t i = g.first_file; i < g.files_after; ++i) {
                for (const auto &b : m.entries[i].blocks) {
                    pending += b.stored;
                }
                if (pending >= h.checkpoint_bytes || i + 1 == g.files_after) {
                    want.emplace_back(first, i + 1 - first);
                    first = i + 1;
                    pending = 0;
                }
            }
        }
        if (s->checkpoints != want) {
            return std::unexpected(bad("checkpoints are not where the header puts them"));
        }
    }
    m.record_bytes = s->record_bytes;
    return std::move(*parsed);
}
