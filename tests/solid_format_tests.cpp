// SPDX-License-Identifier: GPL-3.0-or-later
// Format version 1 on real directories (REF-002, split from solid_tests.cpp): split large files,
// empty directories, modification times and index damage past the trailer checksum (P6);
// appended generations, selective extraction and consolidation (P7).
#include "solid_test_support.hpp"

#include "filesystem/safe_output_internal.hpp"
#include "solid/inspect.hpp"

#include <cstring>

#ifdef __linux__
#include <fcntl.h>
#include <sys/stat.h>
#endif

#if defined(_WIN32) || defined(__linux__)
namespace solid_test {
namespace {
// The 100 ns steps of the default PackOptions::time_resolution_ns.
using ticks = std::chrono::duration<std::int64_t, std::ratio<1, 10'000'000>>;

// Relative path -> last-write time of every regular file below root, rounded down to 100 ns as
// the default packing records it (both file clocks have epochs on a whole 100 ns).
std::map<std::string, std::chrono::time_point<fs::file_time_type::clock, ticks>>
file_times(const fs::path &root) {
    std::map<std::string, std::chrono::time_point<fs::file_time_type::clock, ticks>> out;
    for (const auto &e : fs::recursive_directory_iterator(root)) {
        if (e.is_regular_file() && !test_fixture::vanished(e.path())) {
            const auto u = fs::relative(e.path(), root).generic_u8string();
            out[std::string{reinterpret_cast<const char *>(u.data()), u.size()}] =
                std::chrono::floor<ticks>(e.last_write_time());
        }
    }
    return out;
}

// The archive with its index changed by `change` and the trailer written again (the frames stay):
// shows what the reader's own checks refuse, past the trailer checksum.
std::vector<std::byte> rewritten(const std::vector<char> &archive,
                                 const std::function<void(solid::Index &)> &change) {
    const std::vector<std::byte> image(reinterpret_cast<const std::byte *>(archive.data()),
                                       reinterpret_cast<const std::byte *>(archive.data()) +
                                           archive.size());
    auto opened = solid::open_archive_bytes(image);
    if (!opened) {
        return {};
    }
    auto index = opened->index;
    change(index);
    auto tail = solid::tail(index);

    if (!tail) {
        return {};
    }
    std::vector<std::byte> out(image.begin(),
                               image.begin() + static_cast<std::ptrdiff_t>(index.trailer_offset));
    out.insert(out.end(), tail->begin(), tail->end());
    return out;
}

// DES-003 P2: extraction options with the given decoding and writing threads.
ExtractOptions extract_jobs(std::size_t decode, std::size_t write) {
    ExtractOptions options;
    options.decode_jobs = decode;
    options.write_jobs = write;
    return options;
}
} // namespace
// DES-003 P1: frames decoded by several threads reach the caller exactly as with one thread; the
// stream path (archive on disk) is used, so the one-reader rule is exercised too.
void parallel_decode_tests(const fs::path &work) {
    constexpr std::size_t limit = 16u << 20;
    const auto tree = work / "pdecode";
    const auto big = blocks(2 * limit + 777, 31);
    write_all(tree / "a.txt", text("first ", 40));
    write_all(tree / "big", big);
    write_all(tree / "big-copy", big); // an alias of a split file
    write_all(tree / "exact2", blocks(2 * limit, 32));
    for (int i = 0; i < 24; ++i) {
        // Nested directories: several lanes open the same directories (Windows sharing rules).
        write_all(
            tree / ("d" + std::to_string(i % 3)) / ("s" + std::to_string(i % 4)) /
                ("n" + std::to_string(i)),
            noise(900'000 + static_cast<std::size_t>(i), 40u + static_cast<std::uint64_t>(i)));
    }
    const auto archive = work / "pdecode.sarc";
    const auto packed =
        pack_tree(tree, archive, pack_options("solid/zstd-1/g1-r0/frame-16MiB/dedup", 2u));
    check(packed && packed->frames >= 6, "parallel decode: archive with several frames" +
                                             (packed ? "" : ": " + packed.error().message));
    if (!packed) {
        return;
    }
    using Call = std::tuple<std::string, std::uint64_t, bool, std::uint32_t>;
    struct Outcome {
        std::vector<Call> calls;
        std::vector<std::size_t> stored; // frames given to on_stored, in order
        std::expected<void, seedarc::Error> result;
    };
    const auto run = [](const fs::path &path, std::size_t jobs, std::optional<std::uint64_t> budget,
                        std::size_t fail_at = static_cast<std::size_t>(-1),
                        std::stop_token stop = {}) {
        Outcome out;
        auto opened = solid::open_archive(path);
        if (!opened) {
            out.result = std::unexpected(opened.error());
            return out;
        }
        solid::DecodeOptions options;
        options.jobs = jobs;
        options.memory_budget = budget;
        out.result = solid::visit_files(
            *opened,
            [&](const solid::Entry &e, std::span<const std::byte> bytes,
                const solid::Piece &piece) -> std::expected<void, seedarc::Error> {
                if (out.calls.size() == fail_at) {
                    return std::unexpected(
                        seedarc::Error{ErrorCode::io_error, "caller stops here"});
                }
                out.calls.emplace_back(e.path, piece.offset, piece.last, crc32c(bytes));
                return {};
            },
            stop,
            [&](std::size_t f, std::span<const std::byte>) -> std::expected<void, seedarc::Error> {
                out.stored.push_back(f);
                return {};
            },
            {}, options);
        return out;
    };
    const auto same_error = [](const Outcome &a, const Outcome &b) {
        return !a.result && !b.result && a.result.error().code == b.result.error().code &&
               a.result.error().message == b.result.error().message;
    };
    const auto base = run(archive, 1, std::nullopt);
    check(base.result.has_value() && base.stored.size() == packed->frames &&
              base.calls.size() == 33,
          "parallel decode: sequential reference (28 files; big, its alias and exact2 come in "
          "pieces)");
    for (const std::size_t jobs : {2u, 4u, 16u, 64u}) {
        const auto got = run(archive, jobs, std::nullopt);
        check(got.result.has_value() && got.calls == base.calls && got.stored == base.stored,
              "parallel decode: " + std::to_string(jobs) + " threads give the same calls");
    }
    std::uint64_t largest = 0;
    if (auto opened = solid::open_archive(archive)) {
        for (const auto &f : opened->index.frames) {
            largest = std::max(largest, f.raw + f.stored);
        }
    }
    for (const std::uint64_t budget : {std::uint64_t{1}, 3 * largest}) {
        const auto got = run(archive, 8, budget);
        check(got.result.has_value() && got.calls == base.calls,
              "parallel decode: a memory budget changes the threads, not the calls");
    }
    {
        const auto one = run(archive, 1, std::nullopt, 7);
        const auto four = run(archive, 4, std::nullopt, 7);
        check(same_error(one, four) && one.calls == four.calls && four.calls.size() == 7,
              "parallel decode: a caller error stops at the same call");
    }
    {
        std::stop_source stop;
        stop.request_stop();
        check_code(
            run(archive, 4, std::nullopt, static_cast<std::size_t>(-1), stop.get_token()).result,
            ErrorCode::cancelled, "parallel decode: cancelled");
    }
    {
        // Two damaged frames: every thread count reports the earlier one, after the same calls.
        auto image = read_all(archive);
        auto opened = solid::open_archive(archive);
        check(opened && opened->index.frames.size() >= 4, "parallel decode: frames to damage");
        if (opened && opened->index.frames.size() >= 4) {
            for (const std::size_t f : {std::size_t{1}, std::size_t{3}}) {
                const auto &frame = opened->index.frames[f];
                image[static_cast<std::size_t>(frame.offset + frame.stored / 2)] ^= 0x5a;
            }
            const auto damaged = work / "pdecode-damaged.sarc";
            write_all(damaged, image);
            const auto one = run(damaged, 1, std::nullopt);
            for (const std::size_t jobs : {2u, 8u}) {
                const auto got = run(damaged, jobs, std::nullopt);
                check(same_error(one, got) && got.calls == one.calls,
                      "parallel decode: damage reported as with one thread (" +
                          std::to_string(jobs) + " threads)");
            }
            check(!one.result && one.result.error().code == ErrorCode::integrity_error,
                  "parallel decode: damage detected");

            // P2: extraction with writing threads reports the same error for the same damage.
            const auto bad1 =
                extract_archive(damaged, work / "pdecode-bad1", {}, extract_jobs(1, 1));
            const auto bad8 =
                extract_archive(damaged, work / "pdecode-bad8", {}, extract_jobs(4, 8));
            check(!bad1 && !bad8 && bad1.error().code == ErrorCode::integrity_error &&
                      bad1.error().code == bad8.error().code &&
                      bad1.error().message == bad8.error().message,
                  "parallel extract: damage reported as with one thread");
        }
    }

    // DES-003 P2: the same tree, whatever the decoding and writing threads.
    const auto reference = snapshot(tree);
    const auto times = file_times(tree);
    for (const auto &[decode, write] : std::vector<std::pair<std::size_t, std::size_t>>{
             {1, 1}, {4, 1}, {1, 4}, {4, 8}, {16, 16}, {2, 64}}) {
        const auto out =
            work / ("pextract-" + std::to_string(decode) + "-" + std::to_string(write));
        const auto got = extract_archive(archive, out, {}, extract_jobs(decode, write));
        check(got && got->files == 28 && snapshot(out) == reference && file_times(out) == times,
              "parallel extract: " + std::to_string(decode) + " decoding, " +
                  std::to_string(write) + " writing threads give the same tree" +
                  (got ? "" : ": " + got.error().message));
    }
    {
        // A memory budget too small for two frames still extracts (one decoding thread).
        auto options = extract_jobs(8, 8);
        options.memory_budget = 1;
        const auto got = extract_archive(archive, work / "pextract-budget", {}, options);
        check(got && snapshot(work / "pextract-budget") == reference,
              "parallel extract: a tiny memory budget only lowers the threads");
    }
    // Write faults reach the writing threads; the error is the one a single thread meets first,
    // nothing is published and no staging directory remains.
    const auto faulty = [&](const char *name,
                            const seedarc::experimental::internal::WriteFaults &faults,
                            ErrorCode code) {
        const seedarc::experimental::internal::ScopedWriteFaults scope{faults};
        const auto one =
            extract_archive(archive, work / (std::string{name} + "-1"), {}, extract_jobs(1, 1));
        const auto many =
            extract_archive(archive, work / (std::string{name} + "-8"), {}, extract_jobs(4, 8));
        check(!one && !many && one.error().code == code && one.error().code == many.error().code &&
                  one.error().message == many.error().message,
              std::string{"parallel extract: "} + name + " fails as with one thread" +
                  (many ? "" : " (" + many.error().message + ")"));
        check(!fs::exists(work / (std::string{name} + "-1")) &&
                  !fs::exists(work / (std::string{name} + "-8")),
              std::string{"parallel extract: "} + name + " publishes nothing");
    };
    {
        seedarc::experimental::internal::WriteFaults faults;
        faults.fail_write_at = 0; // every file with bytes: each lane fails, the earliest is kept
        faulty("pfault-write", faults, ErrorCode::io_error);
    }
    {
        // Review 2026-12-14 C4: an exception thrown on a writing thread (here std::bad_alloc from
        // the test hook) is an error like any other, not std::terminate.
        seedarc::experimental::internal::WriteFaults faults;
        faults.after_write = [](std::uint64_t) { throw std::bad_alloc{}; };
        faulty("pfault-throw", faults, ErrorCode::resource_limit);
        const seedarc::experimental::internal::ScopedWriteFaults scope{faults};
        check_code(extract_archive(archive, work / "pfault-throw-x", {}, extract_jobs(4, 8)),
                   ErrorCode::resource_limit,
                   "parallel extract: out of memory on a writer is resource_limit");
    }
    {
        seedarc::experimental::internal::WriteFaults faults;
        faults.fail_commit = true;
        faulty("pfault-commit", faults, ErrorCode::io_error);
    }
    {
        seedarc::experimental::internal::WriteFaults faults;
        faults.corrupt_read_back = true;
        faulty("pfault-readback", faults, ErrorCode::integrity_error);
    }
    {
        // P3: the check before publication fails for every file; the earliest one is reported.
        seedarc::experimental::internal::WriteFaults faults;
        faults.corrupt_verify = true;
        faulty("pfault-verify", faults, ErrorCode::integrity_error);
    }
    {
        // recheck_contents = false (user decision 2026-12-13): only the content re-read is
        // skipped, so a fault that only it sees no longer stops the extraction, and the tree is
        // the same; the other checks before publication still run.
        seedarc::experimental::internal::WriteFaults faults;
        faults.corrupt_verify = true;
        const seedarc::experimental::internal::ScopedWriteFaults scope{faults};
        for (const auto &[decode, write] :
             std::vector<std::pair<std::size_t, std::size_t>>{{1, 1}, {4, 8}}) {
            auto options = extract_jobs(decode, write);
            options.recheck_contents = false;
            const auto out = work / ("pnorecheck-" + std::to_string(write));
            const auto got = extract_archive(archive, out, {}, options);
            check(got && got->files == 28 && snapshot(out) == reference && file_times(out) == times,
                  "extract without the content re-read gives the same tree" +
                      (got ? std::string{} : ": " + got.error().message));
        }
    }
    {
        // Review 2026-12-14 R26: without the re-read, the read-back at commit and the decoded
        // data's checksums still refuse, and nothing is published.
        auto options = extract_jobs(4, 8);
        options.recheck_contents = false;
        {
            seedarc::experimental::internal::WriteFaults faults;
            faults.corrupt_read_back = true;
            const seedarc::experimental::internal::ScopedWriteFaults scope{faults};
            check_code(extract_archive(archive, work / "pnorecheck-readback", {}, options),
                       ErrorCode::integrity_error, "no re-read: a bad read-back is still refused");
        }
        const auto damaged = work / "pdecode-damaged.sarc"; // two frames damaged, above
        const auto with =
            extract_archive(damaged, work / "pnorecheck-bad-a", {}, extract_jobs(4, 8));
        const auto without = extract_archive(damaged, work / "pnorecheck-bad-b", {}, options);
        check(!with && !without && with.error().code == ErrorCode::integrity_error &&
                  with.error().code == without.error().code &&
                  with.error().message == without.error().message,
              "no re-read: a damaged frame gives the same error");
        check(!fs::exists(work / "pnorecheck-readback") && !fs::exists(work / "pnorecheck-bad-b"),
              "no re-read: nothing is published after a refusal");
    }
    {
        std::stop_source stop;
        stop.request_stop();
        check_code(extract_archive(archive, work / "pextract-stopped", {}, extract_jobs(4, 8),
                                   stop.get_token()),
                   ErrorCode::cancelled, "parallel extract: cancelled");
    }
    check(!leftovers(work), "parallel extract: no staging directory left behind");
}
// P6 (ADR-0014): files larger than the frame limit are split over limit-sized frames of their
// own; copies of them are aliases; empty directories and file modification times survive.
void split_tests(const fs::path &work) {
    constexpr std::size_t limit = 16u << 20;
    const auto tree = work / "split";
    // Compressible contents keep the archive small, so the 17 rewrites below stay cheap.
    const auto big = blocks(2 * limit + 777, 21);
    write_all(tree / "a.txt", text("before ", 50));
    write_all(tree / "big", big);
    write_all(tree / "big-copy", big);
    write_all(tree / "exact2", blocks(2 * limit, 22));
    write_all(tree / "z.txt", text("after ", 50));
    fs::create_directories(tree / "e1");
    fs::create_directories(tree / "e2" / "sub");
    // Times: one before 1970, one with a sub-second part, the rest as written.
    const auto now = fs::last_write_time(tree / "a.txt");
    fs::last_write_time(tree / "a.txt", now - std::chrono::hours(24 * 365 * 60));
    fs::last_write_time(tree / "big",
                        now - std::chrono::hours(1000) + std::chrono::microseconds(1234567));

    const std::string recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
    const auto a1 = work / "split-j1.sarc";
    const auto packed = pack_tree(tree, a1, pack_options(recipe, 1u));
    check(packed.has_value(), "split pack" + (packed ? "" : ": " + packed.error().message));
    if (!packed) {
        return;
    }
    // a.txt | big: 3 frames | big-copy: alias | exact2: 2 frames | z.txt
    check(packed->files == 5 && packed->frames == 7 && packed->split_files == 3 &&
              packed->empty_directories == 2 && packed->max_frame_raw_bytes == limit,
          "split summary: 7 frames, 3 split entries, 2 empty directories");
    check(pack_tree(tree, work / "split-j4.sarc", pack_options(recipe, 4u)).has_value() &&
              read_all(a1) == read_all(work / "split-j4.sarc"),
          "split bytes do not depend on the thread count");
    const auto described = describe_archive(a1);
    check(described && described->split_files == 3 && described->empty_directories == 2 &&
              described->alias_files == 1 && described->alias_bytes == big.size() &&
              described->format_version == 1 && !described->experimental &&
              described->trailer_level == solid::trailer_zstd_level,
          "split describe");
    // list: every file with its frames and what extracting it alone decodes; no frame decoded.
    {
        const auto listed = list_archive(a1);
        check(listed && listed->files.size() == 5 &&
                  listed->empty_directories == std::vector<std::string>{"e1", "e2/sub"},
              "list: 5 files and the 2 empty directories");
        if (listed && listed->files.size() == 5) {
            const auto &f = listed->files;
            const auto named = [&](std::string_view p) {
                return std::ranges::find(f, p, &ListedFile::path);
            };
            const auto big_e = named("big");
            const auto copy_e = named("big-copy");
            const auto exact_e = named("exact2");
            const auto a_e = named("a.txt");
            check(big_e != f.end() && big_e->frames == 3 && big_e->decode_bytes == big.size() &&
                      !big_e->alias,
                  "list: a split file decodes its own frames");
            check(copy_e != f.end() && big_e != f.end() && copy_e->alias &&
                      copy_e->first_frame == big_e->first_frame && copy_e->frames == 3,
                  "list: the copy is an alias of the first");
            check(exact_e != f.end() && exact_e->frames == 2 && exact_e->decode_bytes == 2 * limit,
                  "list: a file of exactly two frames");
            check(a_e != f.end() && a_e->frames == 1 && a_e->decode_bytes >= a_e->size &&
                      a_e->decode_bytes <= limit,
                  "list: a small file decodes one shared frame");
            check(std::ranges::all_of(f, [](const ListedFile &x) { return x.generation == 0; }),
                  "list: one generation");
            const auto opened = solid::open_archive(a1);
            bool same = opened.has_value() && opened->index.entries.size() == f.size();
            for (std::size_t i = 0; same && i < f.size(); ++i) {
                const auto &e = opened->index.entries[i];
                same = e.path == f[i].path && e.size == f[i].size && e.modified == f[i].modified;
            }
            check(same, "list: paths, sizes and times as the index records them, in archive order");
        }
        check_code(list_archive(work / "no-such.sarc"), ErrorCode::io_error,
                   "list: a missing archive");
    }
    const auto verified = verify_archive(a1);
    check(verified && verified->files == 5 && verified->frames == 7 &&
              verified->bytes == 2 * big.size() + 2 * limit + text("before ", 50).size() +
                                     text("after ", 50).size(),
          "split verify");
    // Review 2026-12-14 C2 / R13: 3 000 more aliases of the 3-frame "big". Files are listed at
    // their first frame only; each later frame finds the split file and its aliases through the
    // range's first frame. Every alias gets its 3 pieces in order, with any thread count and when
    // only the split file's frames are wanted; list gives each its size as decode cost.
    {
        constexpr std::size_t added = 3000;
        const auto image = rewritten(read_all(a1), [&](solid::Index &m) {
            const auto at = std::ranges::find(m.entries, std::string{"big"}, &solid::Entry::path);
            auto copy = *at;
            std::vector<solid::Entry> more;
            for (std::size_t i = 0; i < added; ++i) {
                copy.path = "big-c" + std::to_string(100000 + i); // between "big" and "big-copy"
                more.push_back(copy);
            }
            m.entries.insert(at + 1, more.begin(), more.end());
            m.generations[0].end_file += static_cast<std::uint32_t>(added);
        });
        auto opened = solid::open_archive_bytes(image);
        check(opened.has_value(),
              "3 000 aliases of a split file" +
                  (opened ? std::string{} : " (" + opened.error().message + ")"));
        if (opened) {
            const auto big_entry =
                *std::ranges::find(opened->index.entries, std::string{"big"}, &solid::Entry::path);
            std::vector<char> only_big(opened->index.frames.size(), 0);
            for (std::uint32_t k = 0; k < big_entry.frames; ++k) {
                only_big[big_entry.frame + k] = 1;
            }
            for (const auto &[jobs, wanted] :
                 {std::pair{std::size_t{1}, false}, std::pair{std::size_t{4}, false},
                  std::pair{std::size_t{4}, true}}) {
                std::map<std::string, std::vector<std::uint64_t>> offsets; // per file, its pieces
                std::size_t finished = 0;
                const auto r = solid::visit_files(
                    *opened,
                    [&](const solid::Entry &e, std::span<const std::byte>,
                        const solid::Piece &p) -> std::expected<void, seedarc::Error> {
                        offsets[e.path].push_back(p.offset);
                        finished += p.last ? 1 : 0;
                        return {};
                    },
                    {}, {}, wanted ? std::span<const char>{only_big} : std::span<const char>{},
                    solid::decode_options(jobs, std::nullopt));
                const std::vector<std::uint64_t> three{0, limit, 2 * limit};
                const bool all = std::ranges::all_of(offsets, [&](const auto &kv) {
                    if (kv.first.starts_with("big")) {
                        return kv.second == three; // big, big-c..., big-copy
                    }
                    return kv.first == "exact2" ? kv.second == std::vector<std::uint64_t>{0, limit}
                                                : kv.second == std::vector<std::uint64_t>{0};
                });
                const auto split_count = static_cast<std::size_t>(std::ranges::count_if(
                    offsets, [&](const auto &kv) { return kv.second == three; }));
                check(r.has_value() && all && split_count == added + 2 &&
                          finished == (wanted ? added + 2 : 5 + added),
                      "aliases of a split file, jobs " + std::to_string(jobs) +
                          (wanted ? ", its frames only" : "") +
                          (r ? std::string{} : " (" + r.error().message + ")"));
            }
            const auto listing = solid::listing_of(opened->index);
            check(listing && std::ranges::all_of(listing->files,
                                                 [&](const ListedFile &x) {
                                                     return !x.path.starts_with("big-c") ||
                                                            (x.alias && x.frames == 3 &&
                                                             x.decode_bytes == big.size());
                                                 }),
                  "list: each alias of a split file decodes its size");
        }
    }
    // Review 2026-12-14 R15: an LZMA2 frame's decoder holds a dictionary as large as the frame,
    // so a budget of three times (raw + stored) fits one decoding thread, not two.
    {
        write_all(work / "lz-tree" / "two", blocks(limit + limit / 2, 24));
        const auto lz = work / "lz.sarc";
        check(pack_tree(work / "lz-tree", lz, pack_options("solid/lzma2-1/g1-r0/frame-16MiB", 2u))
                  .has_value(),
              "pack an LZMA2 archive of two frames");
        const auto opened = solid::open_archive(lz);
        if (opened && opened->index.frames.size() == 2) {
            const std::vector<std::size_t> order{0, 1};
            std::uint64_t largest = 0;
            for (const auto &f : opened->index.frames) {
                largest = std::max(largest, f.raw + f.stored);
            }
            solid::DecodeOptions options;
            options.jobs = 4;
            options.memory_budget = 3 * largest;
            check(solid::decode_workers(opened->index, order, options) == 1,
                  "an LZMA2 budget counts the dictionary");
            options.memory_budget = 16 * largest; // the decoder estimate is about 3x a frame
            check(solid::decode_workers(opened->index, order, options) == 2,
                  "a larger budget fits both frames");
        } else {
            check(false, "the LZMA2 archive has two frames");
        }
        fs::remove_all(work / "lz-tree");
    }
    // Review 2026-12-14 R19 (checked, not a defect here): three frames and four workers, so every
    // frame is taken at once; a stop requested when the first is written still cancels, because
    // the archive writer checks the stop on each write.
    {
        write_all(work / "stop-tree" / "three", blocks(2 * limit + 5, 23));
        for (const unsigned jobs : {1u, 4u}) {
            std::stop_source stop;
            auto options = pack_options("solid/zstd-1/g1-r0/frame-16MiB", jobs);
            options.on_progress = [&](const Progress &p) {
                if (p.phase == ProgressPhase::encoding && p.done > 0 && p.done < p.total) {
                    stop.request_stop();
                }
            };
            const auto out = work / ("stop-" + std::to_string(jobs) + ".sarc");
            check_code(pack_tree(work / "stop-tree", out, options, stop.get_token()),
                       ErrorCode::cancelled,
                       "pack stopped after its first frame, jobs " + std::to_string(jobs));
            check(!fs::exists(out) && !leftovers(work), "and writes nothing");
        }
        fs::remove_all(work / "stop-tree");
    }
    // Review 2026-12-14 C3: a parallel extract stopped while a split file is half written reports
    // why it stopped, as one thread does, not "a split file ended early".
    {
        std::stop_source stop;
        auto options = extract_jobs(1, 4);
        options.on_progress = [&](const Progress &p) {
            if (p.phase == ProgressPhase::decoding && p.done >= limit && p.done < p.total) {
                stop.request_stop(); // inside "big", after its first piece
            }
        };
        const auto r = extract_archive(a1, work / "split-stopped", {}, options, stop.get_token());
        check_code(r, ErrorCode::cancelled, "parallel extract stopped inside a split file");
        check(!fs::exists(work / "split-stopped") && !leftovers(work), "and leaves nothing");
        // The second frame of "big" damaged: every thread count reports the same error.
        auto damaged = read_all(a1);
        const auto opened = solid::open_archive(a1);
        if (opened) {
            const auto big_entry =
                *std::ranges::find(opened->index.entries, std::string{"big"}, &solid::Entry::path);
            const auto &frame = opened->index.frames[big_entry.frame + 1];
            damaged[static_cast<std::size_t>(frame.offset + frame.stored / 2)] ^= 0x5a;
        }
        write_all(work / "split-damaged.sarc", damaged);
        const auto one = extract_archive(work / "split-damaged.sarc", work / "split-damaged-1", {},
                                         extract_jobs(1, 1));
        bool same = opened.has_value() && !one && one.error().code == ErrorCode::integrity_error;
        for (const auto &[decode, write] : {std::pair{1, 4}, std::pair{4, 4}, std::pair{4, 1}}) {
            const auto many = extract_archive(work / "split-damaged.sarc", work / "split-damaged-n",
                                              {}, extract_jobs(decode, write));
            same = same && !many && many.error().code == one.error().code &&
                   many.error().message == one.error().message;
        }
        check(same, "a damaged split file: the same error for every thread count" +
                        (one ? std::string{} : " (" + one.error().message + ")"));
        check(!leftovers(work), "and leaves nothing");
        fs::remove(work / "split-damaged.sarc");
    }
    const auto out = work / "split-out";
    const auto got = extract_archive(a1, out);
    check(got && got->files == 5 && got->directories == 3 && snapshot(out) == snapshot(tree),
          "split round trip with empty directories");
    check(got && file_times(out) == file_times(tree), "modification times survive the round trip");

    const auto off = pack_tree(tree, work / "split-off.sarc",
                               pack_options("solid/zstd-1/g1-r0/frame-16MiB", 2u));
    check(off && off->frames == 10 && verify_archive(work / "split-off.sarc").has_value(),
          "without dedup the copy takes 3 frames of its own");

    // A tree of empty directories only.
    const auto dirs = work / "only-dirs";
    fs::create_directories(dirs / "x" / "y");
    fs::create_directories(dirs / "w");
    const auto only = pack_tree(dirs, work / "only-dirs.sarc", pack_options(recipe, 1u));
    check(only && only->files == 0 && only->empty_directories == 2 && only->frames == 0,
          "a tree of empty directories packs");
    check(extract_archive(work / "only-dirs.sarc", work / "only-dirs-out").has_value() &&
              snapshot(work / "only-dirs-out") == snapshot(dirs),
          "empty directories round trip");

    // File-count bound, on a small tree (files and empty directories both count): 2 files and
    // the 2 empty directories x/y and w.
    const auto counted = work / "counted";
    fs::create_directories(counted);
    fs::copy(dirs, counted, fs::copy_options::recursive);
    write_all(counted / "a.txt", text("a ", 5));
    write_all(counted / "x" / "b.txt", text("b ", 5));
    PackOptions few = pack_options(recipe, 1u);
    few.max_files = 3;
    check_code(pack_tree(counted, work / "few.sarc", few), ErrorCode::resource_limit,
               "max_files refused");
    few.max_files = 0;
    check_code(pack_tree(counted, work / "zero-files.sarc", few), ErrorCode::invalid_argument,
               "max_files 0 refused");
    few.max_files = 4;
    const auto four = pack_tree(counted, work / "four.sarc", few);
    check(four && four->files == 2 && four->empty_directories == 2, "max_files at the count");
    check(!fs::exists(work / "few.sarc") && !fs::exists(work / "zero-files.sarc"),
          "refusals write nothing");

    // Modification times (user decision 2026-12-10): rounded down to 100 ns by default, so times
    // that differ only below 100 ns pack to the same bytes; time_resolution_ns 1 keeps them.
    {
        const auto timed = work / "timed";
        write_all(timed / "f", text("t ", 5));
        const auto base =
            std::chrono::floor<ticks>(fs::last_write_time(timed / "f")) - std::chrono::hours(1);
        const auto set = [&](std::chrono::nanoseconds below) {
            // Not base + below in nanoseconds: counted from 1601 (MSVC's file clock) they overflow.
            const fs::file_time_type t =
                base + std::chrono::floor<fs::file_time_type::duration>(below);
            fs::last_write_time(timed / "f", t);
        };
        const auto stored = [](const fs::path &archive) -> std::optional<std::int64_t> {
            const auto opened = solid::open_archive(archive);
            return opened && opened->index.entries.size() == 1
                       ? std::optional{opened->index.entries.front().modified}
                       : std::nullopt;
        };
        set(std::chrono::nanoseconds{10});
        const auto t10 = pack_tree(timed, work / "t10.sarc", pack_options(recipe, 1u));
        auto exact = pack_options(recipe, 1u);
        exact.time_resolution_ns = exact_time_resolution_ns;
        const auto e10 = pack_tree(timed, work / "e10.sarc", exact);
        // What this file system keeps of the 10 ns: Linux file systems keep it, NTFS does not.
        const auto kept = fs::last_write_time(timed / "f") -
                          std::chrono::floor<fs::file_time_type::duration>(base);
        set(std::chrono::nanoseconds{70});
        const auto t70 = pack_tree(timed, work / "t70.sarc", pack_options(recipe, 1u));
        const auto e70 = pack_tree(timed, work / "e70.sarc", exact);
        check(t10 && t70 && e10 && e70, "packs with both time resolutions");
        const auto s10 = stored(work / "t10.sarc");
        const auto x10 = stored(work / "e10.sarc");
        check(s10 && *s10 % 100 == 0, "the default records a multiple of 100 ns");
        check(read_all(work / "t10.sarc") == read_all(work / "t70.sarc"),
              "times within one 100 ns step pack to the same bytes");
        check(x10 && s10 &&
                  *x10 - *s10 == std::chrono::duration_cast<std::chrono::nanoseconds>(kept).count(),
              "exact times keep what the file system gives");
        if (kept != kept.zero()) {
            check(read_all(work / "e10.sarc") != read_all(work / "e70.sarc"),
                  "exact times differ below 100 ns");
        }
#ifdef __linux__
        // Review 2026-12-14 R8: a time past 2262 saturates as on Windows; Linux used to refuse
        // the file. Year 2300 (ext4 keeps times up to 2446).
        {
            const struct timespec far[2] = {{0, UTIME_OMIT}, {10'413'792'000, 0}};
            if (::utimensat(AT_FDCWD, (timed / "f").c_str(), far, 0) == 0) {
                const auto packed = pack_tree(timed, work / "t-far.sarc", pack_options(recipe, 1u));
                const auto sf = stored(work / "t-far.sarc");
                check(packed && sf && *sf > 9'000'000'000'000'000'000,
                      "a time after 2262 saturates" +
                          (packed ? "" : ": " + packed.error().message));
                fs::remove(work / "t-far.sarc");
            } else {
                check(false, "set a modification time in 2300");
            }
            fs::last_write_time(timed / "f", base);
        }
#endif
        // Before 1970 (a negative count): rounded towards the past, still a multiple of 100.
        fs::last_write_time(timed / "f",
                            fs::last_write_time(timed / "f") - std::chrono::hours(24 * 365 * 60));
        const auto old_default = pack_tree(timed, work / "t-old.sarc", pack_options(recipe, 1u));
        const auto old_exact = pack_tree(timed, work / "e-old.sarc", exact);
        const auto so = stored(work / "t-old.sarc");
        const auto xo = stored(work / "e-old.sarc");
        check(old_default && old_exact && so && xo && *so < 0 && *so % 100 == 0 && *so <= *xo &&
                  *xo - *so < 100,
              "a time before 1970 rounds down to a multiple of 100 ns");
        auto odd = pack_options(recipe, 1u);
        odd.time_resolution_ns = 1000;
        check_code(pack_tree(timed, work / "t-odd.sarc", odd), ErrorCode::invalid_argument,
                   "time_resolution_ns other than 100 or 1 refused");
    }

    // Index damage past the trailer checksum: the reader's own checks.
    const auto bytes = read_all(a1);
    const auto refused = [&](const std::string &what,
                             const std::function<void(solid::Index &)> &change,
                             ErrorCode code = ErrorCode::malformed_archive) {
        const auto image = rewritten(bytes, change);
        check(!image.empty(), "rewrite for: " + what);
        check_code(solid::open_archive_bytes(image), code, what);
    };
    const auto entry = [](solid::Index &m, std::string_view path) -> solid::Entry & {
        return *std::ranges::find(m.entries, path, &solid::Entry::path);
    };
    check(solid::open_archive_bytes(rewritten(bytes, [](solid::Index &) {})).has_value(),
          "an unchanged rewrite is accepted");
    refused("split file with one frame too many", [&](auto &m) { ++entry(m, "big").frames; });
    refused("split file with one frame too few", [&](auto &m) { --entry(m, "big").frames; });
    refused("split alias with another frame count",
            [&](auto &m) { entry(m, "big-copy").frames = 2; });
    refused("split alias with an offset", [&](auto &m) { entry(m, "big-copy").frame_offset = 1; });
    refused("split file at the wrong first frame", [&](auto &m) { ++entry(m, "big").frame; });
    refused("small file claiming two frames", [&](auto &m) { entry(m, "z.txt").frames = 2; });
    refused("frame count zero", [&](auto &m) { entry(m, "a.txt").frames = 0; });
    refused("a split piece of the wrong size", [&](auto &m) { m.frames[1].raw -= 1; });
    refused("a split piece in another group", [&](auto &m) { m.frames[2].group = 1; });
    refused("a listed directory with a file below it",
            [&](auto &m) { entry(m, "z.txt").path = "e1/z.txt"; });
    refused("a listed directory with a directory below it",
            [&](auto &m) { m.directories = {"e1", "e2", "e2/sub"}; });
    refused("directories out of order", [&](auto &m) { m.directories = {"e2/sub", "e1"}; });
    refused("a repeated directory", [&](auto &m) { m.directories = {"e1", "e1"}; });
    // Both pass the structural checks and are refused by the manifest checks (ADR-0005): the
    // same path as a file and a directory, and a ".." component.
    refused(
        "a directory named like a file", [&](auto &m) { m.directories = {"a.txt", "e1"}; },
        ErrorCode::unsafe_path);
    refused(
        "a bad directory path", [&](auto &m) { m.directories = {"../e1"}; },
        ErrorCode::unsafe_path);
    // Review 2026-12-14 R28: file paths that would leave the output or name something other than
    // a file there, every checksum right. Opening refuses them, and so does a whole extraction,
    // which writes nothing.
    for (const auto *bad : {"../escape", "a/../../escape", "/rooted", "C:/drive", "a:stream",
                            "NUL.txt", "com1", "trail.", "a\\b", "./a"}) {
        const auto image = rewritten(bytes, [&](solid::Index &m) { entry(m, "z.txt").path = bad; });
        check(!image.empty(), std::string{"rewrite with the path "} + bad);
        check_code(solid::open_archive_bytes(image), ErrorCode::unsafe_path,
                   std::string{"the file path "} + bad);
    }
    {
        const auto image =
            rewritten(bytes, [&](solid::Index &m) { entry(m, "z.txt").path = "../escape"; });
        const auto file = work / "escape.sarc";
        {
            std::ofstream image_file{file, std::ios::binary};
            image_file.write(reinterpret_cast<const char *>(image.data()),
                             static_cast<std::streamsize>(image.size()));
        }
        check_code(extract_archive(file, work / "escape-out", {}, extract_jobs(1, 1)),
                   ErrorCode::unsafe_path, "extracting an archive with ../escape");
        check(!fs::exists(work / "escape-out") && !fs::exists(work / "escape") && !leftovers(work),
              "writes nothing, inside or outside the output");
        fs::remove(file);
    }
    // Bytes after the end of the archive: the trailer is no longer at the end.
    {
        auto longer = rewritten(bytes, [](solid::Index &) {});
        longer.push_back(std::byte{0});
        // The footer magic is no longer the last eight bytes.
        check_code(solid::open_archive_bytes(longer), ErrorCode::malformed_archive,
                   "a byte after the archive's end is refused");
    }
    // More than the old M3 limit of 100 000 manifest entries: v1 readers accept 4 000 000 empty
    // directories (ADR-0017 item 4), so the path checks must not stop at 100 000.
    {
        const auto many = rewritten(bytes, [](solid::Index &m) {
            m.directories.clear();
            for (int i = 0; i < 150'000; ++i) {
                m.directories.push_back("many/" + std::to_string(1'000'000 + i));
            }
        });
        const auto opened = solid::open_archive_bytes(many);
        check(!many.empty() && opened && opened->index.directories.size() == 150'000,
              "150 000 empty directories are read" +
                  (opened ? std::string{} : " (" + opened.error().message + ")"));
    }
    // A non-canonical Seed of the same recipe (value + recipe_count) in both copies of the GEN
    // body, every checksum right: refused, so one recipe has one archive (ADR-0015 decision 8).
    {
        const std::vector<std::byte> image(reinterpret_cast<const std::byte *>(bytes.data()),
                                           reinterpret_cast<const std::byte *>(bytes.data()) +
                                               bytes.size());
        const auto opened = solid::open_archive_bytes(image);
        auto index = opened ? opened->index : solid::Index{};
        if (index.generations.empty()) {
            index.generations.emplace_back(); // an empty body: not shaped
        }
        auto &body = index.generations[0].body; // the copy in the trailer and in the record
        constexpr std::size_t seed_at = 20; // offset 8, index 4, first file 4, revision 2, length 2
        const bool shaped = body.size() >= seed_at + 4;
        if (shaped) {
            std::uint32_t v = 0;
            for (std::size_t i = 0; i < 4; ++i) {
                v |= std::to_integer<std::uint32_t>(body[seed_at + i]) << (8 * i);
            }
            check(v == solid::encode_seed(index.generations[0].recipe),
                  "the GEN body holds the canonical Seed");
            v += solid::recipe_count;
            for (std::size_t i = 0; i < 4; ++i) {
                body[seed_at + i] = static_cast<std::byte>((v >> (8 * i)) & 0xff);
            }
        }
        check(shaped, "non-canonical rewrite: GEN body");
        const auto record = solid::gen_record(body);
        const auto tail = shaped ? std::optional{solid::tail(index)} : std::nullopt;
        check(tail && tail->has_value(), "non-canonical rewrite: tail");
        if (tail && *tail) {
            std::vector<std::byte> forged(
                image.begin(),
                image.begin() + static_cast<std::ptrdiff_t>(opened->index.trailer_offset));
            std::ranges::copy(record,
                              forged.begin() + static_cast<std::ptrdiff_t>(solid::header_bytes));
            forged.insert(forged.end(), (*tail)->begin(), (*tail)->end());
            check_code(solid::open_archive_bytes(forged), ErrorCode::malformed_archive,
                       "a non-canonical Seed");
        }
    }
    // REV-002 3.3 item 9: the rest of the GEN body checks. Same body length (the frames stay where
    // they are), both copies changed, every checksum right.
    {
        const std::vector<std::byte> image(reinterpret_cast<const std::byte *>(bytes.data()),
                                           reinterpret_cast<const std::byte *>(bytes.data()) +
                                               bytes.size());
        const auto opened = solid::open_archive_bytes(image);
        const auto forged_body = [&](const std::function<void(std::vector<std::byte> &)> &change)
            -> std::vector<std::byte> {
            if (!opened || opened->index.generations.empty()) {
                return {};
            }
            auto index = opened->index;
            auto &body = index.generations[0].body;
            change(body);
            const auto record = solid::gen_record(body);
            const auto tail = solid::tail(index);
            if (!tail) {
                return {};
            }
            std::vector<std::byte> out(
                image.begin(), image.begin() + static_cast<std::ptrdiff_t>(index.trailer_offset));
            std::ranges::copy(record,
                              out.begin() + static_cast<std::ptrdiff_t>(solid::header_bytes));
            out.insert(out.end(), tail->begin(), tail->end());
            return out;
        };
        const auto gen_refused = [&](const std::string &what,
                                     const std::function<void(std::vector<std::byte> &)> &change,
                                     ErrorCode code) {
            const auto forged = forged_body(change);
            check(!forged.empty(), "GEN rewrite for: " + what);
            check_code(solid::open_archive_bytes(forged), code, what);
        };
        check(solid::open_archive_bytes(forged_body([](auto &) {})).has_value(),
              "an unchanged GEN rewrite is accepted");
        // Layout: offset 8, index 4, first file 4, revision 2, length 2, Seed 4, keys 4, groups 4,
        // then 16 bytes per group (offset 8, size 4, CRC32C 4), all zero in format 1.
        gen_refused(
            "GEN record at another offset", [](auto &b) { b[0] ^= std::byte{1}; },
            ErrorCode::malformed_archive);
        gen_refused(
            "GEN record with another generation index", [](auto &b) { b[8] = std::byte{1}; },
            ErrorCode::malformed_archive);
        gen_refused(
            "GEN record with another first file", [](auto &b) { b[12] = std::byte{1}; },
            ErrorCode::malformed_archive);
        gen_refused(
            "an unknown mapping revision", [](auto &b) { b[16] = std::byte{7}; },
            ErrorCode::unsupported_feature);
        gen_refused(
            "mapping revision 3", [](auto &b) { b[16] = std::byte{3}; },
            ErrorCode::unsupported_feature);
        // ADR-0019: a recipe's record carries exactly one revision (4 without the x86 filter, 5
        // with it), so the same number under the other revision, or the other half's number
        // under the same revision, is not a canonical record.
        gen_refused(
            "the other of revisions 4 and 5", [](auto &b) { b[16] ^= std::byte{1}; },
            ErrorCode::malformed_archive);
        gen_refused(
            "the number of the recipe with the other filter",
            [](auto &b) {
                std::uint32_t v = 0;
                for (std::size_t i = 0; i < 4; ++i) {
                    v |= std::to_integer<std::uint32_t>(b[20 + i]) << (8 * i);
                }
                v = v < solid::recipe_count_r4 ? v + solid::recipe_count_r4
                                               : v - solid::recipe_count_r4;
                for (std::size_t i = 0; i < 4; ++i) {
                    b[20 + i] = static_cast<std::byte>((v >> (8 * i)) & 0xff);
                }
            },
            ErrorCode::malformed_archive);
        gen_refused(
            "a Seed field of another length", [](auto &b) { b[18] = std::byte{5}; },
            ErrorCode::unsupported_feature);
        gen_refused(
            "a key table larger than the groups", [](auto &b) { b[24] = std::byte{1}; },
            ErrorCode::malformed_archive);
        gen_refused(
            "a reserved group offset set", [](auto &b) { b[b.size() - 16] = std::byte{1}; },
            ErrorCode::malformed_archive);
        gen_refused(
            "a reserved group CRC32C set", [](auto &b) { b.back() = std::byte{1}; },
            ErrorCode::malformed_archive);
    }
    // REV-002 3.3 item 9: the footer on its own, from this archive's last 24 bytes.
    {
        const auto size = static_cast<std::uint64_t>(bytes.size());
        std::vector<std::byte> foot(solid::footer_bytes);
        std::memcpy(foot.data(), bytes.data() + bytes.size() - foot.size(), foot.size());
        const auto parsed = solid::parse_footer(foot, size);
        check(parsed && parsed->trailer_offset + parsed->trailer_size == size - solid::footer_bytes,
              "the footer parses and names the trailer before it");
        auto bad_magic = foot;
        bad_magic.back() ^= std::byte{1};
        check_code(solid::parse_footer(bad_magic, size), ErrorCode::malformed_archive,
                   "a footer magic off by a bit");
        check_code(solid::parse_footer(std::span{foot}.first(foot.size() - 1), size),
                   ErrorCode::malformed_archive, "a short footer");
        check_code(solid::parse_footer(foot, solid::header_bytes + solid::footer_bytes - 1),
                   ErrorCode::malformed_archive, "an archive smaller than header and footer");
        check_code(solid::parse_footer(foot, size + 1), ErrorCode::malformed_archive,
                   "a trailer that does not end at the footer");
        const auto with_offset = [&](std::uint64_t offset, std::uint32_t trailer_size) {
            auto f = foot;
            for (std::size_t i = 0; i < 8; ++i) {
                f[i] = static_cast<std::byte>((offset >> (8 * i)) & 0xff);
            }
            for (std::size_t i = 0; i < 4; ++i) {
                f[8 + i] = static_cast<std::byte>((trailer_size >> (8 * i)) & 0xff);
            }
            return f;
        };
        const auto footer_at = size - solid::footer_bytes;
        check(solid::parse_footer(
                  with_offset(solid::header_bytes,
                              static_cast<std::uint32_t>(footer_at - solid::header_bytes)),
                  size)
                  .has_value(),
              "a trailer right after the header is in range");
        check_code(solid::parse_footer(
                       with_offset(solid::header_bytes - 1,
                                   static_cast<std::uint32_t>(footer_at - solid::header_bytes + 1)),
                       size),
                   ErrorCode::malformed_archive, "a trailer inside the header");
        check_code(solid::parse_footer(with_offset(footer_at + 1, 0), size),
                   ErrorCode::malformed_archive, "a trailer past the footer");
    }
    for (const auto &[what, path] : {std::pair{"a second file with the same path", "big"},
                                     std::pair{"a file path differing only in case", "BIG"}}) {
        const auto image =
            rewritten(bytes, [&](solid::Index &m) { entry(m, "z.txt").path = path; });
        const auto opened = solid::open_archive_bytes(image);
        check(!image.empty() && !opened && opened.error().code == ErrorCode::unsafe_path &&
                  opened.error().message.find("colliding") != std::string::npos,
              std::string{what} +
                  (opened ? std::string{" (got success)"} : " (" + opened.error().message + ")"));
    }
    // Review 2026-12-14 C1: the directories the paths imply are checked without being built, and
    // each path's depth comes first. "E2/other" implies "E2", which collides with the "e2" of
    // "e2/sub"; 65 components are one too many.
    {
        const auto image =
            rewritten(bytes, [](solid::Index &m) { m.directories = {"E2/other", "e1", "e2/sub"}; });
        const auto opened = solid::open_archive_bytes(image);
        check(!image.empty() && !opened && opened.error().code == ErrorCode::unsafe_path &&
                  opened.error().message.find("colliding") != std::string::npos,
              "an implied directory spelled two ways" +
                  (opened ? std::string{" (got success)"} : " (" + opened.error().message + ")"));
        std::string deep = "d";
        for (int i = 0; i < 64; ++i) {
            deep += "/d";
        }
        const auto deep_image =
            rewritten(bytes, [&](solid::Index &m) { m.directories = {deep, "e1", "e2/sub"}; });
        const auto deep_opened = solid::open_archive_bytes(deep_image);
        check(!deep_image.empty() && !deep_opened &&
                  deep_opened.error().code == ErrorCode::resource_limit,
              "a directory of 65 components" + (deep_opened
                                                    ? std::string{" (got success)"}
                                                    : " (" + deep_opened.error().message + ")"));
    }
    // Review 2026-12-14 R10: parse_index itself requires generation 0 right after the header, as
    // the writer's own read-back calls it without gen_records. The index shifted by 8 bytes
    // throughout (the record, its body's own offset, the frames, the trailer) is consistent but
    // for the gap.
    {
        const auto opened = solid::open_archive_bytes(rewritten(bytes, [](solid::Index &) {}));
        const auto reparse =
            [&](std::uint64_t shift) -> std::expected<solid::Index, seedarc::Error> {
            auto index = opened->index;
            auto &g0 = index.generations[0];
            g0.record_offset += shift;
            for (int i = 0; i < 8; ++i) { // the body starts with its own offset, 8 bytes LE
                g0.body[static_cast<std::size_t>(i)] =
                    static_cast<std::byte>((g0.record_offset >> (8 * i)) & 0xFF);
            }
            for (auto &f : index.frames) {
                f.offset += shift;
            }
            index.trailer_offset += shift;
            const auto tail = solid::tail(index);
            if (!tail) {
                return std::unexpected(tail.error());
            }
            const auto footer = solid::parse_footer(std::span{*tail}.last(solid::footer_bytes),
                                                    index.trailer_offset + tail->size());
            if (!footer) {
                return std::unexpected(footer.error());
            }
            const auto raw = solid::decode_trailer(
                std::span{*tail}.first(static_cast<std::size_t>(footer->trailer_size)));
            if (!raw) {
                return std::unexpected(raw.error());
            }
            const std::vector<std::vector<std::byte>> records{solid::gen_record(g0.body)};
            return solid::parse_index(solid::header(index.trailer_level), records, *raw, *footer);
        };
        check(opened && opened->index.generations.size() == 1 && reparse(0).has_value(),
              "parse_index takes the index as written");
        const auto shifted = opened ? reparse(8) : std::expected<solid::Index, seedarc::Error>{};
        check(opened && !shifted && shifted.error().code == ErrorCode::malformed_archive,
              "parse_index refuses generation 0 away from the header" +
                  (shifted ? std::string{" (got success)"} : " (" + shifted.error().message + ")"));
    }
    // Review 2026-12-14 R12: trailer_raw_bytes matches what tail() writes, and check_index_limits
    // refuses sizes past 2^64 and a trailer past max_trailer_raw.
    {
        const auto opened = solid::open_archive_bytes(rewritten(bytes, [](solid::Index &) {}));
        check(opened &&
                  solid::trailer_raw_bytes(opened->index) == opened->index.trailer_raw_bytes &&
                  solid::check_index_limits(opened->index).has_value(),
              "trailer_raw_bytes is the raw trailer's size");
        solid::Index huge;
        huge.entries.resize(2);
        huge.entries[0].size = std::uint64_t{1} << 63;
        huge.entries[1].size = std::uint64_t{1} << 63;
        check_code(solid::check_index_limits(huge), ErrorCode::resource_limit, "sizes past 2^64");
        huge.entries[1].size -= 1;
        check(solid::check_index_limits(huge).has_value(), "sizes up to 2^64 - 1");
        // A trailer past 256 MiB is not built here (it would take that much memory); the limit
        // is one comparison against the exact size checked above.
    }
    // Review 2026-12-14 R16: several inputs of one name are refused, even when their files would
    // not collide (two directories "dir" used to be merged into one).
    {
        write_all(work / "in-a" / "dir" / "one.txt", text("one ", 10));
        write_all(work / "in-b" / "dir" / "two.txt", text("two ", 10));
        write_all(work / "in-c" / "DIR" / "three.txt", text("three ", 10));
        write_all(work / "in-d" / "dir", text("a file ", 10));
        const auto options = pack_options("solid/zstd-1/g1-r0/frame-16MiB", 1u);
        for (const auto &[second, what] :
             {std::pair{work / "in-b" / "dir", "two directories of one name"},
              std::pair{work / "in-c" / "DIR", "names differing in case"},
              std::pair{work / "in-d" / "dir", "a file and a directory of one name"}}) {
            const std::vector<fs::path> inputs{work / "in-a" / "dir", second};
            check_code(pack_tree(inputs, work / "in.sarc", options), ErrorCode::invalid_argument,
                       what);
            check(!fs::exists(work / "in.sarc") && !leftovers(work), "and nothing is written");
        }
        const std::vector<fs::path> distinct{work / "in-a" / "dir",
                                             work / "in-c" / "DIR" / "three.txt"};
        check(pack_tree(distinct, work / "in.sarc", options).has_value(),
              "inputs of different names pack");
    }
    // Review 2026-12-14 R18: memory_budget_percent outside 1..100 is refused before anything is
    // written; a set memory_budget makes it unused.
    {
        write_all(work / "pct" / "f.txt", text("percent ", 10));
        for (const std::uint32_t pct : {0u, 101u}) {
            auto options = pack_options("solid/zstd-1/g1-r0/frame-16MiB", 1u);
            options.memory_budget_percent = pct;
            check_code(pack_tree(work / "pct", work / "pct.sarc", options),
                       ErrorCode::invalid_argument,
                       "memory_budget_percent " + std::to_string(pct) + " refused");
            check(!fs::exists(work / "pct.sarc") && !leftovers(work), "and nothing is written");
        }
        auto options = pack_options("solid/zstd-1/g1-r0/frame-16MiB", 1u);
        options.memory_budget_percent = 0;
        options.memory_budget = std::uint64_t{1} << 30;
        check(pack_tree(work / "pct", work / "pct.sarc", options).has_value(),
              "an explicit memory_budget leaves the percent unused");
    }
    // REV-002 3.3 item 9: recipe frames without dedup, and an all-empty frame.
    {
        const auto plain_tree = work / "plain";
        write_all(plain_tree / "x.txt", text("same ", 20));
        write_all(plain_tree / "y.txt", text("same ", 20));
        write_all(plain_tree / "zz-empty", {});
        const auto plain = work / "plain.sarc";
        check(pack_tree(plain_tree, plain, pack_options("solid/zstd-1/g1-r0/frame-16MiB", 1u))
                  .has_value(),
              "pack without dedup");
        const auto plain_bytes = read_all(plain);
        const auto plain_refused = [&](const std::string &what,
                                       const std::function<void(solid::Index &)> &change) {
            const auto image = rewritten(plain_bytes, change);
            check(!image.empty(), "rewrite for: " + what);
            // The recipe check itself, not an earlier one (offsets, sizes) that the change trips.
            const auto opened = solid::open_archive_bytes(image);
            check(!opened && opened.error().code == ErrorCode::malformed_archive &&
                      opened.error().message.find("do not follow the recipe") != std::string::npos,
                  what + (opened ? std::string{" (got success)"}
                                 : " (" + opened.error().message + ")"));
        };
        check(solid::open_archive_bytes(rewritten(plain_bytes, [](solid::Index &) {})).has_value(),
              "an unchanged rewrite without dedup is accepted");
        // y.txt made an alias of x.txt, with the frame as dedup would have written it: only the
        // missing dedup flag is left to refuse it.
        plain_refused("an alias in an archive without dedup", [&](auto &m) {
            auto &y = entry(m, "y.txt");
            y.frame_offset = entry(m, "x.txt").frame_offset;
            m.frames[y.frame].raw -= y.size;
            entry(m, "zz-empty").frame_offset -= y.size; // it follows y in the frame
        });
        const auto empty_tree = work / "only-empty";
        write_all(empty_tree / "e1", {});
        write_all(empty_tree / "e2", {});
        const auto empty_archive = work / "only-empty.sarc";
        check(
            pack_tree(empty_tree, empty_archive, pack_options("solid/zstd-1/g1-r0/frame-16MiB", 1u))
                .has_value(),
            "pack only empty files");
        const auto empty_bytes = read_all(empty_archive);
        const auto empty_opened =
            solid::open_archive_bytes(rewritten(empty_bytes, [](solid::Index &) {}));
        check(empty_opened && empty_opened->index.frames.size() == 1 &&
                  empty_opened->index.frames[0].raw == 1,
              "an all-empty frame holds one byte");
        const auto empty_image =
            rewritten(empty_bytes, [](solid::Index &m) { m.frames[0].raw = 2; });
        const auto empty_refused = solid::open_archive_bytes(empty_image);
        check(!empty_image.empty() && !empty_refused &&
                  empty_refused.error().code == ErrorCode::malformed_archive &&
                  empty_refused.error().message.find("do not follow the recipe") !=
                      std::string::npos,
              "an all-empty frame claiming two bytes" +
                  (empty_refused ? std::string{" (got success)"}
                                 : " (" + empty_refused.error().message + ")"));
    }
    // A wrong CRC32C of a split file (and of its alias, which must match it): the index is fine,
    // the last piece is not.
    const auto crc_bad = rewritten(bytes, [&](solid::Index &m) {
        entry(m, "big").crc ^= 1;
        entry(m, "big-copy").crc ^= 1;
    });
    auto crc_archive = solid::open_archive_bytes(crc_bad);
    std::uint64_t pieces = 0;
    check(
        crc_archive &&
            !solid::visit_files(*crc_archive,
                                [&](const solid::Entry &e, std::span<const std::byte>,
                                    const solid::Piece &p) -> std::expected<void, seedarc::Error> {
                                    pieces += e.path == "big" && !p.last ? 1 : 0;
                                    return {};
                                },
                                {})
                 .has_value() &&
            pieces == 2,
        "a split file's checksum is checked at its last piece");
    write_all(work / "crc-bad.sarc",
              {reinterpret_cast<const char *>(crc_bad.data()),
               reinterpret_cast<const char *>(crc_bad.data()) + crc_bad.size()});
    check_code(extract_archive(work / "crc-bad.sarc", work / "crc-bad-out"),
               ErrorCode::integrity_error, "extracting a split file with a bad checksum fails");
    check(!fs::exists(work / "crc-bad-out") && !leftovers(work), "and publishes nothing");
}

namespace {
// Union of two snapshots (the trees share no file paths).
std::map<std::string, std::vector<char>> merged(std::map<std::string, std::vector<char>> a,
                                                const std::map<std::string, std::vector<char>> &b) {
    a.insert(b.begin(), b.end());
    return a;
}
} // namespace

// P7 (ADR-0016): appended generations, selective extraction and consolidation.
void generation_tests(const fs::path &work) {
    constexpr std::size_t limit = 16u << 20;
    const std::string recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
    const std::string fastest = "solid/zstd-3/g1-r0/frame-32MiB/dedup";
    const auto base = work / "gen-base";
    make_tree(base);
    // The second generation: a split file, a copy of a first-generation file (stored again: dedup
    // stays inside one generation), a copy inside the generation (an alias), an empty directory.
    const auto more = work / "gen-more";
    write_all(more / "new" / "big", blocks(limit + 4321, 31));
    write_all(more / "new" / "x-copy.txt", read_all(base / "a" / "x.txt"));
    write_all(more / "new" / "twin-1", text("twin ", 80));
    write_all(more / "new" / "twin-2", text("twin ", 80));
    write_all(more / "top.txt", text("top ", 10));
    fs::create_directories(more / "hollow");
    const auto third = work / "gen-third";
    write_all(third / "z" / "last.txt", text("third generation ", 40));

    const auto g1 = work / "gen-1.sarc";
    const auto g2 = work / "gen-2.sarc";
    check(pack_tree(base, g1, pack_options(recipe, 2u)).has_value(), "generations: base pack");
    const auto added = append_tree(g1, more, g2, pack_options("", 1u));
    check(added && added->generation == 1 && added->recipe_from_last && added->added.files == 5 &&
              added->added.split_files == 1 && added->added.recipe == recipe &&
              added->added.empty_directories == 1 && added->old_archive_bytes == fs::file_size(g1),
          "append: generation 1 with the last generation's recipe" +
              (added ? "" : ": " + added.error().message));
    if (!added) {
        return;
    }
    check(append_tree(g1, more, work / "gen-2-j4.sarc", pack_options("", 4u)).has_value() &&
              read_all(g2) == read_all(work / "gen-2-j4.sarc"),
          "append bytes do not depend on the thread count");
    // The old archive up to its trailer is copied byte for byte (same recipe: same header).
    {
        const auto old = solid::open_archive(g1);
        const auto a = read_all(g1);
        const auto b = read_all(g2);
        check(old && b.size() > old->index.trailer_offset &&
                  std::equal(a.begin(),
                             a.begin() + static_cast<std::ptrdiff_t>(old->index.trailer_offset),
                             b.begin()),
              "append copies the old generations unchanged");
    }
    const auto d2 = describe_archive(g2);
    check(d2 && d2->generations.size() == 2 && d2->files == 10 && d2->generations[0].files == 5 &&
              d2->generations[1].files == 5 && d2->recipe == recipe && d2->split_files == 1 &&
              d2->alias_files == 2, // a/dup.txt and new/twin-2; new/x-copy.txt is stored again
          "describe lists both generations");
    const auto v2 = verify_archive(g2);
    check(v2 && v2->files == 10, "verify reads every generation");
    const auto out2 = work / "gen-2-out";
    const auto x2 = extract_archive(g2, out2);
    check(x2 && x2->files == 10 && snapshot(out2) == merged(snapshot(base), snapshot(more)),
          "a two-generation archive round-trips");

    // A third generation with its own recipe (and so its own trailer level).
    const auto g3 = work / "gen-3.sarc";
    const auto third_added = append_tree(g2, third, g3, pack_options(fastest, std::nullopt));
    const auto d3 = describe_archive(g3);
    check(third_added && !third_added->recipe_from_last && d3 && d3->generations.size() == 3 &&
              d3->generations[2].recipe == fastest && d3->recipe == fastest &&
              d3->generations[0].recipe == recipe && d3->trailer_level == 3,
          "a generation with its own recipe");
    {
        // list: each file's generation; the copy of a first-generation file is stored again.
        const auto l3 = list_archive(g3);
        std::vector<std::uint32_t> per(3, 0);
        bool x_copy_alias = true;
        if (l3) {
            for (const auto &f : l3->files) {
                per[std::min<std::size_t>(f.generation, 2)] += 1;
                if (f.path == "new/x-copy.txt") {
                    x_copy_alias = f.alias;
                }
            }
        }
        check(l3 && l3->files.size() == 11 && per == std::vector<std::uint32_t>{5, 5, 1} &&
                  !x_copy_alias && std::ranges::count_if(l3->files, &ListedFile::alias) == 2,
              "list: files by generation, aliases only within one");
    }
    const auto out3 = work / "gen-3-out";
    check(extract_archive(g3, out3).has_value() &&
              snapshot(out3) == merged(merged(snapshot(base), snapshot(more)), snapshot(third)),
          "a three-generation archive round-trips");

    // Refusals: nothing written, nothing left.
    check_code(append_tree(g1, base, work / "gen-same.sarc", pack_options("", 1u)),
               ErrorCode::output_conflict, "append of paths the archive holds");
    write_all(work / "gen-case" / "A" / "x.txt", text("case ", 3));
    check_code(append_tree(g1, work / "gen-case", work / "gen-case.sarc", pack_options("", 1u)),
               ErrorCode::output_conflict, "append of a path differing only in case");
    write_all(work / "gen-file-dir" / "a", text("file where a directory is ", 3));
    check_code(
        append_tree(g1, work / "gen-file-dir", work / "gen-file-dir.sarc", pack_options("", 1u)),
        ErrorCode::output_conflict, "append of a file where the archive has a directory");
    fs::create_directories(work / "gen-empty" / "only-a-directory");
    check_code(append_tree(g1, work / "gen-empty", work / "gen-empty.sarc", pack_options("", 1u)),
               ErrorCode::invalid_argument, "append of no files");
    check_code(append_tree(g1, more, work / "gen-bad.sarc", pack_options("solid/zip", 1u)),
               ErrorCode::invalid_argument, "append with a bad recipe");
    check_code(append_tree(g1, more, g2, pack_options("", 1u)), ErrorCode::output_conflict,
               "append never replaces its output");
    for (const auto *name : {"gen-same.sarc", "gen-case.sarc", "gen-file-dir.sarc",
                             "gen-empty.sarc", "gen-bad.sarc"}) {
        check(!fs::exists(work / name), std::string{"refused append wrote "} + name);
    }
    check(!leftovers(work), "refused appends leave no temporaries");

    // Selective extraction: a folder (not the sibling sharing its prefix), a split file; only the
    // frames holding them are decoded.
    {
        const auto some = work / "gen-some";
        const std::vector<std::string> paths{"a", "new/big", "hollow/"};
        const auto got = extract_archive(g2, some, paths);
        auto want = snapshot(out2);
        std::erase_if(want, [](const auto &kv) {
            const auto &p = kv.first;
            return !(p == "a/" || p.starts_with("a/") || p == "new/" || p == "new/big" ||
                     p == "hollow/");
        });
        check(got && got->files == 3 && got->frames < d2->frames && snapshot(some) == want,
              "extract of a folder, a split file and an empty directory");
        const std::vector<std::string> unknown{"a", "a/x"};
        check_code(extract_archive(g2, work / "gen-none", unknown), ErrorCode::invalid_argument,
                   "a path naming nothing is refused");
        const std::vector<std::string> empty_path{"/"};
        check_code(extract_archive(g2, work / "gen-none", empty_path), ErrorCode::invalid_argument,
                   "an empty path is refused");
        check(!fs::exists(work / "gen-none") && !leftovers(work),
              "refused selections write nothing");
    }

    // Consolidation: the bytes of packing the same tree; one generation stays as it is.
    const auto c2 = consolidate_archive(g2, work / "gen-2-one.sarc", pack_options("", 2u));
    check(c2 && c2->generations_before == 2 && c2->recipe_from_last && c2->leftover.empty() &&
              c2->packed.files == 10,
          "consolidate two generations" + (c2 ? "" : ": " + c2.error().message));
    check(pack_tree(out2, work / "gen-2-packed.sarc", pack_options(recipe, 1u)).has_value() &&
              read_all(work / "gen-2-one.sarc") == read_all(work / "gen-2-packed.sarc"),
          "consolidate equals packing the extracted tree");
    check(consolidate_archive(g1, work / "gen-1-again.sarc", pack_options("", 1u)).has_value() &&
              read_all(work / "gen-1-again.sarc") == read_all(g1),
          "consolidating one generation with its recipe gives the same bytes");
    const auto c3 = consolidate_archive(g3, work / "gen-3-one.sarc", pack_options(recipe, 1u));
    const auto dc3 = describe_archive(work / "gen-3-one.sarc");
    check(c3 && !c3->recipe_from_last && dc3 && dc3->generations.size() == 1 &&
              dc3->recipe == recipe && verify_archive(work / "gen-3-one.sarc").has_value(),
          "consolidate with a chosen recipe");
    check_code(consolidate_archive(g2, work / "gen-2-one.sarc", pack_options("", 1u)),
               ErrorCode::output_conflict, "consolidate never replaces its output");
    check_code(consolidate_archive(g2, work / "gen-bad-c.sarc", pack_options("solid/zip", 1u)),
               ErrorCode::invalid_argument, "consolidate with a bad recipe");
    check(!fs::exists(work / "gen-bad-c.sarc") && !leftovers(work),
          "consolidate leaves no temporaries");

    // Index damage across generations, past the trailer checksum.
    const auto bytes = read_all(g2);
    const auto refused = [&](const std::string &what,
                             const std::function<void(solid::Index &)> &change,
                             ErrorCode code = ErrorCode::malformed_archive) {
        const auto image = rewritten(bytes, change);
        check(!image.empty(), "rewrite for: " + what);
        check_code(solid::open_archive_bytes(image), code, what);
    };
    check(solid::open_archive_bytes(rewritten(bytes, [](solid::Index &) {})).has_value(),
          "an unchanged two-generation rewrite is accepted");
    refused("a GEN record at another offset", [](auto &m) { m.generations[1].record_offset += 1; });
    refused("a generation adding no files",
            [](auto &m) { m.generations[0].end_file = m.generations[1].end_file; });
    refused("generations out of order",
            [](auto &m) { std::swap(m.generations[0], m.generations[1]); });
    refused("a frame of the wrong generation", [](auto &m) { m.frames.back().generation = 0; });
    refused("a frame of a generation that does not exist",
            [](auto &m) { m.frames.back().generation = 2; });
    refused("an entry in another generation's frame", [](auto &m) {
        auto &e = m.entries.back();
        e.frame = m.entries.front().frame;
        e.frame_offset = m.entries.front().frame_offset;
    });
    // Every structural check passes (one group, sizes unchanged); the manifest finds the
    // duplicate path across the generations.
    refused(
        "a path in two generations",
        [](auto &m) { m.entries.back().path = m.entries.front().path; }, ErrorCode::unsafe_path);
    refused("a generation dropped", [](auto &m) {
        m.generations.pop_back();
        m.generations[0].end_file = static_cast<std::uint32_t>(m.entries.size());
    });
}

// More files than the old M3 limit of 100 000 manifest entries, from a real directory: packing
// (default max_files 2 000 000) and reading must both go past it. Its own CTest case
// (solid.many_files), since creating 101 000 files takes a while on some file systems.
void many_files_tests(const fs::path &work) {
    const auto tree = work / "many";
    constexpr int dirs = 101;
    constexpr int per_dir = 1000;
    for (int d = 0; d < dirs; ++d) {
        const auto dir = tree / std::to_string(1000 + d);
        fs::create_directories(dir);
        for (int f = 0; f < per_dir; ++f) {
            std::ofstream{dir / std::to_string(10000 + f), std::ios::binary};
        }
    }
    const auto archive = work / "many.sarc";
    const auto packed =
        pack_tree(tree, archive, pack_options("solid/zstd-3/g1-r0/frame-16MiB", 4u));
    check(packed.has_value(),
          "101 000 files packed" + (packed ? std::string{} : " (" + packed.error().message + ")"));
    const auto described = describe_archive(archive);
    check(described && described->files == std::uint64_t{dirs} * per_dir,
          "101 000 files described");
    const auto verified = verify_archive(archive);
    check(verified.has_value(),
          "101 000 files verified" +
              (verified ? std::string{} : " (" + verified.error().message + ")"));
}
} // namespace solid_test
#endif