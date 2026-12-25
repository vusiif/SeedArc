// SPDX-License-Identifier: GPL-3.0-or-later
// Research tool for V2-F2 (mixed-recipes-r0): standalone PPMd7 (PPMdH with 7-Zip range coder,
// third_party/7zip/C/Ppmd7*.c) encoder and byte-for-byte verifier using SeedArc's 32 MiB solid
// framing and whole-file deduplication layout (core/solid/layout.cpp). Measurement only; never
// connected to product code or archive formats.
//
//   seedarc_ppmd7_probe encode <dir> -o <bundle> --order <2..32> --mem-mib <M>
//                              [--frame-mib 32] [--jobs auto|<1..16>] [--memory-budget <bytes>]
//                              [--no-dedup]
//   seedarc_ppmd7_probe verify <bundle> <dir> [--jobs auto|<1..16>] [--memory-budget <bytes>]
//
// Prints one JSON line to stdout. Exits 0 only when every frame encodes / decodes and matches
// the original files byte-for-byte.

#include "Ppmd7.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr std::uint64_t kMiB = 1ULL << 20;
constexpr std::size_t kMaxJobs = 16;
constexpr std::array<char, 8> kMagic{'P', 'P', 'M', 'D', '7', 'P', 'R', 'B'};

void *c_alloc(ISzAllocPtr, std::size_t size) { return std::malloc(size == 0 ? 1 : size); }
void c_free(ISzAllocPtr, void *ptr) { std::free(ptr); }
const ISzAlloc kAlloc{c_alloc, c_free};

struct Ppmd7Guard {
    CPpmd7 state{};
    Ppmd7Guard() { Ppmd7_Construct(&state); }
    ~Ppmd7Guard() { Ppmd7_Free(&state, &kAlloc); }
    Ppmd7Guard(const Ppmd7Guard &) = delete;
    Ppmd7Guard &operator=(const Ppmd7Guard &) = delete;
};

struct VecByteOut {
    IByteOut vt{};
    std::vector<std::uint8_t> *buf = nullptr;
    bool oom = false;

    static void write_cb(IByteOutPtr p, Byte b) {
        auto *self = reinterpret_cast<VecByteOut *>(const_cast<IByteOut *>(p));
        if (self->oom) {
            return;
        }
        try {
            self->buf->push_back(b);
        } catch (...) {
            self->oom = true;
        }
    }

    explicit VecByteOut(std::vector<std::uint8_t> &target) : buf(&target) { vt.Write = &write_cb; }
};

struct SliceByteIn {
    IByteIn vt{};
    const std::uint8_t *data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
    bool extra = false;

    static Byte read_cb(IByteInPtr p) {
        auto *self = reinterpret_cast<SliceByteIn *>(const_cast<IByteIn *>(p));
        if (self->pos < self->size) {
            return self->data[self->pos++];
        }
        self->extra = true;
        return 0;
    }

    SliceByteIn(const std::uint8_t *d, std::size_t s) : data(d), size(s) { vt.Read = &read_cb; }
};

struct FileEntry {
    fs::path disk_path;
    std::string rel_path;
    std::uint64_t size = 0;
    bool is_alias = false;
};

struct Piece {
    std::size_t file_index = 0;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

struct FramePlan {
    std::vector<Piece> pieces;
    std::uint64_t raw = 0;
};

struct LayoutResult {
    std::vector<FileEntry> files;
    std::vector<FramePlan> frames;
    std::uint64_t input_bytes = 0;
    std::uint64_t alias_files = 0;
    std::uint64_t alias_bytes = 0;
    std::uint64_t raw_bytes = 0;
    std::uint64_t max_frame_raw = 0;
};

bool parse_u64(std::string_view s, std::uint64_t &out) {
    if (s.empty()) {
        return false;
    }
    std::uint64_t v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        return false;
    }
    out = v;
    return true;
}

std::optional<std::uint64_t> memory_limit_bytes() {
#ifdef _WIN32
    MEMORYSTATUSEX st{};
    st.dwLength = sizeof(st);
    if (!GlobalMemoryStatusEx(&st)) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(st.ullTotalPhys);
#else
    std::optional<std::uint64_t> limit;
    {
        std::ifstream f("/proc/meminfo");
        std::string key;
        std::uint64_t kib = 0;
        std::string unit;
        while (f >> key >> kib >> unit) {
            if (key == "MemTotal:") {
                limit = kib * 1024ULL;
                break;
            }
        }
    }
    auto apply_cgroup = [&](const char *path) {
        std::ifstream f(path);
        std::string line;
        if (std::getline(f, line) && !line.empty() && line != "max") {
            std::uint64_t v = 0;
            if (parse_u64(line, v) && v > 0 && v < (1ULL << 60)) {
                limit = limit ? std::min(*limit, v) : v;
            }
        }
    };
    apply_cgroup("/sys/fs/cgroup/memory.max");
    apply_cgroup("/sys/fs/cgroup/memory/memory.limit_in_bytes");
    return limit;
#endif
}

struct JobDecision {
    std::size_t workers = 1;
    bool automatic = true;
    std::string limited_by = "cores";
    std::uint64_t hardware_cores = 1;
    std::uint64_t budget_bytes = 0;
    std::uint64_t per_worker_bytes = 0;
};

JobDecision decide_jobs(std::optional<std::size_t> requested,
                        std::optional<std::uint64_t> memory_budget, std::uint64_t mem_bytes,
                        std::uint64_t max_frame_raw, std::size_t frame_count) {
    JobDecision d;
    d.hardware_cores = std::max<std::uint64_t>(1, std::thread::hardware_concurrency());
    d.per_worker_bytes = mem_bytes + max_frame_raw * 2 + (16ULL * kMiB);
    const auto phys = memory_limit_bytes();
    if (memory_budget) {
        d.budget_bytes = *memory_budget;
    } else if (phys) {
        d.budget_bytes = *phys / 2;
    }
    if (frame_count == 0) {
        d.workers = 1;
        d.automatic = !requested.has_value();
        d.limited_by = requested.has_value() ? "explicit" : "frames";
        return d;
    }
    if (requested) {
        d.automatic = false;
        d.workers = std::clamp<std::size_t>(*requested, 1, kMaxJobs);
        if (d.workers > frame_count) {
            d.workers = frame_count;
            d.limited_by = "frames";
        } else {
            d.limited_by = "explicit";
        }
        return d;
    }
    d.automatic = true;
    const auto cap = std::max<std::uint64_t>(
        1, std::min<std::uint64_t>({kMaxJobs, d.hardware_cores, frame_count}));
    if (d.budget_bytes == 0) {
        d.workers = static_cast<std::size_t>(cap);
        d.limited_by = (cap == frame_count) ? "frames" : (cap == kMaxJobs ? "cap" : "cores");
        return d;
    }
    const auto by_memory = d.per_worker_bytes == 0 ? cap : d.budget_bytes / d.per_worker_bytes;
    if (by_memory == 0) {
        d.workers = 1;
        d.limited_by = "memory_over_budget";
    } else if (by_memory < cap) {
        d.workers = static_cast<std::size_t>(by_memory);
        d.limited_by = "memory";
    } else {
        d.workers = static_cast<std::size_t>(cap);
        d.limited_by = (cap == frame_count) ? "frames" : (cap == kMaxJobs ? "cap" : "cores");
    }
    return d;
}

bool read_file_slice(const fs::path &path, std::uint64_t offset, std::uint64_t size,
                     std::uint8_t *dst, std::string &err) {
    if (size == 0) {
        return true;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "cannot open file: " + path.string();
        return false;
    }
    if (offset > 0) {
        f.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!f) {
            err = "seek failed: " + path.string();
            return false;
        }
    }
    f.read(reinterpret_cast<char *>(dst), static_cast<std::streamsize>(size));
    if (!f || static_cast<std::uint64_t>(f.gcount()) != size) {
        err = "short read: " + path.string();
        return false;
    }
    return true;
}

std::optional<std::uint64_t> fnv1a_file(const fs::path &path, std::string &err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "cannot open for dedup hash: " + path.string();
        return std::nullopt;
    }
    std::uint64_t h = 14695981039346656037ULL;
    std::array<char, 65536> buf{};
    while (f) {
        f.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto n = static_cast<std::size_t>(f.gcount());
        for (std::size_t i = 0; i < n; ++i) {
            h ^= static_cast<std::uint8_t>(buf[i]);
            h *= 1099511628211ULL;
        }
    }
    if (f.bad()) {
        err = "read error while hashing: " + path.string();
        return std::nullopt;
    }
    return h;
}

std::optional<bool> files_equal(const fs::path &a, const fs::path &b, std::string &err) {
    std::ifstream fa(a, std::ios::binary);
    std::ifstream fb(b, std::ios::binary);
    if (!fa || !fb) {
        err = "cannot open files for dedup compare";
        return std::nullopt;
    }
    std::array<char, 65536> ba{};
    std::array<char, 65536> bb{};
    while (true) {
        fa.read(ba.data(), static_cast<std::streamsize>(ba.size()));
        fb.read(bb.data(), static_cast<std::streamsize>(bb.size()));
        const auto na = static_cast<std::size_t>(fa.gcount());
        const auto nb = static_cast<std::size_t>(fb.gcount());
        if (na != nb) {
            return false;
        }
        if (na == 0) {
            if (fa.bad() || fb.bad()) {
                err = "read error during dedup compare";
                return std::nullopt;
            }
            return true;
        }
        if (std::memcmp(ba.data(), bb.data(), na) != 0) {
            return false;
        }
    }
}

bool build_layout(const fs::path &root, std::uint64_t frame_limit, bool dedup, LayoutResult &out,
                  std::string &err) {
    std::error_code ec;
    const auto root_st = fs::symlink_status(root, ec);
    if (ec || !fs::is_directory(root_st) || fs::is_symlink(root_st)) {
        err = "input root must be a regular directory: " + root.string();
        return false;
    }
    for (auto it = fs::recursive_directory_iterator(root, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto st = it->symlink_status(ec);
        if (ec) {
            err = "stat failed: " + ec.message();
            return false;
        }
        if (fs::is_symlink(st)) {
            err = "symlink rejected: " + it->path().string();
            return false;
        }
        if (fs::is_directory(st)) {
            continue;
        }
        if (!fs::is_regular_file(st)) {
            err = "non-regular file rejected: " + it->path().string();
            return false;
        }
        const auto sz = it->file_size(ec);
        if (ec) {
            err = "file_size failed: " + ec.message();
            return false;
        }
        const auto rel = it->path().lexically_relative(root).generic_u8string();
        FileEntry entry;
        entry.disk_path = it->path();
        entry.rel_path.assign(reinterpret_cast<const char *>(rel.data()), rel.size());
        entry.size = sz;
        out.input_bytes += sz;
        out.files.push_back(std::move(entry));
    }
    if (ec) {
        err = "directory traversal failed: " + ec.message();
        return false;
    }
    std::sort(out.files.begin(), out.files.end(),
              [](const FileEntry &a, const FileEntry &b) { return a.rel_path < b.rel_path; });

    if (dedup) {
        std::map<std::uint64_t, std::vector<std::size_t>> by_size;
        for (std::size_t i = 0; i < out.files.size(); ++i) {
            if (out.files[i].size > 0) {
                by_size[out.files[i].size].push_back(i);
            }
        }
        for (const auto &[sz, indices] : by_size) {
            if (indices.size() < 2) {
                continue;
            }
            std::map<std::uint64_t, std::vector<std::size_t>> by_hash;
            for (const auto idx : indices) {
                const auto h = fnv1a_file(out.files[idx].disk_path, err);
                if (!h) {
                    return false;
                }
                by_hash[*h].push_back(idx);
            }
            for (const auto &[h, group] : by_hash) {
                if (group.size() < 2) {
                    continue;
                }
                std::vector<std::size_t> canonical;
                canonical.push_back(group.front());
                for (std::size_t m = 1; m < group.size(); ++m) {
                    const auto idx = group[m];
                    bool matched = false;
                    for (const auto prev : canonical) {
                        const auto eq =
                            files_equal(out.files[prev].disk_path, out.files[idx].disk_path, err);
                        if (!eq) {
                            return false;
                        }
                        if (*eq) {
                            out.files[idx].is_alias = true;
                            out.alias_files += 1;
                            out.alias_bytes += sz;
                            matched = true;
                            break;
                        }
                    }
                    if (!matched) {
                        canonical.push_back(idx);
                    }
                }
            }
        }
    }

    // Exact framing rule of core/solid/layout.cpp (g1-r0, block_none).
    bool open = false;
    std::uint64_t budget = 0;
    for (std::size_t i = 0; i < out.files.size(); ++i) {
        const auto sz = out.files[i].size;
        if (sz > frame_limit) {
            open = false;
            if (out.files[i].is_alias) {
                continue;
            }
            for (std::uint64_t off = 0; off < sz; off += frame_limit) {
                const auto chunk = std::min(frame_limit, sz - off);
                FramePlan fp;
                fp.pieces.push_back({i, off, chunk});
                fp.raw = chunk;
                out.frames.push_back(std::move(fp));
            }
            continue;
        }
        if (!open || sz > frame_limit - budget) {
            out.frames.push_back(FramePlan{});
            open = true;
            budget = 0;
        }
        budget += sz;
        if (out.files[i].is_alias || sz == 0) {
            continue;
        }
        auto &fp = out.frames.back();
        fp.pieces.push_back({i, 0, sz});
        fp.raw += sz;
    }

    // Drop any trailing/empty frames with 0 stored raw bytes (e.g. only 0-byte or aliased files).
    out.frames.erase(std::remove_if(out.frames.begin(), out.frames.end(),
                                    [](const FramePlan &fp) { return fp.raw == 0; }),
                     out.frames.end());

    for (const auto &fp : out.frames) {
        out.raw_bytes += fp.raw;
        out.max_frame_raw = std::max(out.max_frame_raw, fp.raw);
    }
    return true;
}

bool load_frame_bytes(const LayoutResult &layout, const FramePlan &fp,
                      std::vector<std::uint8_t> &buf, std::string &err) {
    buf.resize(static_cast<std::size_t>(fp.raw));
    std::size_t cursor = 0;
    for (const auto &p : fp.pieces) {
        if (!read_file_slice(layout.files[p.file_index].disk_path, p.offset, p.size,
                             buf.data() + cursor, err)) {
            return false;
        }
        cursor += static_cast<std::size_t>(p.size);
    }
    return true;
}

bool ppmd7_encode_frame(const std::vector<std::uint8_t> &raw, unsigned order,
                        std::uint32_t mem_bytes, std::vector<std::uint8_t> &out, std::string &err) {
    Ppmd7Guard guard;
    if (!Ppmd7_Alloc(&guard.state, mem_bytes, &kAlloc)) {
        err = "Ppmd7_Alloc failed during encode";
        return false;
    }
    out.clear();
    out.reserve(std::max<std::size_t>(1024, raw.size() / 2));
    VecByteOut writer(out);
    guard.state.rc.enc.Stream = &writer.vt;
    Ppmd7z_Init_RangeEnc(&guard.state);
    Ppmd7_Init(&guard.state, order);
    if (!raw.empty()) {
        Ppmd7z_EncodeSymbols(&guard.state, raw.data(), raw.data() + raw.size());
    }
    Ppmd7z_Flush_RangeEnc(&guard.state);
    if (writer.oom) {
        err = "out of memory writing PPMd7 encoded bytes";
        return false;
    }
    return true;
}

bool ppmd7_decode_and_check(const std::vector<std::uint8_t> &stored,
                            const std::vector<std::uint8_t> &expected, unsigned order,
                            std::uint32_t mem_bytes, std::string &err) {
    Ppmd7Guard guard;
    if (!Ppmd7_Alloc(&guard.state, mem_bytes, &kAlloc)) {
        err = "Ppmd7_Alloc failed during decode";
        return false;
    }
    SliceByteIn reader(stored.data(), stored.size());
    guard.state.rc.dec.Stream = &reader.vt;
    if (!Ppmd7z_RangeDec_Init(&guard.state.rc.dec) || reader.extra) {
        err = "Ppmd7z_RangeDec_Init failed";
        return false;
    }
    Ppmd7_Init(&guard.state, order);
    std::vector<std::uint8_t> decoded(expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const int sym = Ppmd7z_DecodeSymbol(&guard.state);
        if (reader.extra || sym < 0) {
            err = "Ppmd7z_DecodeSymbol failed at byte " + std::to_string(i);
            return false;
        }
        decoded[i] = static_cast<std::uint8_t>(sym);
    }
    if (!Ppmd7z_RangeDec_IsFinishedOK(&guard.state.rc.dec)) {
        err = "Ppmd7z range decoder did not finish cleanly (Code != 0)";
        return false;
    }
    if (reader.pos != stored.size()) {
        err = "Ppmd7z trailing/unconsumed input bytes (" + std::to_string(reader.pos) + " vs " +
              std::to_string(stored.size()) + ")";
        return false;
    }
    if (!expected.empty() && std::memcmp(decoded.data(), expected.data(), expected.size()) != 0) {
        err = "PPMd7 decoded bytes differ from original input";
        return false;
    }
    return true;
}

template <class T> void write_le(std::ostream &os, T v) {
    std::array<char, sizeof(T)> bytes{};
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        bytes[i] = static_cast<char>((v >> (8 * i)) & 0xFF);
    }
    os.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

template <class T> bool read_le(std::istream &is, T &out) {
    std::array<char, sizeof(T)> bytes{};
    is.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!is || static_cast<std::size_t>(is.gcount()) != bytes.size()) {
        return false;
    }
    T v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        v |= static_cast<T>(static_cast<std::uint8_t>(bytes[i])) << (8 * i);
    }
    out = v;
    return true;
}

int cmd_encode(int argc, char **argv) {
    if (argc < 3) {
        std::cerr << "usage: seedarc_ppmd7_probe encode <dir> -o <bundle> --order <O> "
                     "--mem-mib <M> [--frame-mib 32] [--jobs auto|N] [--memory-budget B] "
                     "[--no-dedup]\n";
        return 2;
    }
    const fs::path root = fs::path(argv[2]);
    std::optional<fs::path> out_path;
    std::optional<unsigned> order;
    std::optional<std::uint64_t> mem_mib;
    std::uint64_t frame_mib = 32;
    std::optional<std::size_t> jobs_req;
    std::optional<std::uint64_t> mem_budget;
    bool dedup = true;

    for (int i = 3; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto need = [&](const char *name) -> const char * {
            if (i + 1 >= argc) {
                std::cerr << "missing value for " << name << '\n';
                return nullptr;
            }
            return argv[++i];
        };
        if (arg == "-o") {
            const char *v = need("-o");
            if (!v)
                return 2;
            out_path = fs::path(v);
        } else if (arg == "--order") {
            const char *v = need("--order");
            std::uint64_t n = 0;
            if (!v || !parse_u64(v, n) || n < PPMD7_MIN_ORDER || n > 32) {
                std::cerr << "invalid --order (must be 2..32)\n";
                return 2;
            }
            order = static_cast<unsigned>(n);
        } else if (arg == "--mem-mib") {
            const char *v = need("--mem-mib");
            std::uint64_t n = 0;
            if (!v || !parse_u64(v, n) || n < 1 || n > 1024) {
                std::cerr << "invalid --mem-mib (must be 1..1024)\n";
                return 2;
            }
            mem_mib = n;
        } else if (arg == "--frame-mib") {
            const char *v = need("--frame-mib");
            std::uint64_t n = 0;
            if (!v || !parse_u64(v, n) || n < 1 || n > 256) {
                std::cerr << "invalid --frame-mib (must be 1..256)\n";
                return 2;
            }
            frame_mib = n;
        } else if (arg == "--jobs") {
            const char *v = need("--jobs");
            if (!v)
                return 2;
            if (std::string_view(v) == "auto") {
                jobs_req = std::nullopt;
            } else {
                std::uint64_t n = 0;
                if (!parse_u64(v, n) || n < 1 || n > kMaxJobs) {
                    std::cerr << "invalid --jobs (auto or 1..16)\n";
                    return 2;
                }
                jobs_req = static_cast<std::size_t>(n);
            }
        } else if (arg == "--memory-budget") {
            const char *v = need("--memory-budget");
            std::uint64_t n = 0;
            if (!v || !parse_u64(v, n) || n == 0) {
                std::cerr << "invalid --memory-budget\n";
                return 2;
            }
            mem_budget = n;
        } else if (arg == "--no-dedup") {
            dedup = false;
        } else {
            std::cerr << "unknown argument: " << arg << '\n';
            return 2;
        }
    }

    if (!out_path || !order || !mem_mib) {
        std::cerr << "encode requires -o, --order, and --mem-mib\n";
        return 2;
    }

    const auto mem_bytes = static_cast<std::uint32_t>(*mem_mib * kMiB);
    LayoutResult layout;
    std::string err;
    if (!build_layout(root, frame_mib * kMiB, dedup, layout, err)) {
        std::cerr << "ppmd7_probe: " << err << '\n';
        return 1;
    }

    const auto job =
        decide_jobs(jobs_req, mem_budget, mem_bytes, layout.max_frame_raw, layout.frames.size());
    std::vector<std::vector<std::uint8_t>> encoded(layout.frames.size());
    std::atomic<std::size_t> next_frame{0};
    std::atomic<bool> failed{false};
    std::mutex err_mu;
    std::string first_err;

    auto worker = [&]() {
        std::vector<std::uint8_t> raw;
        while (!failed.load(std::memory_order_relaxed)) {
            const auto idx = next_frame.fetch_add(1);
            if (idx >= layout.frames.size()) {
                return;
            }
            std::string local_err;
            if (!load_frame_bytes(layout, layout.frames[idx], raw, local_err) ||
                !ppmd7_encode_frame(raw, *order, mem_bytes, encoded[idx], local_err)) {
                const std::scoped_lock lk(err_mu);
                if (!failed.exchange(true)) {
                    first_err = "frame " + std::to_string(idx) + ": " + local_err;
                }
                return;
            }
        }
    };

    if (job.workers <= 1 || layout.frames.size() <= 1) {
        worker();
    } else {
        std::vector<std::jthread> pool;
        pool.reserve(job.workers);
        for (std::size_t t = 0; t < job.workers; ++t) {
            pool.emplace_back(worker);
        }
    }

    if (failed.load()) {
        std::cerr << "ppmd7_probe: " << first_err << '\n';
        return 1;
    }

    std::ofstream os(*out_path, std::ios::binary | std::ios::trunc);
    if (!os) {
        std::cerr << "ppmd7_probe: cannot open output: " << out_path->string() << '\n';
        return 1;
    }
    os.write(kMagic.data(), static_cast<std::streamsize>(kMagic.size()));
    write_le<std::uint32_t>(os, *order);
    write_le<std::uint32_t>(os, mem_bytes);
    write_le<std::uint32_t>(os, static_cast<std::uint32_t>(frame_mib));
    write_le<std::uint32_t>(os, dedup ? 1U : 0U);
    write_le<std::uint64_t>(os, static_cast<std::uint64_t>(layout.frames.size()));

    std::uint64_t payload_bytes = 0;
    for (std::size_t i = 0; i < layout.frames.size(); ++i) {
        write_le<std::uint64_t>(os, layout.frames[i].raw);
        write_le<std::uint64_t>(os, static_cast<std::uint64_t>(encoded[i].size()));
        if (!encoded[i].empty()) {
            os.write(reinterpret_cast<const char *>(encoded[i].data()),
                     static_cast<std::streamsize>(encoded[i].size()));
        }
        payload_bytes += encoded[i].size();
    }
    os.flush();
    if (!os) {
        std::cerr << "ppmd7_probe: write error on " << out_path->string() << '\n';
        return 1;
    }

    std::cout << "{\"mode\":\"encode\",\"order\":" << *order << ",\"mem_mib\":" << *mem_mib
              << ",\"frame_mib\":" << frame_mib << ",\"dedup\":" << (dedup ? "true" : "false")
              << ",\"files\":" << layout.files.size() << ",\"input_bytes\":" << layout.input_bytes
              << ",\"alias_files\":" << layout.alias_files
              << ",\"alias_bytes\":" << layout.alias_bytes << ",\"frames\":" << layout.frames.size()
              << ",\"raw_bytes\":" << layout.raw_bytes << ",\"payload_bytes\":" << payload_bytes
              << ",\"workers\":" << job.workers
              << ",\"automatic\":" << (job.automatic ? "true" : "false") << ",\"limited_by\":\""
              << job.limited_by << "\",\"hardware_cores\":" << job.hardware_cores
              << ",\"budget_bytes\":" << job.budget_bytes
              << ",\"per_worker_bytes\":" << job.per_worker_bytes << "}\n";
    return std::cout ? 0 : 1;
}

int cmd_verify(int argc, char **argv) {
    if (argc < 4) {
        std::cerr << "usage: seedarc_ppmd7_probe verify <bundle> <dir> [--jobs auto|N] "
                     "[--memory-budget B]\n";
        return 2;
    }
    const fs::path bundle_path = fs::path(argv[2]);
    const fs::path root = fs::path(argv[3]);
    std::optional<std::size_t> jobs_req;
    std::optional<std::uint64_t> mem_budget;

    for (int i = 4; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto need = [&](const char *name) -> const char * {
            if (i + 1 >= argc) {
                std::cerr << "missing value for " << name << '\n';
                return nullptr;
            }
            return argv[++i];
        };
        if (arg == "--jobs") {
            const char *v = need("--jobs");
            if (!v)
                return 2;
            if (std::string_view(v) == "auto") {
                jobs_req = std::nullopt;
            } else {
                std::uint64_t n = 0;
                if (!parse_u64(v, n) || n < 1 || n > kMaxJobs) {
                    std::cerr << "invalid --jobs (auto or 1..16)\n";
                    return 2;
                }
                jobs_req = static_cast<std::size_t>(n);
            }
        } else if (arg == "--memory-budget") {
            const char *v = need("--memory-budget");
            std::uint64_t n = 0;
            if (!v || !parse_u64(v, n) || n == 0) {
                std::cerr << "invalid --memory-budget\n";
                return 2;
            }
            mem_budget = n;
        } else {
            std::cerr << "unknown argument: " << arg << '\n';
            return 2;
        }
    }

    std::ifstream is(bundle_path, std::ios::binary);
    if (!is) {
        std::cerr << "ppmd7_probe: cannot open bundle: " << bundle_path.string() << '\n';
        return 1;
    }
    std::array<char, 8> magic{};
    is.read(magic.data(), static_cast<std::streamsize>(magic.size()));
    if (!is || magic != kMagic) {
        std::cerr << "ppmd7_probe: bad bundle magic\n";
        return 1;
    }
    std::uint32_t order = 0, mem_bytes = 0, frame_mib = 0, flags = 0;
    std::uint64_t frame_count = 0;
    if (!read_le(is, order) || !read_le(is, mem_bytes) || !read_le(is, frame_mib) ||
        !read_le(is, flags) || !read_le(is, frame_count)) {
        std::cerr << "ppmd7_probe: truncated header\n";
        return 1;
    }
    if (order < PPMD7_MIN_ORDER || order > 32 || mem_bytes < PPMD7_MIN_MEM_SIZE || frame_mib == 0 ||
        frame_mib > 256) {
        std::cerr << "ppmd7_probe: invalid header fields\n";
        return 1;
    }
    const bool dedup = (flags & 1U) != 0;

    LayoutResult layout;
    std::string err;
    if (!build_layout(root, static_cast<std::uint64_t>(frame_mib) * kMiB, dedup, layout, err)) {
        std::cerr << "ppmd7_probe: " << err << '\n';
        return 1;
    }
    if (layout.frames.size() != frame_count) {
        std::cerr << "ppmd7_probe: frame count mismatch (" << frame_count << " vs "
                  << layout.frames.size() << ")\n";
        return 1;
    }

    struct StoredFrame {
        std::uint64_t raw_len = 0;
        std::vector<std::uint8_t> data;
    };
    std::vector<StoredFrame> stored(static_cast<std::size_t>(frame_count));
    std::uint64_t payload_bytes = 0;
    for (std::size_t i = 0; i < stored.size(); ++i) {
        std::uint64_t raw_len = 0, stored_len = 0;
        if (!read_le(is, raw_len) || !read_le(is, stored_len)) {
            std::cerr << "ppmd7_probe: truncated frame header " << i << '\n';
            return 1;
        }
        if (raw_len != layout.frames[i].raw) {
            std::cerr << "ppmd7_probe: raw length mismatch on frame " << i << '\n';
            return 1;
        }
        if (stored_len > (512ULL * kMiB)) {
            std::cerr << "ppmd7_probe: unreasonable stored frame length\n";
            return 1;
        }
        stored[i].raw_len = raw_len;
        stored[i].data.resize(static_cast<std::size_t>(stored_len));
        if (stored_len > 0) {
            is.read(reinterpret_cast<char *>(stored[i].data.data()),
                    static_cast<std::streamsize>(stored_len));
            if (!is || static_cast<std::uint64_t>(is.gcount()) != stored_len) {
                std::cerr << "ppmd7_probe: truncated frame data " << i << '\n';
                return 1;
            }
        }
        payload_bytes += stored_len;
    }
    if (is.peek() != std::char_traits<char>::eof()) {
        std::cerr << "ppmd7_probe: unexpected trailing bytes in bundle\n";
        return 1;
    }

    const auto job =
        decide_jobs(jobs_req, mem_budget, mem_bytes, layout.max_frame_raw, layout.frames.size());
    std::atomic<std::size_t> next_frame{0};
    std::atomic<bool> failed{false};
    std::mutex err_mu;
    std::string first_err;

    auto worker = [&]() {
        std::vector<std::uint8_t> expected;
        while (!failed.load(std::memory_order_relaxed)) {
            const auto idx = next_frame.fetch_add(1);
            if (idx >= layout.frames.size()) {
                return;
            }
            std::string local_err;
            if (!load_frame_bytes(layout, layout.frames[idx], expected, local_err) ||
                !ppmd7_decode_and_check(stored[idx].data, expected, order, mem_bytes, local_err)) {
                const std::scoped_lock lk(err_mu);
                if (!failed.exchange(true)) {
                    first_err = "frame " + std::to_string(idx) + ": " + local_err;
                }
                return;
            }
        }
    };

    if (job.workers <= 1 || layout.frames.size() <= 1) {
        worker();
    } else {
        std::vector<std::jthread> pool;
        pool.reserve(job.workers);
        for (std::size_t t = 0; t < job.workers; ++t) {
            pool.emplace_back(worker);
        }
    }

    if (failed.load()) {
        std::cerr << "ppmd7_probe: verify failed: " << first_err << '\n';
        return 1;
    }

    std::cout << "{\"mode\":\"verify\",\"order\":" << order << ",\"mem_mib\":" << (mem_bytes / kMiB)
              << ",\"frames\":" << layout.frames.size() << ",\"raw_bytes\":" << layout.raw_bytes
              << ",\"payload_bytes\":" << payload_bytes << ",\"workers\":" << job.workers
              << ",\"automatic\":" << (job.automatic ? "true" : "false") << ",\"limited_by\":\""
              << job.limited_by << "\",\"ok\":true}\n";
    return std::cout ? 0 : 1;
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::cerr << "usage: seedarc_ppmd7_probe <encode|verify> ...\n";
        return 2;
    }
    const std::string_view cmd = argv[1];
    if (cmd == "encode") {
        return cmd_encode(argc, argv);
    }
    if (cmd == "verify") {
        return cmd_verify(argc, argv);
    }
    std::cerr << "unknown command: " << cmd << '\n';
    return 2;
}
