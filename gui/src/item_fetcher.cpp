// SPDX-License-Identifier: GPL-3.0-or-later
#include "item_fetcher.hpp"

#include "path_utils.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"

#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStorageInfo>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace seedarc::gui {

namespace {

namespace fs = std::filesystem;

constexpr std::uint64_t kSpaceReserve = std::uint64_t{64} << 20;
constexpr auto kProgressInterval = std::chrono::milliseconds(50);

// Removes the tree below `path`, never what a link in it points to. False: something is in use.
bool removeTree(const QString &path) {
    std::error_code ec;
    fs::remove_all(toFsPath(path), ec);
    return !ec;
}

#ifdef _WIN32
class Handle {
  public:
    explicit Handle(HANDLE h) : h_(h) {}
    ~Handle() {
        if (valid()) {
            CloseHandle(h_);
        }
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    [[nodiscard]] bool valid() const { return h_ != INVALID_HANDLE_VALUE; }
    [[nodiscard]] HANDLE get() const { return h_; }

  private:
    HANDLE h_;
};

// Extraction of other programs' archives passes the archive's mark of the web on; for .sarc it is
// done here, by the same rule: a mark that cannot be read becomes the plain internet mark.
bool passOnMark(const fs::path &archive, const fs::path &file) {
    constexpr std::string_view internet = "[ZoneTransfer]\r\nZoneId=3\r\n";
    const std::wstring name = L":Zone.Identifier";
    std::string mark;
    {
        const Handle in(CreateFileW((archive.native() + name).c_str(), GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!in.valid()) {
            const DWORD error = GetLastError();
            // No mark, or a file system without named streams.
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ||
                error == ERROR_INVALID_NAME) {
                return true;
            }
            mark = internet;
        } else {
            mark.resize(seedarc::experimental::max_zone_identifier_bytes + 1);
            DWORD got = 0;
            const bool read = ReadFile(in.get(), mark.data(), static_cast<DWORD>(mark.size()), &got,
                                       nullptr) != 0;
            mark.resize(got);
            if (!read || got == 0 || got > seedarc::experimental::max_zone_identifier_bytes) {
                mark = internet;
            }
        }
    }
    const Handle out(CreateFileW((file.native() + name).c_str(), GENERIC_WRITE, 0, nullptr,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    DWORD put = 0;
    return out.valid() &&
           WriteFile(out.get(), mark.data(), static_cast<DWORD>(mark.size()), &put, nullptr) != 0 &&
           put == mark.size();
}
#else
bool passOnMark(const fs::path &, const fs::path &) { return true; }
#endif

struct Taken {
    QString file;
    std::uint64_t bytes = 0;
    QString problem;
};

void wipe(std::optional<QString> &password) {
    if (password) {
        password->fill(QChar(u'\0'));
        password.reset();
    }
}

// From an archive of another program: the core passes the mark of the web on itself.
Taken takeOutForeign(const QString &archive, const FetchRequest &request, const QString &directory,
                     const std::stop_token &stop,
                     const std::function<void(std::uint64_t, std::uint64_t)> &progress) {
    using namespace seedarc::experimental;
    // Not every format tells the size beforehand, so a limit takes the place of a question: the
    // free space, and what .sarc files are refused for here (expansion_is_suspicious).
    std::error_code ec;
    const auto archiveBytes = fs::file_size(toFsPath(archive), ec);
    std::uint64_t limit = expansion_warn_min_bytes;
    if (!ec) {
        limit = std::max(limit, archiveBytes > UINT64_MAX / expansion_warn_ratio
                                    ? UINT64_MAX
                                    : archiveBytes * expansion_warn_ratio);
    }
    const QStorageInfo disk(QFileInfo(directory).path());
    if (disk.isValid() && disk.bytesAvailable() >= 0) {
        const auto room = static_cast<std::uint64_t>(disk.bytesAvailable());
        limit = std::min(limit, room > kSpaceReserve ? room - kSpaceReserve : 0);
    }
    ForeignExtractOptions options;
    options.paths = {request.item.toUtf8().toStdString()};
    options.limits.max_output_bytes = limit;
    options.name_encoding = request.nameEncoding;
    if (request.password) {
        options.password = request.password->toUtf8().toStdString();
    }
    options.on_progress = [&progress](const Progress &p) { progress(p.done, p.total); };
    const auto done =
        extract_foreign_archive(toFsPath(archive), toFsPath(directory), options, stop);
    if (options.password) {
        std::ranges::fill(*options.password, '\0');
    }
    Taken taken;
    if (!done) {
        const QString message = QString::fromStdString(done.error().message);
        if (message == QLatin1StringView(foreign_password_needed) ||
            message == QLatin1StringView(foreign_wrong_password)) {
            taken.problem = message;
        } else {
            taken.problem = errorTitle(done.error().code) + QStringLiteral("：") + message;
            if (done.error().code == seedarc::ErrorCode::resource_limit) {
                taken.problem += QStringLiteral("\n确定需要这个文件时请用“解压”。");
            }
        }
        return taken;
    }
    taken.bytes = done->bytes;
    return taken;
}

Taken takeOutOwn(const QString &archive, const QString &item, const RuntimeConfig &runtime,
                 const QString &directory, std::stop_source &stop,
                 const std::function<void(std::uint64_t, std::uint64_t)> &progress) {
    using namespace seedarc::experimental;
    const std::array paths{item.toUtf8().toStdString()};
    QString refused;
    ExtractOptions options;
    options.decode_jobs = runtime.extractJobs.value_or(defaultParallelJobs());
    options.write_jobs = 1;
    options.memory_budget = runtime.memoryBudgetBytes;
    options.on_plan = [&](std::uint64_t output, std::uint64_t archiveBytes) {
        const QStorageInfo disk(QFileInfo(directory).path());
        if (expansion_is_suspicious(output, archiveBytes)) {
            refused = QStringLiteral("这个文件解出来有 %1，比压缩包大得多。确定需要时请用“解压”。")
                          .arg(formatBytes(output));
        } else if (disk.isValid() && disk.bytesAvailable() >= 0 &&
                   static_cast<std::uint64_t>(disk.bytesAvailable()) < kSpaceReserve + output) {
            refused =
                QStringLiteral("放临时文件的磁盘空间不够，需要 %1。").arg(formatBytes(output));
        }
        if (!refused.isEmpty()) {
            stop.request_stop();
        }
    };
    options.on_progress = [&progress](const Progress &p) { progress(p.done, p.total); };
    const fs::path target = toFsPath(directory);
    const auto done = extract_archive(toFsPath(archive), target, paths, options, stop.get_token());
    Taken taken;
    if (!done) {
        taken.problem = !refused.isEmpty() ? refused
                                           : errorTitle(done.error().code) + QStringLiteral("：") +
                                                 QString::fromStdString(done.error().message);
        return taken;
    }
    taken.bytes = done->bytes;
    return taken;
}

Taken takeOut(const QString &archive, const FetchRequest &request, const QString &directory,
              std::stop_source &stop,
              const std::function<void(std::uint64_t, std::uint64_t)> &progress) {
    Taken taken =
        request.foreign
            ? takeOutForeign(archive, request, directory, stop.get_token(), progress)
            : takeOutOwn(archive, request.item, request.runtime, directory, stop, progress);
    if (!taken.problem.isEmpty()) {
        return taken;
    }
    taken.file = directory + QLatin1Char('/') + request.item;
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
        wipe(next_->password);
        next_.reset();
    }
    if (running_) {
        worker_.request_stop();
    }
}

quint64 ItemFetcher::fetch(FetchRequest request) {
    if (archive_.isEmpty() || request.item.isEmpty()) {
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
                Taken taken = takeOut(archive, request, directory, stop, progress);
                wipe(request.password);
                if (taken.problem.isEmpty()) {
                    outcome->entry =
                        Entry{request.item, directory, std::move(taken.file), taken.bytes, false};
                } else {
                    outcome->problem = std::move(taken.problem);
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
            outcome->problem = QString::fromUtf8(e.what());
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
        emit failed(id, outcome->problem);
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
