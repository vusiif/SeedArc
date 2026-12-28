// SPDX-License-Identifier: GPL-3.0-or-later
#include "solid/decode.hpp"

#include "codec/jpeg.hpp"
#include "codec/solid.hpp"
#include "codec/x86_filter.hpp"
#include "filesystem/append_file.hpp"
#include "seedarc/crc32c.hpp"
#include "solid/append_marker.hpp"
#include "solid/encode.hpp"

#include <algorithm>
#include <array>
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

namespace seedarc::experimental::solid {
namespace {
// Callers keep offset + size within a.size (every range comes from checked index fields).
std::expected<std::vector<std::byte>, Error> read_at(ArchiveFile &a, std::uint64_t offset,
                                                     std::uint64_t size) {
    if (offset > a.size || size > a.size - offset) {
        return std::unexpected(malformed("range outside the archive"));
    }
    try {
        if (a.other) {
            return a.other(offset, size);
        }
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
        if (a.in_memory) {
            std::ranges::copy(a.memory.subspan(static_cast<std::size_t>(offset), bytes.size()),
                              bytes.begin());
            return bytes;
        }
        if (a.volumes) {
            if (auto r = a.volumes->read(offset, bytes); !r) {
                return std::unexpected(r.error());
            }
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

// The stored bytes of frame f; of a salvaged one, those before the first that is missing.
std::expected<std::vector<std::byte>, Error> read_stored(ArchiveFile &a, std::size_t f) {
    const auto &frame = a.index.frames[f];
    auto size = frame.stored;
    if (a.index.salvaged) {
        size = bytes_there(a, frame.offset, frame.stored);
        if (size == 0) {
            return std::unexpected(Error{ErrorCode::integrity_error, "the frame is missing"});
        }
    }
    return read_at(a, frame.offset, size);
}

std::expected<ArchiveFile, Error> read_index(ArchiveFile a);

ArchiveFile in_volumes(VolumeSet volumes) {
    ArchiveFile a;
    a.size = volumes.size();
    a.volumes = std::move(volumes);
    return a;
}

std::expected<ArchiveFile, Error> open_bare(const std::filesystem::path &path, bool damaged,
                                            std::optional<std::uint32_t> count = std::nullopt) {
    ArchiveFile a;
    a.stream.open(path, std::ios::binary);
    if (!a.stream) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot open the archive"});
    }
    a.stream.seekg(0, std::ios::end);
    const auto end = static_cast<std::streamoff>(a.stream.tellg());
    if (!a.stream || end < 0) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot read the archive size"});
    }
    a.size = static_cast<std::uint64_t>(end);
    const auto head = read_at(a, 0, std::min<std::uint64_t>(a.size, header_bytes));
    if (!head) {
        return std::unexpected(head.error());
    }
    if (!VolumeSet::applies(path, *head)) {
        return a;
    }
    auto volumes = damaged ? VolumeSet::open_damaged(path) : VolumeSet::open(path, count);
    if (!volumes) {
        return std::unexpected(volumes.error());
    }
    return in_volumes(std::move(*volumes));
}

std::expected<ArchiveFile, Error> open_file(const std::filesystem::path &path,
                                            std::optional<std::uint64_t> size) {
    auto opened = open_bare(path, false);
    if (!opened) {
        return opened;
    }
    auto &a = *opened;
    if (size) {
        if (*size > a.size) {
            return std::unexpected(malformed("shorter than before the append"));
        }
        a.unfinished = a.size - *size;
        a.size = *size;
    }
    return read_index(std::move(a));
}
} // namespace

std::expected<ArchiveFile, Error> open_without_index(const std::filesystem::path &path) {
    return open_bare(path, true);
}

std::expected<ArchiveFile, Error> open_outer(const std::filesystem::path &path,
                                             std::optional<std::uint32_t> count) {
    return open_bare(path, false, count);
}

std::expected<bool, Error> holds_encrypted(ArchiveFile &a) {
    const auto head = read_at(a, 0, std::min<std::uint64_t>(a.size, header_bytes));
    if (!head) {
        return std::unexpected(head.error());
    }
    return is_encrypted(*head);
}

std::expected<ArchiveFile, Error> open_archive(const std::filesystem::path &path) {
    auto a = open_file(path, std::nullopt);
    if (a || (a.error().code != ErrorCode::malformed_archive &&
              a.error().code != ErrorCode::integrity_error)) {
        return a;
    }
    if (is_in_volumes(path)) {
        const auto marker = read_volume_marker(path);
        if (!marker || !*marker) {
            return a;
        }
        const auto id = internal::AppendFile::identity_of(volume_path(path, 1));
        if (!id || *id != (*marker)->archive) {
            return a;
        }
        auto before = open_volumes(path, (*marker)->volumes);
        if (!before || before->size != (*marker)->size ||
            before->index.additions.back().fingerprint != (*marker)->fingerprint) {
            return a;
        }
        before->unfinished = before->volumes->newer_bytes();
        return before;
    }
    const auto marker = read_marker(path);
    if (!marker || !*marker) {
        return a;
    }
    const auto id = internal::AppendFile::identity_of(path);
    if (!id || *id != (*marker)->archive) {
        return a;
    }
    auto before = open_file(path, (*marker)->size);
    if (!before || before->index.additions.empty() ||
        before->index.additions.back().fingerprint != (*marker)->fingerprint) {
        return a; // the first error: the archive is damaged, not merely unfinished
    }
    return before;
}

bool is_in_volumes(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::array<std::byte, header_bytes> head{};
    in.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size()));
    return !in.bad() && in.is_open() &&
           VolumeSet::applies(path, std::span{head}.first(static_cast<std::size_t>(in.gcount())));
}

std::expected<ArchiveFile, Error> open_volumes(const std::filesystem::path &path,
                                               std::optional<std::uint32_t> count) {
    auto volumes = VolumeSet::open(path, count);
    if (!volumes) {
        return std::unexpected(volumes.error());
    }
    return read_index(in_volumes(std::move(*volumes)));
}

ReadAt reader_of(ArchiveFile &archive) {
    return [&archive](std::uint64_t offset, std::uint64_t size) {
        return read_at(archive, offset, size);
    };
}

std::uint64_t past_gap(std::span<const std::pair<std::uint64_t, std::uint64_t>> gaps,
                       std::uint64_t base, std::uint64_t step) {
    const auto gap =
        std::ranges::upper_bound(gaps, base, {}, &std::pair<std::uint64_t, std::uint64_t>::first);
    return gap != gaps.begin() && std::prev(gap)->second > base + step
               ? std::prev(gap)->second / step * step
               : base;
}

std::vector<std::byte> read_or_zeros(ArchiveFile &in, std::uint64_t offset, std::uint64_t size) {
    constexpr std::uint64_t sector = 4096;
    std::vector<std::byte> out(static_cast<std::size_t>(size));
    if (offset >= in.size) {
        return out;
    }
    const auto end = std::min(size, in.size - offset);
    const auto take = [&](std::uint64_t at, std::uint64_t n) {
        const auto got = read_at(in, offset + at, n);
        if (got) {
            std::ranges::copy(*got, out.begin() + static_cast<std::ptrdiff_t>(at));
        } else if (got.error().code == ErrorCode::resource_limit) {
            throw std::bad_alloc{};
        }
        return got.has_value();
    };
    if (!take(0, end) && end > sector) { // a bad sector takes only itself along
        for (std::uint64_t at = 0; at < end; at += sector) {
            (void)take(at, std::min(sector, end - at));
        }
    }
    return out;
}

std::uint64_t bytes_there(const ArchiveFile &a, std::uint64_t offset, std::uint64_t size) {
    if (offset >= a.size) {
        return 0;
    }
    if (a.volumes) {
        return a.volumes->bytes_there(offset, size);
    }
    const auto end = offset + std::min(size, a.size - offset);
    const auto hole =
        std::ranges::upper_bound(a.holes, offset, {}, [](const auto &h) { return h.second; });
    return (hole == a.holes.end() ? end : std::clamp(hole->first, offset, end)) - offset;
}

ArchiveFile bytes_without_index(std::span<const std::byte> bytes) {
    ArchiveFile a;
    a.memory = bytes;
    a.in_memory = true;
    a.size = bytes.size();
    return a;
}

std::expected<ArchiveFile, Error> open_archive_bytes(std::span<const std::byte> bytes) {
    return read_index(bytes_without_index(bytes));
}

std::expected<ArchiveFile, Error> open_archive_read(ReadAt read, std::uint64_t size) {
    ArchiveFile a;
    a.other = std::move(read);
    a.size = size;
    return read_index(std::move(a));
}

std::expected<ArchiveFile, Error>
open_volume_bytes(std::span<const std::span<const std::byte>> volumes) {
    auto set = VolumeSet::of_bytes(volumes, true);
    if (!set) {
        return std::unexpected(set.error());
    }
    return read_index(in_volumes(std::move(*set)));
}

std::expected<ArchiveFile, Error>
volume_bytes_without_index(std::span<const std::span<const std::byte>> volumes) {
    auto set = VolumeSet::of_bytes(volumes, false);
    if (!set) {
        return std::unexpected(set.error());
    }
    return in_volumes(std::move(*set));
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
    if (is_version_2(*head)) {
        try {
            auto index = read_index_v2(reader_of(a), a.size);
            if (!index) {
                return std::unexpected(index.error());
            }
            a.index = std::move(*index);
            if (a.volumes) {
                const auto outline = outline_of(reader_of(a), a.index);
                if (!outline) {
                    return std::unexpected(outline.error());
                }
                if (auto ok = a.volumes->check(*outline); !ok) {
                    return std::unexpected(ok.error());
                }
            }
        } catch (const std::bad_alloc &) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "out of memory reading the index"});
        }
        return a;
    }
    if (a.volumes) {
        return std::unexpected(malformed("the volumes hold no archive of format version 2"));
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
    // Photos (ADR-0038) are recompressed or stored, which only their facts say.
    const bool is_photo = frame.group == jpeg_group && m.facts[f].codec == codec::frame_codec_jpeg;
    const bool is_store = !is_photo && (frame.group == store_group || frame.group == jpeg_group);
    DecodedFrame out;
    const auto &fields = m.generation_of(frame).recipe.fields;
    std::uint32_t dictionary = 0;
    bool front_only = false;            // whatever comes out, each file is checked by its CRC32C
    if (m.format == format_version_2) { // ADR-0030: nothing is decoded before its hash agrees
        front_only = m.salvaged && codec::sha256({stored}) != m.facts[f].sha256;
        if (!m.salvaged && codec::sha256({stored}) != m.facts[f].sha256) {
            return std::unexpected(
                Error{ErrorCode::integrity_error, "solid archive: frame " + std::to_string(f) +
                                                      " differs from its recorded hash"});
        }
        dictionary = m.facts[f].dictionary;
    }
    if (front_only) {
        // ADR-0031 section 7. Behind what is there or decodes, zeros.
        try {
            if (is_store) {
                stored.resize(static_cast<std::size_t>(frame.raw));
                out.raw = std::make_shared<std::vector<std::byte>>(std::move(stored));
            } else {
                out.raw =
                    std::make_shared<std::vector<std::byte>>(static_cast<std::size_t>(frame.raw));
                std::optional<Error> error;
                if (is_photo) {
                    if (auto d = codec::decompress_jpeg(stored, *out.raw, dictionary); !d) {
                        error = std::move(d.error());
                        std::ranges::fill(*out.raw, std::byte{0}); // all of a photo or nothing
                    }
                } else if (auto d = codec::decompress_solid_prefix_codec(fields.codec, stored,
                                                                         *out.raw, stop);
                           !d) {
                    error = std::move(d.error());
                }
                if (error && (error->code == ErrorCode::cancelled ||
                              error->code == ErrorCode::resource_limit)) {
                    return std::unexpected(std::move(*error));
                }
            }
        } catch (const std::bad_alloc &) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "out of memory decoding a frame"});
        }
    } else if (is_store) {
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
        auto d = is_photo ? codec::decompress_jpeg(stored, *out.raw, dictionary)
                          : codec::decompress_solid_codec(fields.codec, stored, *out.raw, stop,
                                                          dictionary, watch);
        if (is_photo && d && watch) {
            watch(frame.raw);
        }
        if (shown) {
            out.ahead = shown->ahead();
        }
        if (!d) {
            if (d.error().code == ErrorCode::cancelled) {
                return std::unexpected(cancelled());
            }
            if (is_photo && d.error().code == ErrorCode::resource_limit) {
                return std::unexpected(d.error()); // this computer's memory, not the archive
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
                // it. Store frames (ADR-0022) and photos never apply x86 filtering.
                const auto file = std::span<std::byte>{*out.raw}.subspan(
                    static_cast<std::size_t>(e->frame_offset), static_cast<std::size_t>(e->size));
                if (!is_store && !is_photo && fields.filter == filter_x86 &&
                    codec::x86_filter_applies(file)) {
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
        auto stored = read_stored(archive, f);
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
        std::vector<std::optional<std::expected<DecodedFrame, Error>>> slots;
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
            auto stored = read_stored(archive, f);
            lock.unlock();
            auto result = [&]() -> std::expected<DecodedFrame, Error> {
                if (!stored) {
                    return std::unexpected(stored.error());
                }
                try {
                    return decode_frame(m, f, std::move(*stored), members[owner[f]], keep_stored,
                                        options, stop);
                } catch (const std::bad_alloc &) {
                    return std::unexpected(
                        Error{ErrorCode::resource_limit, "out of memory decoding a frame"});
                }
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
        std::optional<std::expected<DecodedFrame, Error>> result;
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
            options.progress->settle((*result)->ahead);
        }
        if (auto r = delivery.frame(order[i], **result); !r) {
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
            if (frame.group == jpeg_group && m.facts[f].codec == codec::frame_codec_jpeg) {
                per_frame = std::max(per_frame, codec::jpeg_decoder_memory(frame.raw, frame.stored,
                                                                           m.facts[f].dictionary));
            } else if (frame.group == store_group || frame.group == jpeg_group) {
                per_frame = std::max(per_frame, frame.raw + frame.stored);
            } else {
                const auto decoder = codec::solid_decoder_memory(
                    m.generation_of(frame).recipe.fields.codec, frame.raw,
                    m.format == format_version_2 ? m.facts[f].dictionary : 0);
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

std::expected<std::vector<char>, Error>
check_entries_alone(ArchiveFile &archive, std::span<const std::optional<std::uint32_t>> piece_crc,
                    const std::stop_token &stop) {
    auto &m = archive.index;
    try {
        std::vector<char> good(m.entries.size(), 0);
        std::vector<std::vector<const Entry *>> members(m.frames.size());
        for (const auto &e : m.entries) {
            members[e.frame].push_back(&e);
        }
        const Entry *split = nullptr; // whose frames these are
        Crc32c running;
        bool whole = false, pieces = false;
        for (std::size_t f = 0; f < m.frames.size(); ++f) {
            if (stop.stop_requested()) {
                return std::unexpected(cancelled());
            }
            if (split != nullptr && f >= std::size_t{split->frame} + split->frames) {
                split = nullptr;
            }
            if (split == nullptr && !members[f].empty() && members[f][0]->frames > 1) {
                split = members[f][0];
                running = Crc32c{};
                whole = true;
                pieces = piece_crc[f].has_value();
            }
            if (split == nullptr && members[f].empty()) {
                continue;
            }
            std::optional<DecodedFrame> decoded;
            if (auto stored = read_stored(archive, f)) {
                auto d = decode_frame(m, f, std::move(*stored), members[f], false, {}, stop);
                if (d) {
                    decoded = std::move(*d);
                } else if (d.error().code == ErrorCode::cancelled ||
                           d.error().code == ErrorCode::resource_limit) {
                    return std::unexpected(d.error());
                }
            } else if (stored.error().code == ErrorCode::resource_limit) {
                return std::unexpected(stored.error());
            }
            if (split == nullptr) {
                for (const auto *e : members[f]) {
                    if (decoded) {
                        const auto it = decoded->hashed.find(FileRange{e->frame_offset, e->size});
                        good[static_cast<std::size_t>(e - m.entries.data())] =
                            it != decoded->hashed.end() && it->second == e->crc ? 1 : 0;
                    }
                }
                continue;
            }
            whole = whole && decoded && (!pieces || piece_crc[f] == crc32c(*decoded->raw));
            if (whole) {
                running.update(*decoded->raw);
            }
            if (f + 1 == std::size_t{split->frame} + split->frames) {
                for (const auto *e : members[split->frame]) {
                    const auto i = static_cast<std::size_t>(e - m.entries.data());
                    if (pieces) {
                        m.entries[i].crc = running.value();
                    }
                    good[i] = whole && m.entries[i].crc == running.value() ? 1 : 0;
                }
            }
        }
        return good;
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory checking frames"});
    }
}

FrameDecoder::FrameDecoder(ArchiveFile &archive) : archive_(archive) {
    const auto &m = archive_.index;
    members_.resize(m.frames.size());
    owner_.resize(m.frames.size());
    for (std::size_t f = 0; f < owner_.size(); ++f) {
        owner_[f] = static_cast<std::uint32_t>(f);
    }
    for (const auto &e : m.entries) {
        members_[e.frame].push_back(&e);
        if (e.frames > 1 && owner_[e.frame + 1] == e.frame + 1) {
            for (std::uint32_t k = 1; k < e.frames; ++k) {
                owner_[e.frame + k] = e.frame;
            }
        }
    }
}

std::expected<std::shared_ptr<const std::vector<std::byte>>, Error>
FrameDecoder::decode(std::size_t f, const std::stop_token &stop) {
    if (stop.stop_requested()) {
        return std::unexpected(cancelled());
    }
    const auto &m = archive_.index;
    if (f >= m.frames.size()) {
        return std::unexpected(malformed("frame index out of range"));
    }
    auto stored = read_stored(archive_, f);
    if (!stored) {
        return std::unexpected(stored.error());
    }
    const auto &members = members_[owner_[f]];
    auto decoded = decode_frame(m, f, std::move(*stored), members, false, {}, stop);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    for (const auto *e : members) {
        if (e->frames == 1) {
            const auto it = decoded->hashed.find(FileRange{e->frame_offset, e->size});
            if (it == decoded->hashed.end() || it->second != e->crc) {
                return std::unexpected(Error{ErrorCode::integrity_error,
                                             "solid archive: file checksum mismatch: " + e->path});
            }
        }
    }
    return std::move(decoded->raw);
}

std::expected<void, Error> visit_archive(ArchiveFile &archive, const VisitFile &each,
                                         std::stop_token stop, const VisitStored &on_stored,
                                         const DecodeOptions &options) {
    const auto &m = archive.index;
    if (std::ranges::all_of(m.additions, [](const Addition &a) { return a.table_bytes.empty(); })) {
        return visit_files(archive, each, std::move(stop), on_stored, {}, options);
    }
    try {
        // The tables hold the CRC32C of each piece of a split file, which the index does not.
        std::vector<std::uint32_t> piece_crc(m.frames.size(), 0);
        std::vector<char> hashed(m.frames.size(), 0);
        const VisitFile with_pieces = [&](const Entry &e, std::span<const std::byte> bytes,
                                          Piece piece) -> std::expected<void, Error> {
            if (e.frames > 1) {
                const auto f =
                    static_cast<std::size_t>(e.frame + piece.offset / m.frames[e.frame].raw);
                if (hashed[f] == 0) { // once, however many aliases name it
                    hashed[f] = 1;
                    piece_crc[f] = crc32c(bytes);
                }
            }
            return each(e, bytes, std::move(piece));
        };
        if (auto ok = visit_files(archive, with_pieces, stop, on_stored, {}, options); !ok) {
            return ok;
        }
        return check_front_tables(reader_of(archive), m, piece_crc, stop);
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory checking the front tables"});
    }
}
} // namespace seedarc::experimental::solid
