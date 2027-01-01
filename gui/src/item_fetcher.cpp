// SPDX-License-Identifier: GPL-3.0-or-later
#include "item_fetcher.hpp"

#include "path_utils.hpp"
#include "take_out.hpp"

#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

namespace seedarc::gui {

namespace {

namespace fs = std::filesystem;

constexpr auto kProgressInterval = std::chrono::milliseconds(50);

struct TakenFile {
    QString file;
    std::uint64_t bytes = 0;
    QString problem;
    QString details;
};

TakenFile takeOne(const QString &archive, const FetchRequest &request, const QString &directory,
                  std::stop_source &stop,
                  const std::function<void(std::uint64_t, std::uint64_t)> &progress) {
    TakeRequest all{archive,         {request.item},   request.runtime,
                    request.foreign, request.password, request.nameEncoding};
    const Taken got = takeOut(all, directory, stop, progress);
    wipePassword(all.password);
    TakenFile taken{directory + QLatin1Char('/') + request.item, got.bytes, got.problem,
                    got.details};
    if (!taken.problem.isEmpty()) {
        return taken;
    }
    const fs::path file = toFsPath(taken.file);
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || ec) {
        taken.problem = QStringLiteral("没有找到取出的文件。");
        return taken;
    }
    if (!request.foreign && !passOnMark(toFsPath(archive), file)) {
        taken.problem = QStringLiteral("压缩包来自网络，但没能给取出的文件加上同样的标记。");
        return taken;
    }
    // Changes would not find their way back into the archive.
    fs::permissions(file, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove, ec);
    return taken;
}

// Directories of processes that have ended; those of running ones are locked.
void removeLeftDirectories(const QString &root) {
    static const QRegularExpression own(QStringLiteral("^open-[0-9a-f]{16}$"));
    const QDir dir(root);
    for (const QString &name :
         dir.entryList({QStringLiteral("open-*")}, QDir::Dirs | QDir::Hidden | QDir::System)) {
        std::error_code ec;
        const QString path = dir.filePath(name);
        if (!own.match(name).hasMatch() ||
            fs::symlink_status(toFsPath(path), ec).type() != fs::file_type::directory) {
            continue;
        }
        QLockFile lock(path + QStringLiteral(".lock"));
        lock.setStaleLockTime(0); // only the end of its process frees it
        if (!lock.tryLock(0)) {
            continue;
        }
        // One by one: a file still open in some program keeps only its own directory.
        const QDir left(path);
        for (const QString &child : left.entryList(QDir::AllEntries | QDir::NoDotAndDotDot |
                                                   QDir::Hidden | QDir::System)) {
            (void)removeTree(left.filePath(child));
        }
        fs::remove(toFsPath(path), ec); // stays while something is in it
    }
}

} // namespace

QString ItemFetcher::defaultRoot() {
    const QString custom = qEnvironmentVariable("SEEDARC_GUI_TEMP_ROOT").trimmed();
    if (!custom.isEmpty()) {
        return custom;
    }
    return QDir(QDir::tempPath()).filePath(QStringLiteral("SeedArc"));
}

ItemFetcher::ItemFetcher(QObject *parent, const QString &root, std::uint64_t cacheLimit)
    : QObject(parent), root_(root), cacheLimit_(cacheLimit) {
    removeLeftDirectories(root_);
}

ItemFetcher::~ItemFetcher() {
    cancel();
    if (worker_.joinable()) {
        worker_.join();
    }
    dropCache();
    if (!directory_.isEmpty()) {
        // What a cancelled worker finished last is in no list.
        const QDir dir(directory_);
        for (const QString &child : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString path = dir.filePath(child);
            if (std::ranges::none_of(cache_, [&](const Entry &e) { return e.directory == path; })) {
                (void)removeTree(path);
            }
        }
        std::error_code ec;
        fs::remove(toFsPath(directory_), ec); // stays while it holds a file of another program
    }
}

bool ItemFetcher::openDirectory() {
    if (!directory_.isEmpty()) {
        return true;
    }
    const QString path = QDir(root_).filePath(QStringLiteral("open-%1").arg(
        QRandomGenerator::system()->generate64(), 16, 16, QLatin1Char('0')));
    if (!QDir().mkpath(root_)) {
        return false;
    }
    // Locked before it exists, so that no other process takes it for a left one.
    auto lock = std::make_unique<QLockFile>(path + QStringLiteral(".lock"));
    lock->setStaleLockTime(0);
    std::error_code ec;
    if (!lock->tryLock(0) || !fs::create_directory(toFsPath(path), ec) || ec) {
        return false;
    }
    lock_ = std::move(lock);
    directory_ = path;
    return true;
}

void ItemFetcher::setArchive(const QString &path) {
    cancel();
    dropCache();
    archive_ = path;
    ++archiveNumber_;
}

void ItemFetcher::cancel() {
    wantedId_ = 0;
    if (next_) {
        wipePassword(next_->password);
        next_.reset();
    }
    if (running_) {
        worker_.request_stop();
    }
}

QString ItemFetcher::release(const QString &localPath) {
    const auto entry = std::ranges::find(cache_, localPath, &Entry::file);
    if (entry == cache_.end() || entry->keep) {
        return {};
    }
    const QString directory = entry->directory;
    cache_.erase(entry);
    return directory;
}

QString ItemFetcher::newDirectory() {
    return openDirectory() ? directory_ + QLatin1Char('/') + QString::number(++nextDirectory_)
                           : QString();
}

quint64 ItemFetcher::fetch(FetchRequest request) {
    if (archive_.isEmpty() || request.item.isEmpty()) {
        wipePassword(request.password);
        return 0;
    }
    cancel();
    wantedId_ = ++lastId_;
    if (running_) {
        next_ = std::move(request);
    } else {
        start(wantedId_, std::move(request));
    }
    return wantedId_;
}

void ItemFetcher::start(quint64 id, FetchRequest request) {
    auto outcome = std::make_shared<Outcome>();
    if (!openDirectory()) {
        wipePassword(request.password);
        outcome->problem = QStringLiteral("建不了临时文件夹：") + QDir::toNativeSeparators(root_);
        running_ = true;
        runningArchive_ = archiveNumber_;
        QMetaObject::invokeMethod(
            this, [this, id, outcome]() { finish(id, outcome); }, Qt::QueuedConnection);
        return;
    }
    const auto known = std::ranges::find(cache_, request.item, &Entry::item);
    if (known != cache_.end()) {
        std::error_code ec;
        if (fs::is_regular_file(toFsPath(known->file), ec)) {
            outcome->entry = *known;
        } else {
            (void)removeTree(known->directory);
        }
        cache_.erase(known); // back with the result, as the latest
    }
    running_ = true;
    runningArchive_ = archiveNumber_;
    const QString directory = directory_ + QLatin1Char('/') + QString::number(++nextDirectory_);
    if (worker_.joinable()) {
        worker_.join(); // it has reported already
    }
    worker_ = std::jthread([this, id, outcome, directory, archive = archive_,
                            request = std::move(request)](const std::stop_token &token) mutable {
        struct PasswordGuard {
            std::optional<QString> &password;
            ~PasswordGuard() { wipePassword(password); }
        } passwordGuard{request.password};
        try {
            if (!outcome->entry) {
                std::stop_source stop;
                const std::stop_callback forward(token, [&stop]() { stop.request_stop(); });
                auto last = std::chrono::steady_clock::time_point{};
                const auto progress = [&](std::uint64_t done, std::uint64_t total) {
                    const auto now = std::chrono::steady_clock::now();
                    if (now - last >= kProgressInterval) {
                        last = now;
                        QMetaObject::invokeMethod(
                            this,
                            [this, id, done, total]() {
                                if (id == wantedId_) {
                                    emit progressChanged(id, done, total);
                                }
                            },
                            Qt::QueuedConnection);
                    }
                };
                TakenFile taken = takeOne(archive, request, directory, stop, progress);
                wipePassword(request.password);
                if (taken.problem.isEmpty()) {
                    outcome->entry =
                        Entry{request.item, directory, std::move(taken.file), taken.bytes, false};
                } else {
                    outcome->problem = std::move(taken.problem);
                    outcome->details = std::move(taken.details);
                    (void)removeTree(directory);
                }
            }
            if (outcome->entry) {
                outcome->entry->keep = outcome->entry->keep || request.keep;
                if (request.prepare && !token.stop_requested()) {
                    outcome->prepared = request.prepare(outcome->entry->file);
                }
            }
        } catch (const std::exception &e) {
            outcome->problem = QStringLiteral("取出文件时发生未知错误。");
            outcome->details = QString::fromUtf8(e.what());
        } catch (...) {
            outcome->problem = QStringLiteral("取出文件时发生未知错误。");
        }
        QMetaObject::invokeMethod(
            this, [this, id, outcome]() { finish(id, outcome); }, Qt::QueuedConnection);
    });
}

void ItemFetcher::finish(quint64 id, const std::shared_ptr<Outcome> &outcome) {
    running_ = false;
    const bool wanted = id == wantedId_;
    if (outcome->entry) {
        if (runningArchive_ == archiveNumber_) {
            // Also when cancelled: the next look at it costs nothing. Nobody was given it then.
            cache_ += *outcome->entry;
            trimCache();
        } else if (outcome->entry->keep) {
            outcome->entry->item.clear();
            cache_ += *outcome->entry; // may have been handed out before
        } else {
            (void)removeTree(outcome->entry->directory);
        }
    }
    if (next_) {
        start(wantedId_, *std::exchange(next_, std::nullopt));
        return;
    }
    if (!wanted) {
        return;
    }
    wantedId_ = 0;
    if (outcome->problem.isEmpty() && outcome->entry) {
        emit fetched(id, outcome->entry->file, outcome->prepared);
    } else {
        emit failed(id, outcome->problem, outcome->details);
    }
}

void ItemFetcher::trimCache() {
    std::uint64_t total = 0;
    for (const Entry &e : cache_) {
        total += e.keep ? 0 : e.bytes;
    }
    for (qsizetype i = 0; total > cacheLimit_ && i + 1 < cache_.size();) {
        if (cache_[i].keep) {
            ++i;
            continue;
        }
        total -= cache_[i].bytes;
        (void)removeTree(cache_[i].directory);
        cache_.removeAt(i);
    }
}

// Files other programs may still read stay on disk and out of reach; the next start of SeedArc
// removes them.
void ItemFetcher::dropCache() {
    for (const Entry &e : std::as_const(cache_)) {
        if (!e.keep) {
            (void)removeTree(e.directory);
        }
    }
    cache_.removeIf([](const Entry &e) { return !e.keep; });
    for (Entry &e : cache_) {
        e.item.clear(); // of an archive that is closed
    }
}

} // namespace seedarc::gui
