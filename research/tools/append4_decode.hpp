// SPDX-License-Identifier: GPL-3.0-or-later
// Decoding and prefix/damage recovery, included inside append4_study.cpp's anonymous namespace (moved verbatim, REF-001).
// ---- decoding -----------------------------------------------------------------------------------
// Dictionary decoders by (offset, size): one per distinct dictionary in the container.
using DecoderCache = std::map<std::pair<std::uint64_t, std::uint32_t>, research::DictionaryDecoder>;

template <class Consumer>
std::expected<void, Error> visit_blocks(const Entry &e, const GenGroup &grp,
                                        std::span<const std::byte> bytes, DecoderCache &cache,
                                        Consumer &&consume) {
    research::DictionaryDecoder *dict = nullptr;
    if (grp.dict_size != 0) {
        const auto key = std::pair{grp.dict_offset, grp.dict_size};
        auto it = cache.find(key);
        if (it == cache.end()) {
            auto created = research::DictionaryDecoder::create(
                bytes.subspan(static_cast<std::size_t>(grp.dict_offset), grp.dict_size));
            if (!created) {
                return std::unexpected(created.error());
            }
            it = cache.emplace(key, std::move(*created)).first;
        }
        dict = &it->second;
    }
    codec::Decoder plain;
    // Only the exact decoded destination is read below; codecs must fill it before success.
    std::array<std::byte, chunk> scratch;
    std::size_t at = 0;
    for (const auto &b : e.blocks) {
        if (at >= e.size) {
            return std::unexpected(bad("too many blocks for file"));
        }
        const auto raw = std::min<std::size_t>(chunk, static_cast<std::size_t>(e.size) - at);
        if (b.offset > bytes.size() || bytes.size() - b.offset < b.stored) {
            return std::unexpected(bad("block outside the container"));
        }
        const auto in = bytes.subspan(static_cast<std::size_t>(b.offset), b.stored);
        const auto dst = std::span{scratch}.first(raw);
        if (b.kind == kind_store) {
            if (in.size() != dst.size()) {
                return std::unexpected(bad("stored block size mismatch"));
            }
            std::ranges::copy(in, dst.begin());
        } else if (b.kind == kind_zstd) {
            if (auto r = plain.decode(codec::zstd_id, in, dst); !r) {
                return std::unexpected(r.error());
            }
        } else if (dict == nullptr) {
            return std::unexpected(bad("dictionary block without a dictionary"));
        } else if (auto r = dict->decode(in, dst); !r) {
            return std::unexpected(r.error());
        }
        if (seedarc::experimental::crc32c(dst) != b.crc) {
            return std::unexpected(bad("block crc mismatch"));
        }
        if (auto r = consume(at, std::span<const std::byte>{dst}); !r) {
            return r;
        }
        at += raw;
    }
    if (at != e.size) {
        return std::unexpected(bad("file blocks do not cover its size"));
    }
    // Also visit empty files, and let a consumer observe end-of-file without retaining bytes.
    return consume(at, std::span<const std::byte>{});
}

std::expected<std::vector<std::byte>, Error> decode_blocks(const Entry &e, const GenGroup &grp,
                                                           std::span<const std::byte> bytes,
                                                           DecoderCache &cache) {
    std::vector<std::byte> file(static_cast<std::size_t>(e.size));
    auto r = visit_blocks(
        e, grp, bytes, cache,
        [&](std::size_t at, std::span<const std::byte> raw) -> std::expected<void, Error> {
            std::ranges::copy(raw, file.begin() + static_cast<std::ptrdiff_t>(at));
            return {};
        });
    if (!r) {
        return std::unexpected(r.error());
    }
    return file;
}

// The codec of a solid frame: its generation's recipe, or Zstd for mapping revision 2.
std::uint32_t gen_codec(const Gen &g) { return g.recipe ? g.recipe->codec : research::solid_zstd; }
std::uint32_t frame_codec(const Model &m, const Frame &f) { return gen_codec(m.gens[f.gen]); }

std::expected<std::vector<std::byte>, Error> decode_frame(const Model &m, const Frame &f,
                                                          std::span<const std::byte> bytes) {
    std::vector<std::byte> raw(static_cast<std::size_t>(f.raw));
    const auto frame =
        bytes.subspan(static_cast<std::size_t>(f.offset), static_cast<std::size_t>(f.stored));
    if (auto r = research::decompress_solid_codec(frame_codec(m, f), frame, raw); !r) {
        return std::unexpected(r.error());
    }
    return raw;
}

// Visit every block/frame and validate every CRC. A subset comparison must still validate old
// payloads: append is not permitted to copy corrupt old content into a purportedly valid output.
template <class Consumer>
std::expected<void, Error> visit_decoded(const Model &m, std::span<const std::byte> bytes,
                                         Consumer &&consume) {
    if (m.header.solid()) {
        std::vector<std::vector<const Entry *>> entries(m.frames.size());
        for (const auto &e : m.entries) {
            if (e.frame >= entries.size()) {
                return std::unexpected(bad("file frame index out of range"));
            }
            entries[e.frame].push_back(&e);
        }
        for (std::size_t frame = 0; frame < m.frames.size(); ++frame) {
            auto r = decode_frame(m, m.frames[frame], bytes);
            if (!r) {
                return std::unexpected(r.error());
            }
            for (const auto *e : entries[frame]) {
                if (e->frame_offset > r->size() || e->size > r->size() - e->frame_offset) {
                    return std::unexpected(bad("file outside decoded frame"));
                }
                const auto view = std::span<const std::byte>{*r}.subspan(
                    static_cast<std::size_t>(e->frame_offset), static_cast<std::size_t>(e->size));
                if (seedarc::experimental::crc32c(view) != e->file_crc) {
                    return std::unexpected(bad("file crc mismatch"));
                }
                if (auto checked = consume(*e, 0, view); !checked) {
                    return checked;
                }
            }
        }
        return {};
    }
    for (DecoderCache cache; const auto &e : m.entries) {
        auto r = visit_blocks(
            e, m.gens[e.gen].groups[e.group], bytes, cache,
            [&](std::size_t at, std::span<const std::byte> raw) { return consume(e, at, raw); });
        if (!r) {
            return r;
        }
    }
    return {};
}

std::expected<std::map<std::string, std::vector<std::byte>>, Error>
decode_all(const Model &m, std::span<const std::byte> bytes) {
    std::map<std::string, std::vector<std::byte>> out;
    auto r = visit_decoded(m, bytes,
                           [&](const Entry &e, std::size_t at,
                               std::span<const std::byte> raw) -> std::expected<void, Error> {
                               auto [it, inserted] = out.try_emplace(e.path);
                               if (inserted) {
                                   it->second.resize(static_cast<std::size_t>(e.size));
                               }
                               std::ranges::copy(raw, it->second.begin() +
                                                          static_cast<std::ptrdiff_t>(at));
                               return {};
                           });
    if (!r) {
        return std::unexpected(r.error());
    }
    return out;
}

std::expected<void, Error> byte_exact(const std::vector<InputFile> &files, const Model &m,
                                      std::span<const std::byte> bytes, bool require_all = true) {
    if (require_all && m.entries.size() != files.size()) {
        return std::unexpected(bad("file count differs from input"));
    }
    std::map<std::string_view, const std::vector<std::byte> *, std::less<>> expected;
    for (const auto &f : files) {
        if (!expected.emplace(f.path, &f.data).second) {
            return std::unexpected(bad("duplicate comparison file"));
        }
    }
    std::set<std::string_view> seen;
    auto r = visit_decoded(
        m, bytes,
        [&](const Entry &e, std::size_t at,
            std::span<const std::byte> raw) -> std::expected<void, Error> {
            const auto it = expected.find(e.path);
            if (it == expected.end()) {
                return require_all ? std::unexpected(bad("file missing from comparison"))
                                   : std::expected<void, Error>{};
            }
            const auto &data = *it->second;
            if (data.size() != e.size || at > data.size() || raw.size() > data.size() - at ||
                !std::ranges::equal(raw, std::span{data}.subspan(at, raw.size()))) {
                return std::unexpected(bad("round trip mismatch"));
            }
            seen.insert(it->first);
            return {};
        });
    if (!r) {
        return r;
    }
    if (seen.size() != expected.size()) {
        return std::unexpected(bad("comparison file missing from archive"));
    }
    return {};
}

// ---- recovery from a prefix or a damaged file ---------------------------------------------------
struct Recovery {
    bool header_ok = false;
    std::map<std::string, std::vector<std::byte>> files;
    std::uint64_t from_trailer = 0, from_records = 0, unreadable = 0;
};
std::expected<Recovery, Error> recover(std::span<const std::byte> bytes,
                                       const Presence *presence = nullptr) {
    Recovery out;
    auto header = parse_header(bytes);
    if (!header) {
        return out; // not even the header: nothing can be read
    }
    if (header->revision == 5) {
        return std::unexpected(bad("recovery is not implemented for solid strategy revision 5"));
    }
    out.header_ok = true;
    std::uint64_t total = 0;
    const auto add = [&](const std::string &path,
                         std::vector<std::byte> data) -> std::expected<bool, Error> {
        const auto it = out.files.find(path);
        if (it != out.files.end()) {
            if (it->second != data) {
                return std::unexpected(bad("conflicting copies of a recovered file"));
            }
            return false;
        }
        total += data.size();
        if (total > max_input) {
            return std::unexpected(Error{ErrorCode::resource_limit, "recovery too large"});
        }
        out.files.emplace(path, std::move(data));
        return true;
    };
    // 1. The newest trailer that is intact in this prefix (the current one, or a superseded one
    //    from an earlier generation).
    const auto fm = as_bytes(footer_magic);
    std::vector<std::size_t> footers;
    for (auto it = bytes.begin();
         (it = std::search(it, bytes.end(), fm.begin(), fm.end())) != bytes.end(); ++it) {
        footers.push_back(static_cast<std::size_t>(it - bytes.begin()));
    }
    for (auto f = footers.rbegin(); f != footers.rend(); ++f) {
        auto m = parse(bytes.first(*f + footer_magic.size()));
        if (!m) {
            continue;
        }
        std::vector<std::optional<std::vector<std::byte>>> frames(m->frames.size());
        for (DecoderCache cache; const auto &e : m->entries) {
            std::expected<std::vector<std::byte>, Error> data = std::unexpected(bad("unread"));
            if (m->header.solid()) {
                auto &raw = frames[e.frame];
                if (!raw) {
                    const auto &fr = m->frames[e.frame];
                    raw = std::vector<std::byte>{};
                    if (covered(presence, fr.offset, fr.stored)) {
                        if (auto r = decode_frame(*m, fr, bytes)) {
                            raw = std::move(*r);
                        }
                    }
                }
                const auto view = std::span{*raw};
                if (view.size() >= e.frame_offset + e.size) {
                    const auto cut = view.subspan(static_cast<std::size_t>(e.frame_offset),
                                                  static_cast<std::size_t>(e.size));
                    if (seedarc::experimental::crc32c(cut) == e.file_crc) {
                        data = std::vector<std::byte>{cut.begin(), cut.end()};
                    }
                }
            } else if (blocks_present(presence, e.blocks)) {
                data = decode_blocks(e, m->gens[e.gen].groups[e.group], bytes, cache);
            }
            if (!data) {
                ++out.unreadable;
                continue;
            }
            auto added = add(e.path, std::move(*data));
            if (!added) {
                return std::unexpected(added.error());
            }
            out.from_trailer += *added ? 1 : 0;
        }
        break;
    }
    // 2. Every valid record, front to back.
    auto s = scan(bytes, *header, true, presence);
    if (!s) {
        return std::unexpected(s.error());
    }
    for (DecoderCache cache; const auto &e : s->entries | std::views::values) {
        std::expected<std::vector<std::byte>, Error> data = std::unexpected(bad("unread"));
        if (header->solid()) {
            const auto &raw = s->frame_raw[e.frame];
            if (s->frame_produced[e.frame] >= e.frame_offset + e.size) {
                const auto cut = std::span{raw}.subspan(static_cast<std::size_t>(e.frame_offset),
                                                        static_cast<std::size_t>(e.size));
                if (seedarc::experimental::crc32c(cut) == e.file_crc) {
                    data = std::vector<std::byte>{cut.begin(), cut.end()};
                }
            }
        } else if (blocks_present(presence, e.blocks)) {
            data = decode_blocks(e, s->gens.at(e.gen).groups[e.group], bytes, cache);
        }
        if (!data) {
            ++out.unreadable;
            continue;
        }
        auto added = add(e.path, std::move(*data));
        if (!added) {
            return std::unexpected(added.error());
        }
        out.from_records += *added ? 1 : 0;
    }
    std::vector<std::string> paths;
    for (const auto &path : out.files | std::views::keys) {
        paths.push_back(path);
    }
    if (auto ok = check_manifest(paths); !ok) {
        return std::unexpected(ok.error());
    }
    return out;
}
