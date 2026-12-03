// SPDX-License-Identifier: GPL-3.0-or-later
// Encoding and layout, included inside append4_study.cpp's anonymous namespace (moved verbatim, REF-001).
// ---- encoding and layout ------------------------------------------------------------------------
// Solid frame encoder workers (`--jobs N`, 1-16; default 1). Archive bytes are the same for every
// value; peak memory grows with it (each worker holds one joined frame plus its encoder state).
constexpr std::uint64_t max_encode_jobs = 16;
std::size_t encode_jobs = 1;

// `--jobs auto` (ADR-0009, DEV-039): per generation,
//   jobs = clamp(floor((budget - resident - reserve) / per_worker), 1, min(16, cores, frames))
// budget: half the physical memory (or `--memory-budget BYTES`); resident: this process now
// (the input it already holds); reserve: the generation's raw bytes, a bound for the encoded
// frames held until layout; per_worker: the largest frame plus solid_encoder_memory for it.
// The estimate is never below the measured per-worker growth (DEV-039: 1.16-1.59x). When even
// one worker does not fit, one is used and the report says so; the recipe is never lowered.
bool auto_encode_jobs = false;
std::optional<std::uint64_t> memory_budget_override;
// DEV-052 research knob (`--stream-window`): frames in flight in a parallel streamed encode.
// Unset: the default (two per worker; with --jobs auto, the extra ones only as far as the budget
// allows), nothing reported. Set: `jobs` is the old DEV-048 rule (one per worker), 0 means no
// window (every frame), N is N frames (at least one per worker); the bytes never change, and the
// time workers spent waiting for the window is reported on stderr.
struct StreamWindow {
    std::size_t frames = 0; // 0: as many as there are frames; with `per_worker`, ignored
    bool per_worker = false;
};
std::optional<StreamWindow> stream_window_override;
struct JobChoice {
    std::size_t jobs = 1;
    std::string_view limited_by;
};
JobChoice choose_jobs(std::uint64_t available, std::uint64_t per_worker, std::uint64_t cores, std::uint64_t frames) {
    const auto cap = std::max<std::uint64_t>(1, std::min({max_encode_jobs, std::max<std::uint64_t>(cores, 1), frames}));
    const auto by_memory = per_worker == 0 ? cap : available / per_worker;
    if (by_memory == 0) {
        return {1, "memory_over_budget"};
    }
    if (by_memory < cap) {
        return {static_cast<std::size_t>(by_memory), "memory"};
    }
    const std::string_view reason = cap == frames ? "frames" : cap == max_encode_jobs ? "cap" : "cores";
    return {static_cast<std::size_t>(cap), reason};
}

// One generation, encoded but not yet laid out.
struct Pending {
    Gen gen; // grouping, plan, groups (inherited triples; new ones get their offset at layout)
    std::vector<std::vector<std::byte>> new_dicts; // per group; non-empty = introduced here
    std::vector<Entry> entries;                    // block offsets relative to the payload
    std::vector<std::vector<std::byte>> payloads;  // block mode: per file; solid: per frame
    std::vector<Frame> frames;                     // solid: offsets set at layout
};

// The solid encoder's view of its input (DEV-048). MemoryFiles: files already read into memory
// (every command but recipe-pack); StreamFiles in stream_pack.hpp reads them from disk on demand.
// `append` adds file i to a frame being joined; `crc` is the value the plan recorded for it.
struct MemoryFiles {
    const std::vector<InputFile> &files;
    std::uint64_t size(std::size_t i) const { return files[i].data.size(); }
    std::expected<std::uint32_t, Error> crc(std::size_t i) const {
        return seedarc::experimental::crc32c(files[i].data);
    }
    std::expected<bool, Error> same(std::size_t i, std::size_t j) const { return files[i].data == files[j].data; }
    std::expected<void, Error> append(std::size_t i, std::uint32_t /*crc*/, std::vector<std::byte> &joined) const {
        joined.insert(joined.end(), files[i].data.begin(), files[i].data.end());
        return {};
    }
};

// DEV-069: where a solid encode spends its time, for the streamed recipe-pack's "phases" output.
// Measurement only: filling it in changes nothing that is encoded or written. read_ms and
// compress_ms are per frame (each frame is encoded by one worker, so no locking is needed); with
// several workers their sums exceed the wall clock of the encode phase.
struct SolidTiming {
    double layout_ms = 0;      // step 1: serial pass, CRC32C of every file and dedup comparisons
    double encode_wall_ms = 0; // steps 2-3: encoding and in-order delivery
    std::size_t workers = 0;
    std::vector<double> read_ms, compress_ms;
};

// Encodes the solid frames of `p` (entries already listed) and hands each encoded frame to
// `deliver` in frame order. With `streamed`, at most two frames per worker are in flight past the
// first one not yet delivered (with `--jobs auto`, the second one only within the budget), so
// encoded frames waiting for an earlier one stay bounded, and `--jobs auto` reserves nothing for
// encoded frames held until layout (ADR-0009's reserve term). The in-memory path keeps every
// frame anyway and puts no bound on the window.
template <class Files, class Deliver>
std::expected<void, Error> encode_solid(Pending &p, const Files &files,
                                        const std::vector<std::uint8_t> &groups,
                                        std::uint64_t frame_limit, bool streamed, Deliver &&deliver,
                                        SolidTiming *timing = nullptr) {
    const auto count = p.entries.size();
    const auto layout_start = wall_ms();
    // 1. Layout, serial: which files go into which frame (cut as before: path order within a
    //    group, close a frame when the next file does not fit). Offsets and CRCs are final here.
    struct FrameInput {
        std::uint8_t group = 0;
        std::vector<std::size_t> members; // file indices, in frame order
        std::uint64_t raw = 0;
    };
    //    ADR-0008 dedup recipes: a non-empty file equal to an earlier file of the same group (same
    //    size and CRC32C, then compared byte for byte) becomes an alias of its first copy. It still
    //    counts towards the frame budget, so boundaries stay where they would be without dedup.
    std::vector<FrameInput> plan;
    const auto base = p.frames.size();
    const bool dedup = p.gen.recipe && p.gen.recipe->dedup;
    for (std::size_t g = 0; g < p.gen.groups.size(); ++g) {
        bool open = false;
        std::uint64_t budget = 0;
        std::map<std::pair<std::uint64_t, std::uint32_t>, std::vector<std::size_t>> firsts;
        for (std::size_t i = 0; i < count; ++i) {
            if (groups[i] != g) {
                continue;
            }
            const auto size = files.size(i);
            if (size > frame_limit) {
                return std::unexpected(Error{ErrorCode::resource_limit,
                                             "file exceeds the requested solid frame limit"});
            }
            if (!open || size > frame_limit - budget) {
                plan.push_back({static_cast<std::uint8_t>(g), {}, 0});
                open = true;
                budget = 0;
            }
            budget += size;
            auto &frame = plan.back();
            auto &e = p.entries[i];
            const auto crc = files.crc(i);
            if (!crc) {
                return std::unexpected(crc.error());
            }
            e.file_crc = *crc;
            if (dedup && size > 0) {
                auto &bucket = firsts[{size, e.file_crc}];
                std::optional<std::size_t> same;
                for (const auto j : bucket) {
                    const auto equal = files.same(j, i);
                    if (!equal) {
                        return std::unexpected(equal.error());
                    }
                    if (*equal) {
                        same = j;
                        break;
                    }
                }
                if (same) {
                    e.frame = p.entries[*same].frame;
                    e.frame_offset = p.entries[*same].frame_offset;
                    continue;
                }
                bucket.push_back(i);
            }
            e.frame = static_cast<std::uint32_t>(base + plan.size() - 1);
            e.frame_offset = frame.raw;
            frame.members.push_back(i);
            frame.raw += size;
        }
    }
    // 2. Compression: every frame is independent, so frames may be encoded by `encode_jobs`
    //    workers. Each result lands in its own slot and is appended in frame order below, so the
    //    archive bytes do not depend on the worker count; the first failing frame's error wins.
    std::vector<std::expected<std::vector<std::byte>, Error>> encoded(
        plan.size(), std::unexpected(Error{ErrorCode::io_error, "frame not encoded"}));
    const auto encode_start = wall_ms();
    if (timing != nullptr) {
        timing->layout_ms = encode_start - layout_start;
        timing->read_ms.assign(plan.size(), 0);
        timing->compress_ms.assign(plan.size(), 0);
    }
    // Stamps the encode phase's wall clock on every return from here on.
    struct EncodeClock {
        SolidTiming *timing;
        double start;
        ~EncodeClock() {
            if (timing != nullptr) {
                timing->encode_wall_ms = wall_ms() - start;
            }
        }
    } encode_clock{timing, encode_start};
    const auto encode_one = [&](std::size_t f) {
        try {
            const auto read_start = wall_ms();
            std::vector<std::byte> joined;
            joined.reserve(static_cast<std::size_t>(std::max<std::uint64_t>(plan[f].raw, 1)));
            for (const auto i : plan[f].members) {
                if (auto added = files.append(i, p.entries[i].file_crc, joined); !added) {
                    encoded[f] = std::unexpected(added.error());
                    return;
                }
            }
            if (joined.empty()) {
                joined.push_back(std::byte{0}); // retain a frame for all-empty files
            }
            const auto compress_start = wall_ms();
            struct CompressClock { // every return below is after the compression
                SolidTiming *timing;
                std::size_t f;
                double read_start, compress_start;
                ~CompressClock() {
                    if (timing != nullptr) {
                        timing->read_ms[f] = compress_start - read_start;
                        timing->compress_ms[f] = wall_ms() - compress_start;
                    }
                }
            } compress_clock{timing, f, read_start, compress_start};
            // Recipe generations use their own codec, level and (ADR-0012) LZMA2 encoder; revision
            // 2 keeps Zstd 9.
            if (p.gen.recipe && p.gen.recipe->encoder == recipe_encoder_sdk) {
                encoded[f] =
                    research::compress_lzma2_sdk(p.gen.recipe->level, p.gen.recipe->extreme,
                                                 recipe_dict_size(*p.gen.recipe), joined);
                return;
            }
            encoded[f] = p.gen.recipe ? research::compress_solid_codec(p.gen.recipe->codec,
                                                                       p.gen.recipe->level, joined,
                                                                       p.gen.recipe->extreme,
                                                                       recipe_dict_size(*p.gen.recipe))
                                      : research::compress_solid(joined, level);
        } catch (const std::bad_alloc &) {
            encoded[f] = std::unexpected(Error{ErrorCode::resource_limit, "out of memory encoding a frame"});
        }
    };
    auto jobs = encode_jobs;
    // Streamed: frames in flight past the first undelivered one. One per worker (DEV-048) left the
    // other workers idle behind a slow frame: multi-frame packs 13-27% slower than in memory on
    // India, 0 wait and in-memory speed at two per worker (DEV-052). The extra frames are encoded
    // frames waiting to be written; with --jobs auto they come only out of the budget left over
    // after the workers (each bounded by `waiting_bound`), so the worker count never drops for it.
    std::optional<std::size_t> budget_window;
    if (auto_encode_jobs && !plan.empty()) {
        std::uint64_t largest = 1, reserve = 0;
        for (const auto &f : plan) {
            largest = std::max(largest, f.raw);
            reserve += streamed ? 0 : f.raw;
        }
        const auto codec = p.gen.recipe ? p.gen.recipe->codec : research::solid_zstd;
        const auto codec_level = p.gen.recipe ? p.gen.recipe->level : level;
        const auto encoder =
            p.gen.recipe && p.gen.recipe->encoder == recipe_encoder_sdk
                ? research::lzma2_sdk_encoder_memory(codec_level, p.gen.recipe->extreme,
                                                     recipe_dict_size(*p.gen.recipe), largest)
                : research::solid_encoder_memory(
                      codec, codec_level, largest, p.gen.recipe && p.gen.recipe->extreme,
                      p.gen.recipe ? recipe_dict_size(*p.gen.recipe) : 0);
        const auto physical = physical_memory_bytes();
        const auto resident = resident_bytes();
        if (!encoder || (!memory_budget_override && !physical) || !resident) {
            return std::unexpected(Error{ErrorCode::resource_limit, "--jobs auto cannot read the memory budget"});
        }
        const auto budget = memory_budget_override ? *memory_budget_override : *physical / 2;
        const auto used = *resident + reserve;
        const auto available = budget > used ? budget - used : 0;
        const auto per_worker = largest + *encoder;
        const std::uint64_t hardware_cores = std::max(1U, std::thread::hardware_concurrency());
        // An SDK mf2 worker runs its match finder in a second thread and keeps about 1.5 CPUs busy
        // (DEV-060 / 061). Counting one CPU per worker oversubscribed the machine: on India (4
        // vCPU) 3 workers beat 4 by 5-7%, on 16 threads 10-14 workers beat 16 by up to 8% (16 MiB
        // frames) with ~30% less peak memory. Cap: round(cores / 1.4), at least 1; liblzma keeps
        // all cores. The worker count never changes the bytes.
        const bool sdk_encoder = p.gen.recipe && p.gen.recipe->encoder == recipe_encoder_sdk;
        const auto cores =
            sdk_encoder ? std::max<std::uint64_t>(1, (hardware_cores * 5 + 3) / 7) : hardware_cores;
        const auto choice = choose_jobs(available, per_worker, cores, plan.size());
        jobs = choice.jobs;
        if (streamed) {
            // An encoded frame never exceeds its input by more than codec framing; 1/16 + 1 MiB
            // is a generous bound for Zstd and LZMA2 (both store incompressible blocks raw).
            const auto waiting_bound = largest + largest / 16 + (std::uint64_t{1} << 20);
            const auto held = static_cast<std::uint64_t>(choice.jobs) * per_worker;
            const auto slack = available > held ? available - held : 0;
            const auto extra = std::min<std::uint64_t>(choice.jobs, slack / waiting_bound);
            budget_window = std::min<std::size_t>(plan.size(), choice.jobs + static_cast<std::size_t>(extra));
        }
        std::cerr << "{\"jobs_auto\":{\"chosen\":" << choice.jobs << ",\"limited_by\":\""
                  << choice.limited_by << "\",\"budget_bytes\":" << budget
                  << ",\"resident_bytes\":" << *resident << ",\"reserve_bytes\":" << reserve
                  << ",\"per_worker_bytes\":" << per_worker << ",\"frames\":" << plan.size()
                  << ",\"hardware_cores\":" << hardware_cores << ",\"cores\":" << cores;
        if (budget_window) {
            std::cerr << ",\"stream_window\":" << *budget_window;
        }
        std::cerr << "}}\n";
    }
    // 3. Delivery in frame order, as soon as every earlier frame is delivered.
    const auto deliver_frame = [&](std::size_t f) -> std::expected<void, Error> {
        const auto raw = std::max<std::uint64_t>(plan[f].raw, 1);
        p.frames.push_back({0, encoded[f]->size(), raw, 0, plan[f].group});
        auto bytes = std::move(*encoded[f]);
        encoded[f] = std::vector<std::byte>{}; // delivered: release the slot
        return deliver(std::move(bytes));
    };
    const auto workers = std::min<std::size_t>(jobs, plan.size());
    if (timing != nullptr) {
        timing->workers = std::max<std::size_t>(workers, 1);
    }
    if (workers <= 1) {
        for (std::size_t f = 0; f < plan.size(); ++f) {
            encode_one(f);
            if (!encoded[f]) {
                return std::unexpected(encoded[f].error()); // serial: the first failure, as before
            }
            if (auto r = deliver_frame(f); !r) {
                return r;
            }
        }
        return {};
    }
    auto window = plan.size(); // in memory: every frame is kept anyway
    if (streamed) {
        window = budget_window ? std::clamp(*budget_window, workers, plan.size())
                               : std::min(plan.size(), 2 * workers); // explicit --jobs: no budget
        if (stream_window_override) {
            const auto asked = stream_window_override->frames;
            window = stream_window_override->per_worker ? workers
                     : asked == 0                       ? plan.size()
                                                        : std::clamp(asked, workers, plan.size());
        }
    }
    std::mutex mutex;
    std::condition_variable progress;
    std::size_t next_take = 0, next_deliver = 0;
    std::vector<char> done(plan.size(), 0);
    bool failed = false;
    std::optional<Error> deliver_error;
    std::chrono::steady_clock::duration window_wait{}; // guarded by `mutex`
    std::size_t window_waits = 0;
    {
        std::vector<std::jthread> pool;
        pool.reserve(workers);
        for (std::size_t w = 0; w < workers; ++w) {
            pool.emplace_back([&] {
                for (;;) {
                    std::size_t f = 0;
                    {
                        std::unique_lock lock(mutex);
                        // Waiting only because of the window (work is left, none may be taken).
                        if (!failed && next_take < plan.size() && next_take >= next_deliver + window) {
                            const auto since = std::chrono::steady_clock::now();
                            progress.wait(lock, [&] {
                                return failed || next_take == plan.size() || next_take < next_deliver + window;
                            });
                            window_wait += std::chrono::steady_clock::now() - since;
                            ++window_waits;
                        }
                        if (failed || next_take == plan.size()) {
                            return;
                        }
                        f = next_take++;
                    }
                    encode_one(f);
                    std::lock_guard lock(mutex);
                    done[f] = 1;
                    failed = failed || !encoded[f];
                    while (!failed && next_deliver < plan.size() && done[next_deliver] != 0) {
                        if (auto r = deliver_frame(next_deliver); !r) {
                            deliver_error = r.error();
                            failed = true;
                            break;
                        }
                        ++next_deliver;
                    }
                    progress.notify_all();
                }
            });
        }
    } // joins
    if (streamed && stream_window_override) {
        std::cerr << "{\"stream_window\":{\"window\":" << window << ",\"workers\":" << workers
                  << ",\"frames\":" << plan.size() << ",\"waits\":" << window_waits << ",\"wait_ms\":"
                  << std::chrono::duration_cast<std::chrono::milliseconds>(window_wait).count() << "}}\n";
    }
    if (deliver_error) {
        return std::unexpected(*deliver_error);
    }
    // Frames are taken in order, so the first undelivered frame that ran and failed is the
    // first failure in frame order (the error the serial path would report).
    for (std::size_t f = next_deliver; f < plan.size(); ++f) {
        if (done[f] != 0 && !encoded[f]) {
            return std::unexpected(encoded[f].error());
        }
    }
    if (next_deliver != plan.size()) {
        return std::unexpected(Error{ErrorCode::io_error, "solid frames not all delivered"});
    }
    return {};
}

std::expected<void, Error> encode_pending(Pending &p, const Header &h,
                                          const std::vector<InputFile> &files,
                                          const std::vector<std::uint8_t> &groups,
                                          const std::vector<std::span<const std::byte>> &dicts,
                                          std::uint64_t frame_limit = research::max_solid_bytes) {
    if (frame_limit == 0 || frame_limit > research::max_solid_bytes) {
        return std::unexpected(bad("invalid solid frame limit"));
    }
    p.entries.resize(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        p.entries[i].path = files[i].path;
        p.entries[i].size = files[i].data.size();
        p.entries[i].group = groups[i];
    }
    if (!h.solid()) {
        for (std::size_t i = 0; i < files.size(); ++i) {
            std::vector<std::byte> payload;
            auto blocks = encode_blocks(files[i], dicts[groups[i]], payload);
            if (!blocks) {
                return std::unexpected(blocks.error());
            }
            p.entries[i].blocks = std::move(*blocks);
            p.payloads.push_back(std::move(payload));
        }
        return {};
    }
    return encode_solid(p, MemoryFiles{files}, groups, frame_limit, false,
                        [&](std::vector<std::byte> bytes) -> std::expected<void, Error> {
                            p.payloads.push_back(std::move(bytes));
                            return {};
                        });
}

std::expected<void, Error> write_checkpoint(std::vector<std::byte> &out, const Model &m,
                                            std::uint32_t gen, std::size_t first,
                                            std::uint64_t covered) {
    std::vector<std::byte> listing;
    for (std::size_t i = first; i < m.entries.size(); ++i) {
        put_file_info(listing, m.entries[i], m.header.explicit_groups());
    }
    if (listing.size() > max_record_body) {
        return std::unexpected(Error{ErrorCode::resource_limit, "checkpoint listing too large"});
    }
    auto packed = research::compress_solid(listing, level);
    if (!packed) {
        return std::unexpected(packed.error());
    }
    std::vector<std::byte> body;
    put(body, out.size(), 8);
    put(body, gen, 4);
    put(body, first, 4);
    put(body, m.entries.size() - first, 4);
    put(body, covered, 8);
    put(body, listing.size(), 4);
    body.insert(body.end(), packed->begin(), packed->end());
    if (body.size() > max_record_body) {
        return std::unexpected(Error{ErrorCode::resource_limit, "checkpoint record too large"});
    }
    put_record(out, rec_checkpoint, body);
    return {};
}

// Lays one generation out at the end of `out` and adds it to `m`.
std::expected<void, Error> layout(std::vector<std::byte> &out, Model &m, Pending p) {
    const auto &h = m.header;
    Gen g = std::move(p.gen);
    g.index = static_cast<std::uint32_t>(m.gens.size());
    g.first_file = static_cast<std::uint32_t>(m.entries.size());
    g.record_offset = out.size();
    if (g.index >= max_generations || m.entries.size() + p.entries.size() > max_files) {
        return std::unexpected(Error{ErrorCode::resource_limit, "too many generations or files"});
    }
    const auto record_end = g.record_offset + record_overhead + gen_body(g).size();
    auto cursor = record_end;
    for (std::size_t i = 0; i < g.groups.size(); ++i) {
        if (!p.new_dicts[i].empty()) {
            g.groups[i] = {cursor, static_cast<std::uint32_t>(p.new_dicts[i].size()),
                           seedarc::experimental::crc32c(p.new_dicts[i])};
            cursor += p.new_dicts[i].size();
        }
    }
    g.body = gen_body(g);
    put_record(out, rec_gen, g.body);
    for (const auto &d : p.new_dicts) {
        out.insert(out.end(), d.begin(), d.end());
    }
    m.data_start.push_back(out.size());
    if (!h.solid()) {
        std::size_t pending_first = m.entries.size();
        std::uint64_t pending_start = out.size(), pending_bytes = 0;
        for (std::size_t i = 0; i < p.entries.size(); ++i) {
            Entry e = std::move(p.entries[i]);
            e.gen = g.index;
            const auto &payload = p.payloads[i];
            if (h.redundancy == red_file) {
                std::vector<std::byte> body;
                put(body, out.size(), 8);
                put(body, g.index, 4);
                put(body, m.entries.size(), 4);
                put_file_info(body, e, h.explicit_groups());
                if (body.size() > max_record_body) {
                    return std::unexpected(
                        Error{ErrorCode::resource_limit, "file record too large"});
                }
                put_record(out, rec_file, body);
            }
            const auto base = out.size();
            for (auto &b : e.blocks) {
                b.offset += base;
            }
            out.insert(out.end(), payload.begin(), payload.end());
            m.entries.push_back(std::move(e));
            if (h.redundancy == red_checkpoint) {
                pending_bytes += payload.size();
                if (pending_bytes >= h.checkpoint_bytes || i + 1 == p.entries.size()) {
                    if (auto r = write_checkpoint(out, m, g.index, pending_first, pending_start);
                        !r) {
                        return std::unexpected(r.error());
                    }
                    pending_first = m.entries.size();
                    pending_start = out.size();
                    pending_bytes = 0;
                }
            }
        }
    } else {
        const auto frame_base = static_cast<std::uint32_t>(m.frames.size());
        for (std::size_t fi = 0; fi < p.frames.size(); ++fi) {
            Frame f = p.frames[fi];
            f.gen = g.index;
            if (h.redundancy != red_off) {
                std::vector<std::byte> body;
                put(body, out.size(), 8);
                put(body, g.index, 4);
                body.push_back(static_cast<std::byte>(f.group));
                put(body, f.raw, 8);
                put(body, f.stored, 8);
                std::vector<std::byte> list;
                std::uint32_t n = 0;
                for (std::size_t i = 0; i < p.entries.size(); ++i) {
                    const auto &e = p.entries[i];
                    if (e.frame != fi) {
                        continue;
                    }
                    ++n;
                    put(list, g.first_file + i, 4);
                    put_text(list, e.path);
                    put(list, e.size, 8);
                    put(list, e.frame_offset, 8);
                    put(list, e.file_crc, 4);
                }
                put(body, n, 4);
                body.insert(body.end(), list.begin(), list.end());
                if (body.size() > max_record_body) {
                    return std::unexpected(
                        Error{ErrorCode::resource_limit, "frame record too large"});
                }
                put_record(out, rec_frame, body);
            }
            f.offset = out.size();
            out.insert(out.end(), p.payloads[fi].begin(), p.payloads[fi].end());
            m.frames.push_back(f);
        }
        for (auto &e : p.entries) {
            e.gen = g.index;
            e.frame += frame_base;
            m.entries.push_back(std::move(e));
        }
    }
    g.files_after = static_cast<std::uint32_t>(m.entries.size());
    m.gens.push_back(std::move(g));
    return {};
}

// A new generation's template with its own plan: grouping from the plan's rule on `files`, and
// (block modes) dictionaries trained on them.
std::expected<Pending, Error> fresh_pending(const Header &h, const Plan &plan,
                                            const std::vector<InputFile> &files,
                                            std::vector<std::uint8_t> &groups) {
    Pending p;
    p.gen.has_seed = h.seed();
    p.gen.mapping_revision = h.revision == 5 ? solid_seed_revision : seed_revision;
    p.gen.plan = plan;
    p.gen.grouping = initial_grouping(plan, files);
    p.gen.groups.resize(p.gen.grouping.groups());
    p.new_dicts.resize(p.gen.groups.size());
    groups.clear();
    for (const auto &f : files) {
        groups.push_back(group_of(p.gen, f.path, f.data.size()));
    }
    if (!h.solid()) {
        for (std::size_t g = 0; g < p.gen.groups.size(); ++g) {
            std::vector<const InputFile *> members;
            for (std::size_t i = 0; i < files.size(); ++i) {
                if (groups[i] == g) {
                    members.push_back(&files[i]);
                }
            }
            if (dict_sizes[plan.d[g]] != 0 && !members.empty()) {
                auto d = train(members, plan.d[g], plan.t[g]);
                if (!d) {
                    return std::unexpected(d.error());
                }
                p.new_dicts[g] = std::move(*d);
            }
        }
    }
    return p;
}

std::vector<std::span<const std::byte>> dict_views(const Pending &p,
                                                   std::span<const std::byte> old) {
    std::vector<std::span<const std::byte>> views;
    for (std::size_t g = 0; g < p.gen.groups.size(); ++g) {
        if (!p.new_dicts[g].empty()) {
            views.emplace_back(p.new_dicts[g]);
        } else {
            const auto &grp = p.gen.groups[g];
            views.push_back(old.subspan(static_cast<std::size_t>(grp.dict_offset), grp.dict_size));
        }
    }
    return views;
}

std::expected<std::vector<std::byte>, Error> lay_out_fresh(const Header &h, Pending p) {
    Model m;
    m.header = h;
    auto out = header_of(h);
    if (auto r = layout(out, m, std::move(p)); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = finish_container(out, m); !r) {
        return std::unexpected(r.error());
    }
    return out;
}

// ADR-0010: new revision-5 archives store a zstd trailer unless `--trailer raw` says otherwise;
// append keeps the archive's form, consolidate keeps it unless `--trailer` is given.
std::optional<bool> trailer_zstd_override;

Header header_for(const std::string &mode, std::uint32_t redundancy, std::uint32_t cpb) {
    Header h;
    h.revision = (mode == "seed-solid" || mode == "explicit-solid") ? 5 : version;
    h.flags = mode == "seed-solid"       ? std::uint32_t{flag_seed | flag_solid}
              : mode == "explicit-solid" ? std::uint32_t{flag_solid}
              : mode == "seed"           ? std::uint32_t{flag_seed}
              : mode == "solid"          ? std::uint32_t{flag_solid}
                                         : 0U;
    h.redundancy = redundancy;
    h.checkpoint_bytes = redundancy == red_checkpoint ? cpb : 0;
    if (h.revision == 5 && trailer_zstd_override.value_or(true)) {
        h.flags |= flag_zstd_trailer;
    }
    return h;
}

struct Packed {
    std::vector<std::byte> bytes;
    std::uint32_t redundancy = red_off;
    bool recommended = false;
    std::array<std::uint64_t, 3> candidate_bytes{};
};
// Packs once per redundancy level from the same encoded data (encoding is the expensive part),
// then keeps the requested level, or the one rule rec-r0 recommends.
std::expected<Packed, Error> pack_bytes(const std::string &mode, const Plan &plan,
                                        const std::vector<InputFile> &files,
                                        std::optional<std::uint32_t> wanted, std::uint32_t cpb,
                                        std::uint64_t frame_limit = research::max_solid_bytes,
                                        const std::optional<RecipeFields> &recipe = std::nullopt) {
    std::vector<std::uint8_t> groups;
    const auto base = header_for(mode, red_off, cpb);
    if (recipe && (base.revision != 5 || frame_limit != recipe_frame_limit(*recipe))) {
        return std::unexpected(bad("a recipe needs a solid strategy and its own frame limit"));
    }
    if (base.revision == 5) {
        if (!valid_solid_plan(plan) || (wanted && *wanted != red_off)) {
            return std::unexpected(
                bad("solid strategy requires a canonical solid plan and off redundancy"));
        }
        wanted = red_off;
    }
    auto p = fresh_pending(base, plan, files, groups);
    if (!p) {
        return std::unexpected(p.error());
    }
    if (recipe) {
        p->gen.mapping_revision = solid_recipe_revision;
        p->gen.recipe = recipe;
    }
    if (auto r = encode_pending(*p, base, files, groups, dict_views(*p, {}), frame_limit); !r) {
        return std::unexpected(r.error());
    }
    Packed out;
    if (wanted) {
        // A single explicit layout does not need a second full copy of encoded payloads.
        auto bytes = lay_out_fresh(header_for(mode, *wanted, cpb), std::move(*p));
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        out.redundancy = *wanted;
        out.candidate_bytes[*wanted] = bytes->size();
        out.bytes = std::move(*bytes);
        return out;
    }
    std::array<std::vector<std::byte>, 3> all;
    for (std::uint32_t red = red_off; red <= red_file; ++red) {
        auto bytes = lay_out_fresh(header_for(mode, red, cpb), *p);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        out.candidate_bytes[red] = bytes->size();
        all[red] = std::move(*bytes);
    }
    out.recommended = true;
    const auto off = static_cast<double>(out.candidate_bytes[red_off]);
    const auto within = [&](std::uint32_t red) {
        return static_cast<double>(out.candidate_bytes[red]) - off <= rec_overhead_budget * off;
    };
    out.redundancy = out.candidate_bytes[red_off] < rec_small_archive ? red_off
                     : within(red_file)                               ? red_file
                     : within(red_checkpoint)                         ? red_checkpoint
                                                                      : red_off;
    out.bytes = std::move(all[out.redundancy]);
    return out;
}

// The D(b) heuristic of explicit and solid mode: the group of the existing file, among those
// that share `ref`'s grouping, with the longest common path prefix.
std::uint8_t nearest_group(const Model &m, const Gen &ref, std::string_view path) {
    std::size_t best_len = 0;
    std::uint8_t best = ref.grouping.other;
    for (const auto &e : m.entries) {
        const auto &g = m.gens[e.gen];
        if (g.groups != ref.groups || g.grouping != ref.grouping) {
            continue;
        }
        std::size_t n = 0;
        while (n < e.path.size() && n < path.size() && e.path[n] == path[n]) {
            ++n;
        }
        if (n > best_len || (n == best_len && n > 0 && e.group < best)) {
            best_len = n;
            best = e.group;
        }
    }
    return best;
}

std::expected<std::vector<std::byte>, Error>
append_bytes(std::span<const std::byte> old, const std::vector<InputFile> &added,
             const std::string &how, const std::optional<Plan> &plan,
             std::uint64_t frame_limit = research::max_solid_bytes,
             const std::optional<RecipeFields> &recipe = std::nullopt) {
    auto parsed = parse(old);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    Model m = std::move(*parsed);
    const auto &h = m.header;
    if (trailer_zstd_override && *trailer_zstd_override != h.zstd_trailer()) {
        return std::unexpected(bad("append keeps the archive's trailer form (ADR-0010)"));
    }
    // With a recipe every generation has its own frame limit, so old frames are not bound by
    // the new one; without, the old bounded-append rule (old frames within the limit) holds.
    const bool recipe_append = recipe || (!plan && m.gens.back().recipe);
    if (recipe_append) {
        const auto fields = recipe ? *recipe : *m.gens.back().recipe;
        if (h.revision != 5 || how != "segment" || frame_limit != recipe_frame_limit(fields) ||
            (recipe && !plan)) {
            return std::unexpected(bad("recipe append needs a solid segment and its frame limit"));
        }
    } else if (frame_limit == 0 || frame_limit > research::max_solid_bytes ||
               std::ranges::any_of(m.frames,
                                   [frame_limit](const Frame &f) { return f.raw > frame_limit; })) {
        return std::unexpected(bad("old archive exceeds the requested solid frame limit"));
    }
    if (h.revision == 5 && plan && !valid_solid_plan(*plan)) {
        return std::unexpected(bad("invalid solid generation plan"));
    }
    std::set<std::string> existing;
    for (const auto &e : m.entries) {
        existing.insert(e.path);
    }
    for (const auto &f : added) {
        if (existing.contains(f.path)) {
            return std::unexpected(
                Error{ErrorCode::output_conflict, "appended path already exists: " + f.path});
        }
    }
    if (added.empty()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "nothing to append"});
    }
    const Gen last = m.gens.back();
    if (how == "regroup") {
        // Solid baseline: re-compress everything as one generation with the original grouping
        // (needs a single grouping across generations). A fresh container, not an extension.
        if (!h.solid() || plan) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "regroup is for solid containers, no plan"});
        }
        for (const auto &g : m.gens) {
            if (g.grouping != m.gens[0].grouping || (h.revision == 5 && g.plan != m.gens[0].plan)) {
                return std::unexpected(
                    Error{ErrorCode::invalid_argument, "regroup needs one grouping"});
            }
        }
        auto decoded = decode_all(m, old);
        if (!decoded) {
            return std::unexpected(decoded.error());
        }
        std::vector<InputFile> all;
        std::vector<std::uint8_t> groups;
        for (const auto &e : m.entries) {
            const auto it = decoded->find(e.path);
            if (it == decoded->end()) {
                return std::unexpected(bad("regroup file missing from decoded input"));
            }
            all.push_back({e.path, std::move(it->second)});
            groups.push_back(e.group);
        }
        for (const auto &f : added) {
            groups.push_back(h.revision == 5 ? group_of(last, f.path, f.data.size())
                                             : nearest_group(m, last, f.path));
            all.push_back(f);
        }
        decoded->clear();
        Pending p;
        p.gen = m.gens[0];
        p.new_dicts.resize(p.gen.groups.size());
        if (auto r = encode_pending(p, h, all, groups, dict_views(p, old), frame_limit); !r) {
            return std::unexpected(r.error());
        }
        return lay_out_fresh(h, std::move(p));
    }
    std::vector<std::uint8_t> groups;
    Pending p;
    if (plan) {
        // A new generation with its own Seed (queue variant B): grouping and dictionaries from
        // the new files only; old data is untouched.
        auto fresh = fresh_pending(h, *plan, added, groups);
        if (!fresh) {
            return std::unexpected(fresh.error());
        }
        p = std::move(*fresh);
        if (recipe) {
            p.gen.mapping_revision = solid_recipe_revision;
            p.gen.recipe = recipe;
        }
    } else {
        // Variant A: keep the previous generation's Seed, key table and dictionaries.
        p.gen = last;
        p.new_dicts.resize(p.gen.groups.size());
        for (const auto &f : added) {
            groups.push_back((h.seed() || h.revision == 5) ? group_of(last, f.path, f.data.size())
                                                           : nearest_group(m, last, f.path));
        }
    }
    if (auto r = encode_pending(p, h, added, groups, dict_views(p, old), frame_limit); !r) {
        return std::unexpected(r.error());
    }
    std::vector<std::byte> out(old.begin(), old.end());
    if (auto r = layout(out, m, std::move(p)); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = finish_container(out, m); !r) {
        return std::unexpected(r.error());
    }
    return out;
}
