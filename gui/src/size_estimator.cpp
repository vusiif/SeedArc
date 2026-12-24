// SPDX-License-Identifier: GPL-3.0-or-later
#include "size_estimator.hpp"

#include "item_fetcher.hpp"
#include "path_utils.hpp"
#include "seedarc/kind_probe.hpp"

#include <QMetaObject>
#include <QSet>
#include <QThreadPool>

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <numeric>
#include <set>
#include <span>
#include <string>
#include <system_error>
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

constexpr std::uint64_t kWindow = 1ULL << 20;
constexpr std::uint64_t kWindows = 16;
constexpr std::uint64_t kSample = kWindow * kWindows;
constexpr std::size_t kLeastCompared = 4096;
constexpr std::size_t kMostCompared = 4000; // files
constexpr std::size_t kMostFiles = 300'000; // more would take too long only to look

struct FoundFile {
    fs::path path;
    std::uint64_t size = 0;
};

// Compressed already, by the name (the list the numbers were measured with). What it misses,
// KindProbe finds in the files the sample is taken from.
bool isPackedName(const fs::path &path) {
    static const QSet<QString> packed = [] {
        const QString all = QStringLiteral(
            "jpg jpeg png gif webp heic heif avif jxl mp3 m4a aac ogg oga opus flac wma ape mp4 "
            "m4v mov mkv webm avi wmv flv ogv mpg mpeg ts zip 7z rar gz tgz bz2 xz txz zst lz4 br "
            "cab docx xlsx pptx docm xlsm pptm odt ods odp epub jar apk aar war whl nupkg vsix "
            "crx xpi woff woff2 sarc zipx msix appx");
        const QStringList names = all.split(QLatin1Char(' '));
        return QSet<QString>(names.begin(), names.end());
    }();
    return packed.contains(fromFsPath(path.extension()).mid(1).toLower());
}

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

// Leaves out files with the same content as another: an archive holds it once. Told by the size and
// three places in the file, which is close enough here; the largest ones first, and not for long.
bool dropCopies(std::vector<FoundFile> &files, const std::stop_token &stop) {
    std::vector<std::size_t> order(files.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, std::greater<>(), [&](std::size_t i) { return files[i].size; });
    const auto sizeAt = [&](std::size_t k) { return files[order[k]].size; };
    std::set<std::pair<std::uint64_t, std::string>> seen;
    std::vector<bool> copy(files.size());
    std::size_t looked = 0;
    for (std::size_t k = 0; k < order.size() && looked < kMostCompared; ++k) {
        if (stop.stop_requested()) {
            return false;
        }
        const std::uint64_t size = sizeAt(k);
        if (size < kLeastCompared) {
            break;
        }
        const bool alone =
            (k == 0 || sizeAt(k - 1) != size) && (k + 1 == order.size() || sizeAt(k + 1) != size);
        const fs::path &path = files[order[k]].path;
        if (alone || isElsewhere(path)) {
            continue;
        }
        ++looked;
        std::ifstream in(path, std::ios::binary);
        std::string places(3 * kLeastCompared, '\0');
        const auto bytes = std::as_writable_bytes(std::span(places));
        const std::uint64_t last = size - kLeastCompared;
        if (in && readAt(in, 0, bytes.first(kLeastCompared)) &&
            readAt(in, last / 2, bytes.subspan(kLeastCompared, kLeastCompared)) &&
            readAt(in, last, bytes.last(kLeastCompared))) {
            copy[order[k]] = !seen.emplace(size, std::move(places)).second;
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

// The pieces of the sample, each a file of its own below `directory`.
class SampleWriter {
  public:
    explicit SampleWriter(fs::path directory) : directory_(std::move(directory)) {}

    // [from, from + length) of `file`; false when it cannot be read or written.
    bool add(const FoundFile &file, std::uint64_t from, std::uint64_t length) {
        if (isElsewhere(file.path)) {
            return false;
        }
        std::ifstream in(file.path, std::ios::binary);
        if (!in) {
            return false;
        }
        if (isPacked(in, file.size)) {
            packed_ += length;
            return true;
        }
        std::vector<std::byte> piece(static_cast<std::size_t>(length));
        if (!readAt(in, from, piece)) {
            return false;
        }
        // The extension tells packing what to put side by side.
        QString name = QString::number(count_++).rightJustified(6, QLatin1Char('0'));
        const QString extension = fromFsPath(file.path.extension());
        if (extension.size() > 1 && extension.size() < 12 &&
            std::ranges::all_of(extension.sliced(1), [](QChar c) {
                return c.unicode() < 0x80 && c.isLetterOrNumber();
            })) {
            name += extension;
        }
        std::ofstream out(directory_ / toFsPath(name), std::ios::binary);
        out.write(reinterpret_cast<const char *>(piece.data()),
                  static_cast<std::streamsize>(piece.size()));
        out.close();
        if (!out) {
            return false;
        }
        plain_ += length;
        return true;
    }

    [[nodiscard]] std::uint64_t plain() const noexcept { return plain_; }
    [[nodiscard]] std::uint64_t packed() const noexcept { return packed_; }

  private:
    fs::path directory_;
    int count_ = 0;
    std::uint64_t plain_ = 0;
    std::uint64_t packed_ = 0;
};

// Evenly spaced windows over the files put end to end.
bool writeSample(const std::vector<FoundFile> &files, std::uint64_t total, SampleWriter &writer,
                 const std::stop_token &stop) {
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
            if (stop.stop_requested()) {
                return false;
            }
            const std::uint64_t from = std::max(begin, start) - start;
            const std::uint64_t to = std::min(end - start, files[j].size);
            (void)writer.add(files[j], from, to - from); // the others stand for it
        }
    }
    return true;
}

std::optional<std::uint64_t> packedSize(const fs::path &sample, const fs::path &archive,
                                        std::string_view level, const std::stop_token &stop) {
    const auto tier = findLevel(level);
    if (!tier) {
        return std::nullopt;
    }
    core::PackOptions options;
    options.recipe = tier->recipe;
    options.jobs = 1;
    const auto made = core::pack_tree(sample, archive, options, stop);
    return made ? std::optional(made->archive_bytes) : std::nullopt;
}

} // namespace

std::optional<SampleResult> sampleFiles(const QStringList &paths, const std::stop_token &stop) {
    auto files = findFiles(paths, stop);
    if (!files || files->empty() || !dropCopies(*files, stop)) {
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
    SampleWriter writer(sample);
    if (!writeSample(plain, result.plainBytes, writer, stop) ||
        writer.plain() + writer.packed() == 0) {
        return std::nullopt;
    }
    // The share of the sample that is compressed already is that of all of them.
    const auto stored = static_cast<std::uint64_t>(
        static_cast<double>(result.plainBytes) * static_cast<double>(writer.packed()) /
        static_cast<double>(writer.plain() + writer.packed()));
    result.packedBytes += stored;
    result.plainBytes -= stored;
    result.sampleBytes = writer.plain();
    if (result.sampleBytes == 0) {
        return result;
    }
    const auto zstd = packedSize(sample, directory / "1.sarc", "fastest", stop);
    const auto lzma2 =
        zstd ? packedSize(sample, directory / "2.sarc", "lzma2-5", stop) : std::nullopt;
    if (!lzma2) {
        return std::nullopt;
    }
    result.zstdBytes = *zstd;
    result.lzma2Bytes = *lzma2;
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
