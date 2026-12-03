// SPDX-License-Identifier: GPL-3.0-or-later
// DEV-048: recipe-pack with streamed input and output, included inside append4_study.cpp's
// anonymous namespace (after the solid encoder, before recipe_commands.hpp).
//
// The in-memory pack reads the whole tree, keeps every encoded frame until layout and verifies
// against the tree in memory. Here only the list of paths and sizes is held: a first pass reads
// each file in chunks for its CRC32C (and compares dedup candidates chunk by chunk); each frame
// reads its members from disk when it is encoded (checking each file against the planned CRC)
// and is written to `OUT.partial` in frame order; afterwards the archive is read back, decoded
// frame by frame and compared with the files on disk, and only then renamed to OUT. Same frame
// plan, dedup and layout code as the in-memory path, so the archive bytes are the same.
// Only fresh one-generation recipe packs stream; append, consolidate and the older modes still
// read their inputs into memory.

struct StreamFile {
    std::string path; // UTF-8, '/' separated, relative (as read_tree)
    fs::path source;  // where to read it
    std::uint64_t size = 0;
};

// read_tree's enumeration and limits without the contents: regular files only (no symlinks),
// sorted by UTF-8 path, at most max_files and max_input bytes in total.
std::expected<std::vector<StreamFile>, Error> list_tree(const fs::path &root) {
    std::vector<StreamFile> files;
    std::uint64_t total = 0;
    std::error_code ec;
    fs::recursive_directory_iterator it(root, ec), end;
    if (ec) { // e.g. a missing input directory: not an empty tree
        return std::unexpected(Error{ErrorCode::io_error, "cannot enumerate input"});
    }
    for (; it != end; it.increment(ec)) {
        if (ec) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot enumerate input"});
        }
        if (it->is_symlink() || !it->is_regular_file()) {
            continue;
        }
        const auto size = fs::file_size(it->path(), ec);
        if (ec || size > max_input) {
            return std::unexpected(Error{ErrorCode::resource_limit, "input file too large"});
        }
        total += size;
        if (files.size() == max_files || total > max_input) {
            return std::unexpected(Error{ErrorCode::resource_limit, "input too large"});
        }
        files.push_back({utf8(fs::relative(it->path(), root)), it->path(), size});
    }
    std::ranges::sort(files, {}, &StreamFile::path);
    return files;
}

constexpr std::size_t stream_chunk = std::size_t{1} << 20;

Error input_changed(const StreamFile &f) {
    return Error{ErrorCode::io_error, "input changed while packing: " + f.path};
}

// The disk-backed input of encode_solid. Every read checks the listed size (the file must end
// exactly there), and frame reads check the CRC from the first pass, so a file that changes
// while packing fails the pack instead of producing an archive that does not describe it.
struct StreamFiles {
    const std::vector<StreamFile> &files;

    std::uint64_t size(std::size_t i) const { return files[i].size; }

    template <class Each> std::expected<void, Error> chunks(std::size_t i, Each &&each) const {
        const auto &f = files[i];
        std::ifstream in(f.source, std::ios::binary);
        if (!in) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot open " + f.path});
        }
        std::vector<std::byte> buffer(static_cast<std::size_t>(
            std::min<std::uint64_t>(stream_chunk, std::max<std::uint64_t>(f.size, 1))));
        for (std::uint64_t left = f.size; left > 0;) {
            const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(left, buffer.size()));
            if (!in.read(reinterpret_cast<char *>(buffer.data()),
                         static_cast<std::streamsize>(n))) {
                return std::unexpected(input_changed(f));
            }
            if (auto r = each(std::span<const std::byte>{buffer}.first(n)); !r) {
                return r;
            }
            left -= n;
        }
        if (in.peek() != std::char_traits<char>::eof()) {
            return std::unexpected(input_changed(f));
        }
        return {};
    }

    std::expected<std::uint32_t, Error> crc(std::size_t i) const {
        seedarc::experimental::Crc32c c;
        auto r = chunks(i, [&](std::span<const std::byte> s) -> std::expected<void, Error> {
            c.update(s);
            return {};
        });
        if (!r) {
            return std::unexpected(r.error());
        }
        return c.value();
    }

    // Byte comparison of two files of equal listed size, a chunk at a time.
    std::expected<bool, Error> same(std::size_t i, std::size_t j) const {
        if (files[i].size != files[j].size) {
            return false;
        }
        std::ifstream other(files[j].source, std::ios::binary);
        if (!other) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot open " + files[j].path});
        }
        std::vector<std::byte> theirs(stream_chunk);
        bool equal = true;
        auto r = chunks(i, [&](std::span<const std::byte> mine) -> std::expected<void, Error> {
            if (!equal) {
                return {};
            }
            if (!other.read(reinterpret_cast<char *>(theirs.data()),
                            static_cast<std::streamsize>(mine.size()))) {
                return std::unexpected(input_changed(files[j]));
            }
            equal = std::ranges::equal(mine, std::span<const std::byte>{theirs}.first(mine.size()));
            return {};
        });
        if (!r) {
            return std::unexpected(r.error());
        }
        if (equal && other.peek() != std::char_traits<char>::eof()) {
            return std::unexpected(input_changed(files[j]));
        }
        return equal;
    }

    std::expected<void, Error> append(std::size_t i, std::uint32_t crc,
                                      std::vector<std::byte> &joined) const {
        const auto &f = files[i];
        const auto at = joined.size();
        joined.resize(at + static_cast<std::size_t>(f.size));
        std::ifstream in(f.source, std::ios::binary);
        if (!in) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot open " + f.path});
        }
        if (f.size != 0 && !in.read(reinterpret_cast<char *>(joined.data() + at),
                                    static_cast<std::streamsize>(f.size))) {
            return std::unexpected(input_changed(f));
        }
        if (in.peek() != std::char_traits<char>::eof() ||
            seedarc::experimental::crc32c(std::span<const std::byte>{joined}.subspan(at)) != crc) {
            return std::unexpected(input_changed(f));
        }
        return {};
    }
};

// Removes OUT.partial unless the pack succeeded.
struct PartialFile {
    fs::path path;
    bool keep = false;
    ~PartialFile() {
        if (!keep) {
            std::error_code ec;
            fs::remove(path, ec);
        }
    }
};

// Reads the written archive back (the archive, not the input: the largest buffer of the check).
std::expected<std::vector<std::byte>, Error> read_back(const fs::path &path) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    // Incompressible input may come out slightly larger than max_input.
    if (ec || size > 2 * max_input) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "written archive unreadable or too large"});
    }
    std::ifstream in(path, std::ios::binary);
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (!in || !in.read(reinterpret_cast<char *>(bytes.data()),
                        static_cast<std::streamsize>(bytes.size()))) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot read the written archive"});
    }
    return bytes;
}

// byte_exact against the files on disk: every listed file exactly once, decoded bytes equal.
std::expected<void, Error> byte_exact_disk(const std::vector<StreamFile> &files, const Model &m,
                                           std::span<const std::byte> bytes) {
    if (m.entries.size() != files.size()) {
        return std::unexpected(bad("file count differs from input"));
    }
    const StreamFiles disk{files};
    std::vector<char> seen(files.size(), 0);
    return visit_decoded(
        m, bytes,
        [&](const Entry &e, std::size_t at,
            std::span<const std::byte> raw) -> std::expected<void, Error> {
            const auto it = std::ranges::lower_bound(files, e.path, {}, &StreamFile::path);
            if (it == files.end() || it->path != e.path) {
                return std::unexpected(bad("file missing from comparison"));
            }
            const auto i = static_cast<std::size_t>(it - files.begin());
            // Solid archives hand over each file whole.
            if (seen[i] != 0 || at != 0 || it->size != e.size || raw.size() != e.size) {
                return std::unexpected(bad("round trip mismatch"));
            }
            seen[i] = 1;
            std::size_t pos = 0;
            return disk.chunks(i,
                               [&](std::span<const std::byte> piece) -> std::expected<void, Error> {
                                   if (!std::ranges::equal(piece, raw.subspan(pos, piece.size()))) {
                                       return std::unexpected(bad("round trip mismatch"));
                                   }
                                   pos += piece.size();
                                   return {};
                               });
        });
}

int cmd_recipe_pack_streamed(const std::string &mode, const SolidRecipe &recipe,
                             const fs::path &input, const fs::path &out_path) {
    const auto w = wall_ms(), c = cpu_ms();
    const auto &plan = recipe.plan;
    const auto frame_limit = recipe_frame_limit(recipe.fields);
    if (!valid_solid_plan(plan) || frame_limit == 0 || frame_limit > research::max_solid_bytes) {
        return fail(bad("solid strategy requires a canonical solid plan"));
    }
    if (fs::exists(out_path)) {
        return fail(Error{ErrorCode::output_conflict, "output exists"});
    }
    auto files = list_tree(input);
    if (!files) {
        return fail(files.error());
    }
    const auto rw = wall_ms(), rc = cpu_ms();
    const auto h = header_for(mode, red_off, 0);
    // fresh_pending + pack_bytes, from paths and sizes alone (grouping never reads contents).
    Pending p;
    p.gen.has_seed = h.seed();
    p.gen.mapping_revision = solid_recipe_revision;
    p.gen.plan = plan;
    p.gen.recipe = recipe.fields;
    std::map<std::string, std::uint64_t> key_bytes;
    std::uint64_t input_bytes = 0;
    for (const auto &f : *files) {
        key_bytes[group_key(plan.rule, f.path, f.size)] += f.size;
        input_bytes += f.size;
    }
    p.gen.grouping = grouping_by_bytes(plan, key_bytes);
    p.gen.groups.resize(p.gen.grouping.groups());
    p.new_dicts.resize(p.gen.groups.size());
    std::vector<std::uint8_t> groups;
    p.entries.resize(files->size());
    for (std::size_t i = 0; i < files->size(); ++i) {
        groups.push_back(group_of(p.gen, (*files)[i].path, (*files)[i].size));
        p.entries[i].path = (*files)[i].path;
        p.entries[i].size = (*files)[i].size;
        p.entries[i].group = groups.back();
    }
    // layout()'s generation record. A solid generation introduces no dictionaries, so the
    // record does not depend on the frames and can be written before them.
    Model m;
    m.header = h;
    auto head = header_of(h);
    Gen g = p.gen;
    g.index = 0;
    g.first_file = 0;
    g.record_offset = head.size();
    if (files->size() > max_files) {
        return fail(Error{ErrorCode::resource_limit, "too many generations or files"});
    }
    g.body = gen_body(g);
    put_record(head, rec_gen, g.body);
    m.data_start.push_back(head.size());

    PartialFile partial{fs::path{out_path} += ".partial"};
    std::ofstream out(partial.path, std::ios::binary | std::ios::out | std::ios::noreplace);
    if (!out) {
        partial.keep = true; // not ours: an existing OUT.partial is left alone
        return fail(Error{ErrorCode::output_conflict,
                          "cannot create " + utf8(partial.path) + " (exists?)"});
    }
    double write_ms = 0; // deliveries are serialised by encode_solid, so a plain sum is safe
    const auto write = [&](std::span<const std::byte> bytes) -> std::expected<void, Error> {
        const auto since = wall_ms();
        const bool ok = static_cast<bool>(out.write(reinterpret_cast<const char *>(bytes.data()),
                                                    static_cast<std::streamsize>(bytes.size())));
        write_ms += wall_ms() - since;
        if (!ok) {
            return std::unexpected(Error{ErrorCode::io_error, "write failed"});
        }
        return {};
    };
    if (auto r = write(head); !r) {
        return fail(r.error());
    }
    SolidTiming timing;
    if (auto r = encode_solid(
            p, StreamFiles{*files}, groups, frame_limit, true,
            [&](std::vector<std::byte> frame) { return write(frame); }, &timing);
        !r) {
        return fail(r.error());
    }
    const auto finish_start = wall_ms();
    // The rest of layout() and finish_container(): frames follow the record back to back.
    std::uint64_t at = head.size();
    for (auto f : p.frames) {
        f.gen = 0;
        f.offset = at;
        at += f.stored;
        m.frames.push_back(f);
    }
    for (auto &e : p.entries) {
        e.gen = 0;
        m.entries.push_back(std::move(e));
    }
    g.files_after = static_cast<std::uint32_t>(m.entries.size());
    m.gens.push_back(std::move(g));
    std::vector<std::byte> tail;
    if (auto r = finish_container(tail, m, at); !r) {
        return fail(r.error());
    }
    if (auto r = write(tail); !r) {
        return fail(r.error());
    }
    out.close();
    if (!out) {
        return fail(Error{ErrorCode::io_error, "write failed"});
    }
    const auto verify_start = wall_ms();
    const auto pack_wall = verify_start - rw, pack_cpu = cpu_ms() - rc;
    // Verification: the written file, parsed and decoded, against the files on disk.
    auto bytes = read_back(partial.path);
    if (!bytes) {
        return fail(bytes.error());
    }
    auto parsed = parse(*bytes);
    if (!parsed) {
        return fail(parsed.error());
    }
    if (auto r = byte_exact_disk(*files, *parsed, *bytes); !r) {
        return fail(r.error());
    }
    // No replacement: OUT must still not exist (same check as write_new).
    std::error_code ec;
    if (fs::exists(out_path, ec) || ec) {
        return fail(Error{ErrorCode::output_conflict, "output exists"});
    }
    fs::rename(partial.path, out_path, ec);
    if (ec) {
        return fail(Error{ErrorCode::io_error, "cannot rename " + utf8(partial.path)});
    }
    partial.keep = true;
    const auto verify_ms = wall_ms() - verify_start;
    const auto sum = [](const std::vector<double> &v) {
        return std::accumulate(v.begin(), v.end(), 0.0);
    };
    // DEV-069: where the time went (milliseconds, measurement only; see SolidTiming).
    const auto phases = std::format(
        "\"phases\":{{\"list_ms\":{:.1f},\"layout_ms\":{:.1f},\"encode_wall_ms\":{:.1f},"
        "\"read_ms_sum\":{:.1f},\"compress_ms_sum\":{:.1f},\"write_ms_sum\":{:.1f},"
        "\"finish_ms\":{:.1f},\"verify_ms\":{:.1f},\"workers\":{}}}",
        rw - w, timing.layout_ms, timing.encode_wall_ms, sum(timing.read_ms),
        sum(timing.compress_ms), write_ms, verify_start - finish_start, verify_ms, timing.workers);
    std::cout
        << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"pack\",\"metadata\":"
        << json_string(mode) << ",\"plan_seed\":" << encode_seed(plan) << ",\"rule\":\""
        << rule_names[plan.rule] << "\",\"k\":" << static_cast<int>(plan.k)
        << ",\"input_bytes\":" << input_bytes << "," << parts_json(*parsed, *bytes) << ","
        << frame_stats_json(*parsed) << ",\"frame_limit_bytes\":" << frame_limit
        << ",\"recipe\":" << json_string(recipe_text(recipe))
        << ",\"recipe_seed\":" << encode_recipe_seed(recipe)
        << ",\"redundancy_chosen_by\":\"user\",\"recommendation_rule\":\"rec-r0 (provisional)\","
           "\"candidate_bytes\":{\"off\":"
        << bytes->size() << ",\"checkpoint\":null,\"file\":null},\"input_mode\":\"streamed\""
        << ",\"pack_wall_ms\":" << pack_wall << ",\"pack_cpu_ms\":" << pack_cpu
        << ",\"call_wall_ms\":" << wall_ms() - w << ",\"call_cpu_ms\":" << cpu_ms() - c
        << ",\"byte_exact\":true," << phases << "," << peak_memory_json() << "}\n";
    return std::cout ? 0 : 1;
}
