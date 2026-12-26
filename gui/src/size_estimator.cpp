// SPDX-License-Identifier: GPL-3.0-or-later
#include "size_estimator.hpp"

#include "item_fetcher.hpp"
#include "path_utils.hpp"
#include "seedarc/kind_probe.hpp"

#include <QMetaObject>
#include <QThreadPool>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <numeric>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace seedarc::gui {

namespace {

namespace fs = std::filesystem;
namespace core = seedarc::experimental;

constexpr unsigned kReaders = 8; // threads: most of the time goes into opening files
constexpr std::uint64_t kWindow = 1ULL << 20;
constexpr std::uint64_t kWindows = 16;
constexpr std::uint64_t kSample = kWindow * kWindows;
constexpr std::size_t kLeastCompared = 4096;
constexpr std::uint64_t kLeastShare = 20;     // once less than 1/20 of all may be copies, enough
constexpr std::size_t kMostCompared = 4000;   // files
constexpr std::size_t kMostPackedWhole = 500; // files, or opening them takes too long
constexpr std::size_t kMostFiles = 300'000;   // more would take too long only to look

struct FoundFile {
    fs::path path;
    std::uint64_t size = 0;
};

// Reading it would fetch it from the network first (OneDrive and the like).
bool isElsewhere([[maybe_unused]] const fs::path &path) {
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes == INVALID_FILE_ATTRIBUTES ||
           (attributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN |
                          FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) != 0;
#else
    return false;
#endif
}

// Every file below `paths`, links left out; nullopt when stopped or there are too many.
std::optional<std::vector<FoundFile>> findFiles(const QStringList &paths,
                                                const std::stop_token &stop) {
    std::vector<FoundFile> found;
    const auto take = [&found](const fs::directory_entry &entry) {
        std::error_code ec;
        const fs::file_status status = entry.symlink_status(ec);
        if (!ec && status.type() == fs::file_type::regular) {
            if (const std::uint64_t size = entry.file_size(ec); !ec && size > 0) {
                found.push_back({entry.path(), size});
            }
        }
    };
    for (const QString &path : paths) {
        std::error_code ec;
        const fs::directory_entry top(extendedPath(toFsPath(path)), ec);
        if (ec) {
            return std::nullopt;
        }
        if (top.symlink_status(ec).type() != fs::file_type::directory) {
            take(top);
            continue;
        }
        fs::recursive_directory_iterator it(top.path(),
                                            fs::directory_options::skip_permission_denied, ec);
        for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (stop.stop_requested() || found.size() > kMostFiles) {
                return std::nullopt;
            }
            take(*it);
        }
        if (ec) {
            return std::nullopt;
        }
    }
    std::ranges::sort(found, {}, &FoundFile::path); // the same files, the same sample
    return found;
}

bool readAt(std::ifstream &in, std::uint64_t offset, std::span<std::byte> out) {
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset));
    in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(out.size()));
    return in.gcount() == static_cast<std::streamsize>(out.size());
}

// Calls work(0) ... work(count - 1) in several threads, in no order. False when stopped or when one
// failed; then not all were called.
bool inParallel(std::size_t count, const std::stop_token &stop,
                const std::function<void(std::size_t)> &work) {
    std::atomic<std::size_t> next = 0;
    std::atomic<bool> good = true;
    const auto run = [&]() {
        try {
            for (std::size_t i = next++; i < count && good; i = next++) {
                if (stop.stop_requested()) {
                    good = false;
                    return;
                }
                work(i);
            }
        } catch (const std::exception &) { // must not leave a thread
            good = false;
        }
    };
    {
        std::vector<std::jthread> helpers;
        const std::size_t most = std::min<std::size_t>(kReaders, count);
        for (std::size_t i = 1; i < most; ++i) {
            helpers.emplace_back(run);
        }
        run();
    }
    return good;
}

// Leaves out files with the same content as another: an archive holds it once. Told by the size and
// three places in the file, which is close enough here; the largest ones first, and
// not for long.
bool dropCopies(std::vector<FoundFile> &files, const std::stop_token &stop) {
    std::vector<std::size_t> order(files.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, std::greater<>(), [&](std::size_t i) { return files[i].size; });
    const auto sizeAt = [&](std::size_t k) { return files[order[k]].size; };
    std::vector<std::size_t> compared; // largest first
    for (std::size_t k = 0;
         k < order.size() && compared.size() < kMostCompared && sizeAt(k) >= kLeastCompared; ++k) {
        const std::uint64_t size = sizeAt(k);
        const bool alone =
            (k == 0 || sizeAt(k - 1) != size) && (k + 1 == order.size() || sizeAt(k + 1) != size);
        if (!alone) {
            compared.push_back(order[k]);
        }
    }
    // Opening a file for the first time is slow, and many small ones hardly change the size.
    const auto sizeOf = [&files](std::uint64_t sum, std::size_t i) { return sum + files[i].size; };
    const std::uint64_t enough =
        std::accumulate(order.begin(), order.end(), std::uint64_t{0}, sizeOf) / kLeastShare;
    std::uint64_t left =
        std::accumulate(compared.begin(), compared.end(), std::uint64_t{0}, sizeOf);
    std::size_t worth = 0;
    while (worth < compared.size() && left > enough) {
        left -= files[compared[worth++]].size;
    }
    compared.resize(worth);
    std::vector<std::string> places(compared.size()); // empty: not to be told
    const bool all = inParallel(compared.size(), stop, [&](std::size_t k) {
        const FoundFile &file = files[compared[k]];
        if (isElsewhere(file.path)) {
            return;
        }
        std::ifstream in(file.path, std::ios::binary);
        std::string read(3 * kLeastCompared, '\0');
        const auto bytes = std::as_writable_bytes(std::span(read));
        const std::uint64_t last = file.size - kLeastCompared;
        if (in && readAt(in, 0, bytes.first(kLeastCompared)) &&
            readAt(in, last / 2, bytes.subspan(kLeastCompared, kLeastCompared)) &&
            readAt(in, last, bytes.last(kLeastCompared))) {
            places[k] = std::move(read);
        }
    });
    if (!all) {
        return false;
    }
    std::set<std::pair<std::uint64_t, std::string>> seen;
    std::vector<bool> copy(files.size());
    for (std::size_t k = 0; k < compared.size(); ++k) {
        if (!places[k].empty()) {
            copy[compared[k]] = !seen.emplace(files[compared[k]].size, std::move(places[k])).second;
        }
    }
    std::size_t i = 0;
    std::erase_if(files, [&](const FoundFile &) { return copy[i++]; });
    return true;
}

// As packing decides which files to store (ADR-0022).
bool isPacked(std::ifstream &in, std::uint64_t size) {
    const auto &rules = core::kind::builtin_ruleset();
    if (!rules) {
        return false;
    }
    const core::kind::Budget &budget = rules->budget();
    std::vector<std::byte> head(static_cast<std::size_t>(std::min(size, budget.head)));
    std::vector<std::byte> tail(static_cast<std::size_t>(std::min(size, budget.tail)));
    if (!readAt(in, 0, head) || !readAt(in, size - tail.size(), tail)) {
        return false;
    }
    const auto result =
        rules->probe({head, tail, size, [&in](std::uint64_t offset, std::span<std::byte> out) {
                          return readAt(in, offset, out);
                      }});
    return result && result->payload == core::kind::Payload::compressed && !result->limited;
}

// [from, from + length) of a file.
struct Piece {
    const FoundFile *file = nullptr;
    std::uint64_t from = 0;
    std::uint64_t length = 0;
    // Once read:
    bool good = false;
    bool packed = false; // compressed already; then without its bytes
    std::vector<std::byte> bytes;
};

void read(Piece &piece) {
    if (isElsewhere(piece.file->path)) {
        return;
    }
    std::ifstream in(piece.file->path, std::ios::binary);
    if (!in) {
        return;
    }
    piece.packed = isPacked(in, piece.file->size);
    if (!piece.packed) {
        piece.bytes.resize(static_cast<std::size_t>(piece.length));
    }
    piece.good = piece.packed || readAt(in, piece.from, piece.bytes);
}

// Evenly spaced windows over the files put end to end.
std::vector<Piece> choosePieces(const std::vector<FoundFile> &files, std::uint64_t total) {
    std::vector<Piece> pieces;
    const bool whole = total <= kSample;
    std::size_t next = 0;
    std::uint64_t at = 0; // where files[next] begins
    for (std::uint64_t i = 0; i < (whole ? 1 : kWindows); ++i) {
        const std::uint64_t step = total / kWindows;
        const std::uint64_t begin = whole ? 0 : i * step + (step - kWindow) / 2;
        const std::uint64_t end = whole ? total : begin + kWindow;
        while (at + files[next].size <= begin) {
            at += files[next++].size;
        }
        std::uint64_t start = at;
        for (std::size_t j = next; j < files.size() && start < end; start += files[j++].size) {
            const std::uint64_t from = std::max(begin, start) - start;
            const std::uint64_t to = std::min(end - start, files[j].size);
            pieces.push_back({.file = &files[j], .from = from, .length = to - from});
        }
    }
    return pieces;
}

// Packing puts files of one extension side by side, so one file for each will do: writing every
// piece on its own, and deleting it again, took longer than packing them all.
bool writePieces(const std::vector<Piece> &pieces, const fs::path &directory) {
    std::map<QString, std::ofstream> outs;
    for (const Piece &piece : pieces) {
        if (!piece.good || piece.packed) {
            continue;
        }
        QString extension = fromFsPath(piece.file->path.extension()).toLower();
        if (extension.size() < 2 || extension.size() > 11 ||
            !std::ranges::all_of(extension.sliced(1), [](QChar c) {
                return c.unicode() < 0x80 && c.isLetterOrNumber();
            })) {
            extension.clear();
        }
        auto it = outs.find(extension);
        if (it == outs.end()) {
            const QString name = QString::number(outs.size()) + extension;
            it =
                outs.emplace(extension, std::ofstream(directory / toFsPath(name), std::ios::binary))
                    .first;
        }
        it->second.write(reinterpret_cast<const char *>(piece.bytes.data()),
                         static_cast<std::streamsize>(piece.bytes.size()));
    }
    return std::ranges::all_of(outs, [](auto &out) {
        out.second.close();
        return static_cast<bool>(out.second);
    });
}

std::optional<std::uint64_t> packedSize(std::span<const fs::path> inputs, const fs::path &archive,
                                        std::string_view level, const std::stop_token &stop) {
    const auto tier = findLevel(level);
    if (!tier) {
        return std::nullopt;
    }
    core::PackOptions options;
    options.recipe = tier->recipe;
    options.jobs = 1;
    const auto made = core::pack_tree(inputs, archive, options, stop);
    return made ? std::optional(made->archive_bytes) : std::nullopt;
}

// Few and small files, as they are; nullopt when one cannot be read or it is stopped.
std::optional<SampleResult> packWhole(const QStringList &paths, const std::stop_token &stop) {
    std::vector<fs::path> inputs;
    for (const QString &path : paths) {
        inputs.push_back(toFsPath(path));
    }
    ItemFetcher temporary;
    const QString place = temporary.newDirectory();
    if (place.isEmpty()) {
        return std::nullopt;
    }
    std::error_code ec;
    if (!fs::create_directories(toFsPath(place), ec) || ec) {
        return std::nullopt;
    }
    SampleResult result;
    auto &sizes = result.whole.emplace();
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        const fs::path archive = toFsPath(place) / (std::to_string(i) + ".sarc");
        const auto bytes = packedSize(inputs, archive, axisPoints()[i].name, stop);
        if (!bytes) {
            return std::nullopt;
        }
        sizes[i] = *bytes;
    }
    return result;
}

} // namespace

std::optional<SampleResult> sampleFiles(const QStringList &paths, const std::stop_token &stop) {
    auto files = findFiles(paths, stop);
    if (!files || files->empty()) {
        return std::nullopt;
    }
    std::uint64_t all = 0;
    for (const FoundFile &file : *files) {
        all += file.size;
    }
    if (all <= kPackedWhole && files->size() <= kMostPackedWhole &&
        std::ranges::none_of(*files, isElsewhere, &FoundFile::path)) {
        if (auto whole = packWhole(paths, stop); whole || stop.stop_requested()) {
            return whole;
        }
    }
    if (!dropCopies(*files, stop)) {
        return std::nullopt;
    }
    SampleResult result;
    std::vector<FoundFile> plain;
    for (FoundFile &file : *files) {
        if (isPackedName(file.path)) {
            result.packedBytes += file.size;
        } else {
            result.plainBytes += file.size;
            plain.push_back(std::move(file));
        }
    }
    if (plain.empty()) {
        return result;
    }

    ItemFetcher temporary; // only for its directory, which another start cleans up after a crash
    const QString place = temporary.newDirectory();
    if (place.isEmpty()) {
        return std::nullopt;
    }
    const fs::path directory = toFsPath(place);
    const fs::path sample = directory / "sample";
    std::error_code ec;
    if (!fs::create_directories(sample, ec) || ec) {
        return std::nullopt;
    }
    std::vector<Piece> pieces = choosePieces(plain, result.plainBytes);
    if (!inParallel(pieces.size(), stop, [&](std::size_t i) { read(pieces[i]); })) {
        return std::nullopt;
    }
    std::uint64_t stored = 0;
    for (const Piece &piece : pieces) {
        if (piece.good) { // the others stand for those that are not
            (piece.packed ? stored : result.sampleBytes) += piece.length;
        }
    }
    if (stored + result.sampleBytes == 0) {
        return std::nullopt;
    }
    // The share of the sample that is compressed already is that of all of them.
    stored = static_cast<std::uint64_t>(static_cast<double>(result.plainBytes) *
                                        static_cast<double>(stored) /
                                        static_cast<double>(stored + result.sampleBytes));
    result.packedBytes += stored;
    result.plainBytes -= stored;
    if (result.sampleBytes == 0) {
        return result;
    }
    if (!writePieces(pieces, sample)) {
        return std::nullopt;
    }
    const auto packed = packedSize({&sample, 1}, directory / "1.sarc", "fastest", stop);
    if (!packed) {
        return std::nullopt;
    }
    result.packedSampleBytes = *packed;
    return result;
}

struct SizeEstimator::Job {
    std::stop_source stop;
    std::mutex mutex;
    SizeEstimator *owner = nullptr; // null once nobody waits
};

SizeEstimator::SizeEstimator(QObject *parent) : QObject(parent) {}

SizeEstimator::~SizeEstimator() { cancel(); }

void SizeEstimator::cancel() {
    if (!job_) {
        return;
    }
    job_->stop.request_stop();
    {
        const std::lock_guard lock(job_->mutex);
        job_->owner = nullptr;
    }
    job_.reset();
}

void SizeEstimator::start(const QStringList &paths) {
    cancel();
    job_ = std::make_shared<Job>();
    job_->owner = this;
    // The application waits for the pool when it ends.
    QThreadPool::globalInstance()->start([job = job_, paths]() {
        std::optional<SizeEstimate> estimate;
        try {
            if (const auto sample = sampleFiles(paths, job->stop.get_token())) {
                estimate = sizeEstimate(*sample);
            }
        } catch (const std::exception &) { // an estimate is not worth an error
            estimate.reset();
        }
        const std::lock_guard lock(job->mutex);
        if (job->owner != nullptr) {
            QMetaObject::invokeMethod(
                job->owner,
                [owner = job->owner, job, estimate]() {
                    if (owner->job_ == job) {
                        owner->job_.reset();
                        emit owner->finished(estimate);
                    }
                },
                Qt::QueuedConnection);
        }
    });
}

} // namespace seedarc::gui
