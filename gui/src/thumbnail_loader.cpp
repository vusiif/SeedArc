// SPDX-License-Identifier: GPL-3.0-or-later
#include "thumbnail_loader.hpp"

#include "preview_pane.hpp"
#include "seedarc/foreign_archive.hpp"

#include <QMetaObject>

#include <algorithm>
#include <atomic>
#include <exception>
#include <set>
#include <stop_token>
#include <utility>

namespace seedarc::gui {

namespace {

// Of files that need nothing but themselves decoded.
constexpr std::uint64_t kSingleBatchBytes = std::uint64_t{16} << 20;
constexpr std::size_t kSingleBatchFiles = 32;
constexpr unsigned kReaders = 4;

std::uint64_t saturatingAdd(std::uint64_t a, std::uint64_t b) {
    return b > UINT64_MAX - a ? UINT64_MAX : a + b;
}

std::vector<ThumbnailGroup> groupByFrames(const std::vector<ThumbnailFile> &files,
                                          std::vector<int> order) {
    std::ranges::stable_sort(
        order, {}, [&files](int i) { return files[static_cast<std::size_t>(i)].firstFrame; });
    std::vector<ThumbnailGroup> groups;
    std::uint64_t end = 0; // the frame after the group's last
    std::set<std::pair<std::uint32_t, std::uint32_t>> counted;
    for (const int i : order) {
        const ThumbnailFile &file = files[static_cast<std::size_t>(i)];
        if (groups.empty() || file.firstFrame >= end) {
            groups.emplace_back();
            counted.clear();
        }
        ThumbnailGroup &group = groups.back();
        group.files.push_back(i);
        end = std::max(end, std::uint64_t{file.firstFrame} + std::max(file.frames, 1U));
        if (counted.emplace(file.firstFrame, file.frames).second) {
            group.cost = saturatingAdd(group.cost, file.decodeBytes);
        }
    }
    return groups;
}

std::vector<ThumbnailGroup> groupBySizes(const std::vector<ThumbnailFile> &files,
                                         const std::vector<int> &order) {
    std::vector<ThumbnailGroup> groups;
    bool solid = false;
    std::uint64_t before = 0;
    for (const int i : order) {
        const ThumbnailFile &file = files[static_cast<std::size_t>(i)];
        const std::uint64_t cost = std::max(file.decodeBytes, file.size);
        const bool alone = cost == file.size; // or the first of a block
        const bool joins =
            !groups.empty() &&
            (alone ? !solid && groups.back().files.size() < kSingleBatchFiles &&
                         saturatingAdd(groups.back().cost, cost) <= kSingleBatchBytes
                   : solid && cost >= before); // what comes before it in its block counts too
        if (!joins) {
            groups.emplace_back();
        }
        ThumbnailGroup &group = groups.back();
        group.files.push_back(i);
        group.cost = alone ? saturatingAdd(group.cost, cost) : cost;
        solid = !alone;
        before = cost;
    }
    return groups;
}

} // namespace

std::vector<ThumbnailGroup> groupThumbnails(const std::vector<ThumbnailFile> &files, bool foreign) {
    std::vector<int> order;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (files[i].size > 0) {
            order.push_back(static_cast<int>(i));
        }
    }
    std::ranges::sort(order, {},
                      [&files](int i) { return files[static_cast<std::size_t>(i)].place; });
    return foreign ? groupBySizes(files, order) : groupByFrames(files, std::move(order));
}

struct ThumbnailLoader::Batch {
    QStringList paths;
    int side = 0;
    std::uint64_t cost = 0;
    // Written by the worker before finish().
    bool locked = false;
};

ThumbnailLoader::ThumbnailLoader(std::function<TakeRequest()> source,
                                 std::function<QString()> newDirectory, QObject *parent)
    : QObject(parent), source_(std::move(source)), newDirectory_(std::move(newDirectory)),
      images_(static_cast<qsizetype>(kCacheBytes)) {}

ThumbnailLoader::~ThumbnailLoader() {
    stop();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void ThumbnailLoader::stop() {
    batch_.reset();
    if (running_) {
        worker_.request_stop();
    }
}

void ThumbnailLoader::forgetArchive() {
    stop();
    images_.clear();
    files_.clear();
    groups_.clear();
    groupOf_.clear();
    byPath_.clear();
    visible_.clear();
    spent_ = 0;
    anyway_ = locked_ = false;
    setHeldBack(0);
}

void ThumbnailLoader::setSide(int side) {
    if (side != side_) {
        side_ = side;
        stop();
        images_.clear();
        next();
    }
}

void ThumbnailLoader::setFolder(std::vector<ThumbnailFile> files, bool foreign) {
    if (files == files_ && foreign == foreign_) {
        return;
    }
    stop();
    files_ = std::move(files);
    foreign_ = foreign;
    groups_ = groupThumbnails(files_, foreign_);
    groupOf_.assign(files_.size(), -1);
    for (std::size_t g = 0; g < groups_.size(); ++g) {
        for (const int i : groups_[g].files) {
            groupOf_[static_cast<std::size_t>(i)] = static_cast<int>(g);
        }
    }
    byPath_.clear();
    for (std::size_t i = 0; i < files_.size(); ++i) {
        byPath_.insert(files_[i].path, static_cast<int>(i));
    }
    visible_.clear();
    spent_ = 0;
    anyway_ = false;
    setHeldBack(0);
}

void ThumbnailLoader::setVisible(const QStringList &paths) {
    visible_.clear();
    for (const QString &path : paths) {
        if (const auto found = byPath_.constFind(path); found != byPath_.constEnd()) {
            visible_.push_back(*found);
        }
    }
    next();
}

void ThumbnailLoader::pause() { stop(); }

void ThumbnailLoader::resume() {
    locked_ = false;
    next();
}

void ThumbnailLoader::loadAnyway() {
    anyway_ = true;
    next();
}

const QImage *ThumbnailLoader::image(const QString &path) const {
    const QImage *image = images_.object(path);
    return image == nullptr || image->isNull() ? nullptr : image;
}

void ThumbnailLoader::setHeldBack(std::uint64_t bytes) {
    if (std::exchange(heldBack_, bytes) != bytes) {
        emit heldBackChanged();
    }
}

void ThumbnailLoader::next() {
    if (running_ || locked_) {
        return; // finish() comes back here
    }
    std::set<int> held;
    std::uint64_t bytes = 0;
    int chosen = -1;
    for (const int i : visible_) {
        const int g = groupOf_[static_cast<std::size_t>(i)];
        if (g < 0 || held.contains(g) ||
            images_.contains(files_[static_cast<std::size_t>(i)].path)) {
            continue;
        }
        const std::uint64_t cost = groups_[static_cast<std::size_t>(g)].cost;
        if (anyway_ || saturatingAdd(spent_, cost) <= budget_) {
            chosen = chosen < 0 ? g : chosen;
        } else {
            held.insert(g);
            bytes = saturatingAdd(bytes, cost);
        }
    }
    setHeldBack(bytes);
    if (chosen >= 0) {
        start(chosen);
    }
}

void ThumbnailLoader::start(int group) {
    TakeRequest request = source_();
    if (request.archive.isEmpty()) {
        return;
    }
    const QString directory = newDirectory_();
    if (directory.isEmpty()) {
        wipePassword(request.password);
        return;
    }
    auto batch = std::make_shared<Batch>();
    batch->side = side_;
    batch->cost = groups_[static_cast<std::size_t>(group)].cost;
    // What is seen first, then the others: the frame is decoded anyway. No more than stay in
    // memory together, or the first would be gone when the last one comes.
    const auto most = std::max<std::size_t>(
        1, kCacheBytes / (static_cast<std::size_t>(side_) * static_cast<std::size_t>(side_) * 4));
    std::set<QString> added; // an archive may have the same name twice
    const auto add = [&](int i) {
        const ThumbnailFile &file = files_[static_cast<std::size_t>(i)];
        if (groupOf_[static_cast<std::size_t>(i)] == group && added.size() < most &&
            !images_.contains(file.path) && added.insert(file.path).second) {
            batch->paths += file.path;
        }
    };
    std::ranges::for_each(visible_, add);
    std::ranges::for_each(groups_[static_cast<std::size_t>(group)].files, add);
    request.paths = batch->paths;
    spent_ = saturatingAdd(spent_, batch->cost);
    batch_ = batch;
    running_ = true;
    if (worker_.joinable()) {
        worker_.join(); // it has reported already
    }
    emit started(batch->paths);
    worker_ = std::jthread([this, batch, directory,
                            request = std::move(request)](const std::stop_token &token) mutable {
        const auto report = [this, &batch](const QString &path, const QImage &image) {
            QMetaObject::invokeMethod(
                this, [this, batch, path, image]() { take(batch, path, image); },
                Qt::QueuedConnection);
        };
        try {
            std::stop_source stop;
            const std::stop_callback forward(token, [&stop]() { stop.request_stop(); });
            const Taken taken =
                takeOut(request, directory, stop, [](std::uint64_t, std::uint64_t) {});
            wipePassword(request.password);
            using namespace seedarc::experimental;
            batch->locked = taken.problem == QLatin1StringView(foreign_password_needed) ||
                            taken.problem == QLatin1StringView(foreign_wrong_password);
            if (taken.problem.isEmpty()) {
                std::atomic<qsizetype> at = 0;
                const auto read = [&]() {
                    for (qsizetype i = at++; i < batch->paths.size() && !token.stop_requested();
                         i = at++) {
                        const QString &path = batch->paths[i];
                        QImage image;
                        try {
                            image = loadThumbnail(directory + QLatin1Char('/') + path, batch->side);
                        } catch (const std::exception &) {
                            image = {}; // out of memory: an icon will do
                        }
                        report(path, image);
                    }
                };
                std::vector<std::jthread> readers;
                const auto count = std::min<std::size_t>(
                    std::min(kReaders, std::max(1U, std::thread::hardware_concurrency())),
                    static_cast<std::size_t>(batch->paths.size()));
                for (std::size_t i = 1; i < count; ++i) {
                    readers.emplace_back(read);
                }
                read();
            }
        } catch (const std::exception &) {
            wipePassword(request.password); // finish() leaves the icons
        }
        (void)removeTree(directory);
        QMetaObject::invokeMethod(this, [this, batch]() { finish(batch); }, Qt::QueuedConnection);
    });
}

void ThumbnailLoader::take(const std::shared_ptr<Batch> &batch, const QString &path,
                           const QImage &image) {
    if (batch != batch_) {
        return; // stopped: may be of another archive or size
    }
    images_.insert(path, new QImage(image), std::max<qsizetype>(image.sizeInBytes(), 1));
    if (!image.isNull()) {
        emit loaded(path);
    }
}

void ThumbnailLoader::finish(const std::shared_ptr<Batch> &batch) {
    running_ = false;
    if (batch == batch_) {
        batch_.reset();
        locked_ = batch->locked;
        if (!locked_) {
            for (const QString &path : std::as_const(batch->paths)) {
                if (!images_.contains(path)) {
                    images_.insert(path, new QImage, 1); // it failed, and would again
                }
            }
        }
    }
    next();
}

} // namespace seedarc::gui
