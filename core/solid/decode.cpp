// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/decode.hpp"

#include "codec/solid.hpp"
#include "codec/x86_filter.hpp"
#include "filesystem/held_file.hpp"
#include "seedarc/crc32c.hpp"
#include "solid/encode.hpp"
#include "solid/worker_errors.hpp"

#include <algorithm>
#include <condition_variable>
#include <ios>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef __linux__
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace seedarc::experimental::solid {
namespace {
// Callers keep offset + size within a.size (every range comes from checked index fields).
std::expected<std::vector<std::byte>, Error> read_at(ArchiveFile &a, std::uint64_t offset,
                                                     std::uint64_t size) {
    if (offset > a.size || size > a.size - offset) {
        return std::unexpected(malformed("range outside the archive"));
    }
    try {
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
        if (a.in_memory) {
            std::ranges::copy(a.memory.subspan(static_cast<std::size_t>(offset), bytes.size()),
                              bytes.begin());
            return bytes;
        }
        auto &in = a.stream;
        in.clear();
        in.seekg(static_cast<std::streamoff>(offset));
        if (!in || !in.read(reinterpret_cast<char *>(bytes.data()),
                            static_cast<std::streamsize>(bytes.size()))) {
            return std::unexpected(Error{ErrorCode::io_error, "cannot read the archive"});
        }
        return bytes;
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory reading the archive"});
    }
}

std::expected<ArchiveFile, Error> read_index(ArchiveFile a);

#ifdef __linux__
// Opens `path` only if it is a regular file: opening a FIFO waits for a writer, where nothing can
// cancel it. The file checked is the one read, through its descriptor's name in /proc.
std::expected<void, Error> open_regular(std::ifstream &stream, const std::filesystem::path &path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot open the archive"});
    }
    struct Close {
        int fd;
        ~Close() { ::close(fd); }
    } const close{fd};
    struct stat status{};
    if (::fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) {
        return std::unexpected(Error{ErrorCode::io_error, "the archive is not a regular file"});
    }
    stream.open("/proc/self/fd/" + std::to_string(fd), std::ios::binary);
    if (!stream) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot open the archive"});
    }
    return {};
}
#endif
} // namespace

std::expected<ArchiveFile, Error> open_archive(const std::filesystem::path &path) {
    ArchiveFile a;
#ifdef __linux__
    if (auto opened = open_regular(a.stream, path); !opened) {
        return std::unexpected(opened.error());
    }
#else
#ifdef _WIN32
    const auto held = internal::hold_archive_file(path);
    if (!held) {
        return std::unexpected(held.error());
    }
#endif
    a.stream.open(path, std::ios::binary);
#endif
    if (!a.stream) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot open the archive"});
    }
    a.stream.seekg(0, std::ios::end);
    const auto end = static_cast<std::streamoff>(a.stream.tellg());
    if (!a.stream || end < 0) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot read the archive size"});
    }
    a.size = static_cast<std::uint64_t>(end);
    return read_index(std::move(a));
}

std::expected<ArchiveFile, Error> open_archive_bytes(std::span<const std::byte> bytes) {
    ArchiveFile a;
    a.memory = bytes;
    a.in_memory = true;
    a.size = bytes.size();
    return read_index(std::move(a));
}

namespace {
std::expected<ArchiveFile, Error> read_index(ArchiveFile a) {
    if (a.size < header_bytes + footer_bytes) {
        return std::unexpected(malformed("not a SeedArc solid archive (too short)"));
    }
    auto head = read_at(a, 0, header_bytes);
    if (!head) {
        return std::unexpected(head.error());
    }
    if (const auto h = check_header(*head); !h) {
        return std::unexpected(h.error());
    }
    auto foot = read_at(a, a.size - footer_bytes, footer_bytes);
    if (!foot) {
        return std::unexpected(foot.error());
    }
    const auto footer = parse_footer(*foot, a.size);
    if (!footer) {
        return std::unexpected(footer.error());
    }
    if (footer->trailer_size > max_trailer_stored) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "solid archive: trailer too large"});
    }
    auto stored = read_at(a, footer->trailer_offset, footer->trailer_size);
    if (!stored) {
        return std::unexpected(stored.error());
    }
    if (crc32c(*stored) != footer->trailer_crc) {
        return std::unexpected(
            Error{ErrorCode::integrity_error, "solid archive: trailer checksum mismatch"});
    }
    // The trailer, the generation records and the index are bounded but can still be large
    // (up to max_trailer_raw, 4 million entries): running out of memory is a refusal, not a
    // crash (REV-002 3.1 item 3).
    try {
        auto raw = decode_trailer(*stored);
        if (!raw) {
            return std::unexpected(raw.error());
        }
        const auto places = gen_records(*raw, footer->trailer_offset);
        if (!places) {
            return std::unexpected(places.error());
        }
        // Each record is at most record_overhead + max_record_body bytes and their bodies are
        // also in the raw trailer, so together they stay below the trailer's own bound.
        std::vector<std::vector<std::byte>> records;
        records.reserve(places->size());
        for (const auto &at : *places) {
            auto record = read_at(a, at.offset, at.size);
            if (!record) {
                return std::unexpected(record.error());
            }
            records.push_back(std::move(*record));
        }
        auto index = parse_index(*head, records, *raw, *footer);
        if (!index) {
            return std::unexpected(index.error());
        }
        a.index = std::move(*index);
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory reading the index"});
    }
    return a;
}
} // namespace

namespace {
using FileRange = std::pair<std::uint64_t, std::uint64_t>;  // (offset in the frame, size)
using SplitRange = std::pair<std::uint32_t, std::uint32_t>; // (first frame, frame count)

Error cancelled() { return {ErrorCode::cancelled, "reading cancelled"}; }

// One decoded frame: its raw bytes, its stored bytes when the caller wants them, and the CRC32C
// of each (offset, size) of the whole files in it. Aliases (ADR-0008) have exactly the range,
// size and CRC32C of an earlier file (check_recipe_frames), so each range is hashed once however
// many entries name it (expansion-limits.md D1).
struct DecodedFrame {
    std::vector<std::byte> stored;
    std::shared_ptr<std::vector<std::byte>> raw;
    std::map<FileRange, std::uint32_t> hashed;
    ProgressAhead ahead; // shown while decoding, to be settled before its files are counted
};

// Shows where the decoder is in one frame, for the counted files of it (DecodeOptions::counted).
class DecodeProgress {
  public:
    // `members`: the files of the frame, or of the split range it belongs to.
    DecodeProgress(const DecodeOptions &options, const Frame &frame, std::size_t f,
                   std::span<const Entry *const> members)
        : progress_(*options.progress), raw_(frame.raw) {
        for (const auto *e : members) {
            if (options.counted && !options.counted(*e)) {
                continue;
            }
            if (e->frames > 1) {
                if (f - e->frame < e->frames) {
                    split_ = split_ == nullptr ? e : split_;
                    bytes_ += std::min(raw_, UINT64_MAX - bytes_);
                }
                continue;
            }
            files_.push_back(e);
            bytes_ += std::min(e->size, UINT64_MAX - bytes_);
        }
        std::ranges::stable_sort(files_, {}, &Entry::frame_offset);
        if (split_ != nullptr) {
            // Every piece is as long as the first, but for the last one.
            const auto k = static_cast<std::uint64_t>(f - split_->frame);
            start_ =
                k + 1 == split_->frames ? split_->size - std::min(raw_, split_->size) : k * raw_;
        }
    }
    DecodeProgress(const DecodeProgress &) = delete;
    DecodeProgress &operator=(const DecodeProgress &) = delete;
    ~DecodeProgress() { progress_.finished(this); }

    void decoded(std::uint64_t at) {
        if (raw_ == 0 || (files_.empty() && split_ == nullptr)) {
            return;
        }
        // The counted bytes in proportion, less a share for the check and the writing.
        const auto share = static_cast<double>(at) / static_cast<double>(raw_) * 0.9;
        const auto bytes =
            std::max(ahead_.bytes, static_cast<std::uint64_t>(static_cast<double>(bytes_) * share));
        const ProgressAhead more{bytes - ahead_.bytes, 0};
        ahead_.bytes = bytes;
        if (split_ != nullptr) {
            progress_.working(this, split_->path, start_ + at, split_->size, more);
            return;
        }
        while (next_ + 1 < files_.size() && files_[next_ + 1]->frame_offset <= at) {
            ++next_;
        }
        const auto &e = *files_[next_];
        progress_.working(this, e.path, at - std::min(at, e.frame_offset), e.size, more);
    }

    [[nodiscard]] ProgressAhead ahead() const noexcept { return ahead_; }

  private:
    ProgressReporter &progress_;
    std::uint64_t raw_;
    std::uint64_t bytes_ = 0; // of the counted files in this frame
    std::vector<const Entry *> files_;
    std::size_t next_ = 0;
    const Entry *split_ = nullptr;
    std::uint64_t start_ = 0; // where its piece of split_ begins
    ProgressAhead ahead_{};
};

// Runs on any thread: touches only the index (read-only) and its own buffers.
std::expected<DecodedFrame, Error> decode_frame(const Index &m, std::size_t f,
                                                std::vector<std::byte> stored,
                                                std::span<const Entry *const> members,
                                                bool keep_stored, const DecodeOptions &options,
                                                const std::stop_token &stop) {
    const auto &frame = m.frames[f];
    const bool is_store = frame.group == store_group;
    DecodedFrame out;
    const auto &fields = m.generation_of(frame).recipe.fields;
    if (is_store) {
        if (stored.size() != frame.raw) {
            return std::unexpected(
                Error{ErrorCode::integrity_error,
                      "solid archive: store frame " + std::to_string(f) + " size mismatch"});
        }
        try {
            if (keep_stored) {
                out.raw = std::make_shared<std::vector<std::byte>>(stored);
                out.stored = std::move(stored);
            } else {
                // Zero-copy delivery for uncompressed store frames (ADR-0022).
                out.raw = std::make_shared<std::vector<std::byte>>(std::move(stored));
            }
        } catch (const std::bad_alloc &) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "out of memory decoding a frame"});
        }
    } else {
        try {
            out.raw = std::make_shared<std::vector<std::byte>>(static_cast<std::size_t>(frame.raw));
        } catch (const std::bad_alloc &) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "out of memory decoding a frame"});
        }
        std::optional<DecodeProgress> shown;
        codec::DecodeWatch watch;
        if (options.progress != nullptr && options.progress->active()) {
            try {
                shown.emplace(options, frame, f, members);
                shown->decoded(0);
                watch = [&shown](std::uint64_t at) { shown->decoded(at); };
            } catch (const std::bad_alloc &) {
                return std::unexpected(
                    Error{ErrorCode::resource_limit, "out of memory decoding a frame"});
            }
        }
        auto d = codec::decompress_solid_codec(fields.codec, stored, *out.raw, stop, watch);
        if (shown) {
            out.ahead = shown->ahead();
        }
        if (!d) {
            if (d.error().code == ErrorCode::cancelled) {
                return std::unexpected(cancelled());
            }
            return std::unexpected(
                Error{ErrorCode::integrity_error, "solid archive: frame " + std::to_string(f) +
                                                      " does not decode: " + d.error().message});
        }
        if (keep_stored) {
            out.stored = std::move(stored);
        }
    }
    try {
        for (const auto *e : members) {
            const FileRange range{e->frame_offset, e->size};
            if (e->frames == 1 && !out.hashed.contains(range)) {
                // parse_index checked that the range lies in the frame; each range is visited
                // once, so a filtered file (ADR-0019) is inverted once however many aliases name
                // it. Store frames (ADR-0022) never apply x86 filtering.
                const auto file = std::span<std::byte>{*out.raw}.subspan(
                    static_cast<std::size_t>(e->frame_offset), static_cast<std::size_t>(e->size));
                if (!is_store && fields.filter == filter_x86 && codec::x86_filter_applies(file)) {
                    codec::x86_filter_decode(file);
                }
                out.hashed.emplace(range, crc32c(file));
            }
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory checking a frame"});
    }
    return out;
}

// The calling thread's part, frame by frame in order: every file of the frame is checked and
// handed to `each` in archive order, then the stored bytes go to `on_stored`. Split files are
// hashed here, since their CRC32C runs over frames in order.
class Delivery {
  public:
    Delivery(const Index &m, const std::vector<std::vector<const Entry *>> &members,
             const std::vector<std::uint32_t> &owner, const VisitFile &each,
             const VisitStored &on_stored)
        : m_(m), members_(members), owner_(owner), each_(each), on_stored_(on_stored) {}

    std::expected<void, Error> frame(std::size_t f, const DecodedFrame &d) {
        const auto &fields = m_.generation_of(m_.frames[f]).recipe.fields;
        // The split ranges fed this frame, with their final value when this frame is their last.
        std::map<SplitRange, std::optional<std::uint32_t>> fed;
        // Files are listed at their first frame only; a later frame of a split range takes the
        // list of the range's first frame, which holds just the split file and its aliases
        // (check_recipe_frames: a split file owns its frames).
        for (const auto *e : members_[owner_[f]]) {
            if (f != e->frame && (e->frames == 1 || f - e->frame >= e->frames)) {
                continue;
            }
            const auto mismatch = [&] {
                return std::unexpected(Error{ErrorCode::integrity_error,
                                             "solid archive: file checksum mismatch: " + e->path});
            };
            if (e->frames == 1) {
                const auto it = d.hashed.find(FileRange{e->frame_offset, e->size});
                if (it == d.hashed.end() || it->second != e->crc) {
                    return mismatch();
                }
                const auto view = std::span<const std::byte>{*d.raw}.subspan(
                    static_cast<std::size_t>(e->frame_offset), static_cast<std::size_t>(e->size));
                if (auto r = each_(*e, view, piece(0, true, d)); !r) {
                    return r;
                }
                continue;
            }
            // A piece of a split file: the whole frame (parse_index checked the sizes).
            const auto k = f - e->frame;
            const bool last = k + 1 == e->frames;
            const SplitRange range{e->frame, e->frames};
            auto done = fed.find(range);
            if (done == fed.end()) {
                auto &crc = running_[range];
                crc.update(*d.raw);
                std::optional<std::uint32_t> value;
                if (last) {
                    value = crc.value();
                    running_.erase(range);
                }
                done = fed.emplace(range, value).first;
            }
            if (last && done->second != e->crc) {
                return mismatch();
            }
            const auto offset = static_cast<std::uint64_t>(k) * frame_limit(fields);
            if (auto r = each_(*e, *d.raw, piece(offset, last, d)); !r) {
                return r;
            }
        }
        if (on_stored_) {
            return on_stored_(f, d.stored);
        }
        return {};
    }

    static Piece piece(std::uint64_t offset, bool last, const DecodedFrame &d) {
        Piece p;
        p.offset = offset;
        p.last = last;
        p.frame = d.raw;
        return p;
    }

    // A split range still waiting for pieces: its file ended early.
    [[nodiscard]] bool unfinished() const noexcept { return !running_.empty(); }

  private:
    const Index &m_;
    const std::vector<std::vector<const Entry *>> &members_;
    const std::vector<std::uint32_t> &owner_;
    const VisitFile &each_;
    const VisitStored &on_stored_;
    std::map<SplitRange, Crc32c> running_; // CRC32C state per split range with pieces to come
};

std::expected<void, Error>
visit_sequential(ArchiveFile &archive, const std::vector<std::size_t> &order,
                 const std::vector<std::vector<const Entry *>> &members,
                 const std::vector<std::uint32_t> &owner, bool keep_stored, Delivery &delivery,
                 const DecodeOptions &options, const std::stop_token &stop) {
    for (const auto f : order) {
        if (stop.stop_requested()) {
            return std::unexpected(cancelled());
        }
        const auto &frame = archive.index.frames[f];
        auto stored = read_at(archive, frame.offset, frame.stored);
        if (!stored) {
            return std::unexpected(stored.error());
        }
        auto decoded = decode_frame(archive.index, f, std::move(*stored), members[owner[f]],
                                    keep_stored, options, stop);
        if (!decoded) {
            return std::unexpected(decoded.error());
        }
        if (options.progress != nullptr) {
            options.progress->settle(decoded->ahead);
        }
        if (auto r = delivery.frame(f, *decoded); !r) {
            return r;
        }
    }
    return {};
}

// `workers` threads take frames in order: each reads its frame's stored bytes while holding the
// lock (the archive stream is one reader), then decodes and hashes without it. The calling thread
// takes the results strictly in order, so it reports the error of the earliest frame that has
// one, as the sequential path does. At most `workers` frames are read but not yet handed over.
std::expected<void, Error>
visit_parallel(ArchiveFile &archive, const std::vector<std::size_t> &order, std::size_t workers,
               const std::vector<std::vector<const Entry *>> &members,
               const std::vector<std::uint32_t> &owner, bool keep_stored, Delivery &delivery,
               const DecodeOptions &options, const std::stop_token &stop) {
    struct Shared {
        std::mutex mutex;
        std::condition_variable_any changed;
        std::size_t claimed = 0;   // next position of `order` to read
        std::size_t delivered = 0; // next position to hand over
        bool abort = false;
        // By pointer: moving a std::map may allocate (MSVC), and a worker moves into its slot.
        std::vector<std::optional<std::expected<std::unique_ptr<DecodedFrame>, Error>>> slots;
    };
    Shared s;
    try {
        s.slots.resize(order.size());
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory decoding frames"});
    }
    const auto &m = archive.index;
    const auto work = [&] {
        for (;;) {
            std::unique_lock lock(s.mutex);
            s.changed.wait(lock, [&] {
                return s.abort || s.claimed == order.size() || s.claimed - s.delivered < workers;
            });
            if (s.abort || s.claimed == order.size()) {
                return;
            }
            const auto i = s.claimed++;
            const auto f = order[i];
            auto stored = catching("reading a frame", [&] {
                return read_at(archive, m.frames[f].offset, m.frames[f].stored);
            });
            lock.unlock();
            auto result = [&]() -> std::expected<std::unique_ptr<DecodedFrame>, Error> {
                if (!stored) {
                    return std::unexpected(std::move(stored).error()); // a copy could throw
                }
                return catching("decoding a frame", [&] {
                    return decode_frame(m, f, std::move(*stored), members[owner[f]], keep_stored,
                                        options, stop)
                        .transform([](DecodedFrame &&frame) {
                            return std::make_unique<DecodedFrame>(std::move(frame));
                        });
                });
            }();
            lock.lock();
            s.slots[i] = std::move(result);
            lock.unlock();
            s.changed.notify_all();
        }
    };
    // Destroyed in reverse order: `stop_workers` first (no new frames, waiters woken), then the
    // pool, whose threads join before `s` goes away.
    std::vector<std::jthread> pool;
    struct StopWorkers {
        Shared &shared;
        ~StopWorkers() {
            {
                const std::lock_guard lock(shared.mutex);
                shared.abort = true;
            }
            shared.changed.notify_all();
        }
    } stop_workers{s};
    try {
        pool.reserve(workers);
        for (std::size_t w = 0; w < workers; ++w) {
            pool.emplace_back(work);
        }
    } catch (const std::system_error &) {
    } catch (const std::bad_alloc &) {
    }
    if (pool.empty()) {
        return std::unexpected(Error{ErrorCode::resource_limit, "cannot start decoding threads"});
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (stop.stop_requested()) {
            return std::unexpected(cancelled());
        }
        std::optional<std::expected<std::unique_ptr<DecodedFrame>, Error>> result;
        {
            std::unique_lock lock(s.mutex);
            if (!s.changed.wait(lock, stop, [&] { return s.slots[i].has_value(); })) {
                return std::unexpected(cancelled());
            }
            result = std::move(s.slots[i]);
            s.slots[i].reset();
            s.delivered = i + 1;
        }
        s.changed.notify_all();
        if (!*result) {
            return std::unexpected(result->error());
        }
        if (options.progress != nullptr) {
            options.progress->settle((**result)->ahead);
        }
        if (auto r = delivery.frame(order[i], ***result); !r) {
            return r;
        }
    }
    return {};
}
} // namespace

// Decoding threads for `order`: the requested jobs, at most one per frame, and with a memory
// budget only as many as fit (the frames being decoded plus the one being handed over).
std::size_t decode_workers(const Index &m, const std::vector<std::size_t> &order,
                           const DecodeOptions &options) {
    auto jobs = std::min(std::clamp<std::size_t>(options.jobs, 1, max_decode_jobs), order.size());
    if (jobs > 1 && options.memory_budget) {
        std::uint64_t per_frame = 1;
        for (const auto f : order) {
            // Both come from checked index fields: raw below the frame limit, stored below the
            // archive size, so the sum does not wrap. The decoder's own state comes on top:
            // for LZMA2 a dictionary as large as the output (review 2026-12-14 R15).
            const auto &frame = m.frames[f];
            if (frame.group == store_group) {
                per_frame = std::max(per_frame, frame.raw + frame.stored);
            } else {
                const auto decoder = codec::solid_decoder_memory(
                    m.generation_of(frame).recipe.fields.codec, frame.raw);
                per_frame = std::max({per_frame, frame.raw + frame.stored, decoder.value_or(0)});
            }
        }
        const auto fit = *options.memory_budget / per_frame;
        jobs = fit < 2 ? 1 : static_cast<std::size_t>(std::min<std::uint64_t>(jobs, fit - 1));
    }
    return std::max<std::size_t>(jobs, 1);
}

DecodeOptions decode_options(std::size_t jobs, std::optional<std::uint64_t> budget) {
    DecodeOptions out;
    out.jobs = jobs;
    out.memory_budget = budget;
    if (jobs > 1 && !budget) {
        if (const auto limit = memory_limit_bytes()) {
            out.memory_budget = *limit / 2;
        }
    }
    return out;
}

std::expected<void, Error> visit_files(ArchiveFile &archive, const VisitFile &each,
                                       std::stop_token stop, const VisitStored &on_stored,
                                       std::span<const char> wanted, const DecodeOptions &options) {
    const auto &m = archive.index;
    if (!wanted.empty() && wanted.size() != m.frames.size()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "frame selection of the wrong size"});
    }
    // Each file at its first frame, and for every frame the first frame of the split range it
    // continues (itself otherwise): O(files + frames), however many aliases span however many
    // frames. parse_index checked every frame range.
    std::vector<std::vector<const Entry *>> members;
    std::vector<std::uint32_t> owner;
    std::vector<std::size_t> order;
    try {
        members.resize(m.frames.size());
        owner.resize(m.frames.size());
        for (std::size_t f = 0; f < owner.size(); ++f) {
            owner[f] = static_cast<std::uint32_t>(f);
        }
        for (const auto &e : m.entries) {
            members[e.frame].push_back(&e);
            // Aliases share their range: fill it once.
            if (e.frames > 1 && owner[e.frame + 1] == e.frame + 1) {
                for (std::uint32_t k = 1; k < e.frames; ++k) {
                    owner[e.frame + k] = e.frame;
                }
            }
        }
        for (std::size_t f = 0; f < m.frames.size(); ++f) {
            if (wanted.empty() || wanted[f] != 0) {
                order.push_back(f);
            }
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory planning frames"});
    }
    Delivery delivery{m, members, owner, each, on_stored};
    const bool keep_stored = static_cast<bool>(on_stored);
    const auto workers = decode_workers(m, order, options);
    auto visited = workers > 1 ? visit_parallel(archive, order, workers, members, owner,
                                                keep_stored, delivery, options, stop)
                               : visit_sequential(archive, order, members, owner, keep_stored,
                                                  delivery, options, stop);
    if (!visited) {
        return visited;
    }
    if (delivery.unfinished()) {
        return std::unexpected(
            Error{ErrorCode::integrity_error, "solid archive: a split file ended early"});
    }
    return {};
}
} // namespace seedarc::experimental::solid
