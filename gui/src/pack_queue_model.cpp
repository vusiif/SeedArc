// SPDX-License-Identifier: GPL-3.0-or-later
#include "pack_queue_model.hpp"

#include "compression_axis.hpp"
#include "path_utils.hpp"

#include <QChar>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QSet>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <limits>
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

constexpr std::uint64_t kMaxPreviewScanEntries = 20'000;
constexpr int kMaxPreviewScanDepth = 64;

[[nodiscard]] QString escapePlainToolTip(const QString &plainText) {
    if (plainText.isEmpty()) {
        return {};
    }
    QString escaped = plainText.toHtmlEscaped();
    escaped.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
    return QStringLiteral("<qt>%1</qt>").arg(escaped);
}

[[nodiscard]] std::uint64_t saturatingAdd(std::uint64_t a, std::uint64_t b) noexcept {
    if (a > std::numeric_limits<std::uint64_t>::max() - b) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    return a + b;
}

// Unicode Simple Case Folding (1:1 codepoint mapping), aligned with core archive path collision
// checks so pairs like "straße.txt" and "strasse.txt" are not falsely marked as colliding.
[[nodiscard]] QString simpleCaseFold(const QString &text) {
    QString out;
    out.reserve(text.size());
    const auto ucs4 = text.toUcs4();
    for (const char32_t cp : ucs4) {
        const char32_t folded = QChar::toCaseFolded(cp);
        if (folded <= 0xFFFFU) {
            out.append(QChar(static_cast<char16_t>(folded)));
        } else {
            out.append(QChar::highSurrogate(folded));
            out.append(QChar::lowSurrogate(folded));
        }
    }
    return out;
}

#ifdef _WIN32
[[nodiscard]] QString stripWinExtendedPrefix(QString path) {
    path.replace(QLatin1Char('/'), QLatin1Char('\\'));
    if (path.startsWith(QStringLiteral("\\\\?\\UNC\\"), Qt::CaseInsensitive)) {
        return QStringLiteral("\\\\") + path.mid(8);
    }
    if (path.startsWith(QStringLiteral("\\\\?\\")) && path.size() >= 7 &&
        path[5] == QLatin1Char(':') && path[6] == QLatin1Char('\\')) {
        return path.mid(4);
    }
    return path;
}
#endif

[[nodiscard]] QString dedupSourceKey(const QString &normalizedPath) {
#ifdef _WIN32
    return simpleCaseFold(stripWinExtendedPrefix(normalizedPath));
#else
    return normalizedPath;
#endif
}

[[nodiscard]] std::filesystem::path normalizeFsPath(const QString &rawPath) {
    std::filesystem::path fsPath = toFsPath(rawPath);
    std::error_code ec;
    std::filesystem::path absPath = std::filesystem::absolute(fsPath, ec);
    if (!ec && !absPath.empty()) {
        fsPath = std::move(absPath);
    }
    fsPath = fsPath.lexically_normal();

    // Strip trailing separator from non-root paths so "C:\dir\" and "C:\dir" match and have a
    // non-empty filename().
    while (!fsPath.empty() && fsPath.filename().empty() && fsPath != fsPath.root_path()) {
        const auto parent = fsPath.parent_path();
        if (parent == fsPath) {
            break;
        }
        fsPath = parent;
    }
    return fsPath;
}

enum class ProbeStatus : std::uint8_t {
    RegularFile,
    Directory,
    ReparseOrSymlink,
    MissingOrUnsupported,
};

struct PathProbe {
    ProbeStatus status = ProbeStatus::MissingOrUnsupported;
    std::uint64_t fileSize = 0;
};

#ifdef _WIN32

struct FindHandleGuard {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~FindHandleGuard() {
        if (handle != INVALID_HANDLE_VALUE) {
            FindClose(handle);
        }
    }
    FindHandleGuard() = default;
    explicit FindHandleGuard(HANDLE h) noexcept : handle(h) {}
    FindHandleGuard(const FindHandleGuard &) = delete;
    FindHandleGuard &operator=(const FindHandleGuard &) = delete;
};

[[nodiscard]] PathProbe probeInputPath(const std::filesystem::path &fsPath) {
    const std::wstring extPath = extendedPath(fsPath).wstring();
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(extPath.c_str(), GetFileExInfoStandard, &data)) {
        return {};
    }
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return PathProbe{ProbeStatus::ReparseOrSymlink, 0};
    }
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return PathProbe{ProbeStatus::Directory, 0};
    }
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DEVICE) != 0) {
        return PathProbe{ProbeStatus::MissingOrUnsupported, 0};
    }
    const std::uint64_t size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32U) |
                               static_cast<std::uint64_t>(data.nFileSizeLow);
    return PathProbe{ProbeStatus::RegularFile, size};
}

void scanDirectoryPreviewImpl(const std::filesystem::path &dirPath,
                              const std::atomic_bool &cancelled, const std::atomic_bool &stopWorker,
                              std::uint64_t &outSizeBytes, std::uint64_t &outPackedBytes,
                              std::uint64_t &outFileCount, bool &outTruncated) {
    struct DirFrame {
        std::wstring path;
        int depth = 0;
    };

    std::wstring root = extendedPath(dirPath).wstring();
    while (root.size() > 1 && root.back() == L'\\' && root[root.size() - 2] != L':') {
        root.pop_back();
    }

    WIN32_FILE_ATTRIBUTE_DATA rootData{};
    if (!GetFileAttributesExW(root.c_str(), GetFileExInfoStandard, &rootData) ||
        (rootData.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (rootData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return;
    }

    std::vector<DirFrame> stack;
    stack.reserve(32);
    stack.push_back(DirFrame{std::move(root), 0});

    std::uint64_t visited = 0;
    while (!stack.empty()) {
        if (cancelled.load(std::memory_order_relaxed) ||
            stopWorker.load(std::memory_order_relaxed)) {
            return;
        }

        DirFrame frame = std::move(stack.back());
        stack.pop_back();

        std::wstring pattern = frame.path;
        if (!pattern.empty() && pattern.back() != L'\\') {
            pattern.push_back(L'\\');
        }
        pattern.push_back(L'*');

        WIN32_FIND_DATAW findData{};
        FindHandleGuard guard(FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &findData,
                                               FindExSearchNameMatch, nullptr,
                                               FIND_FIRST_EX_LARGE_FETCH));
        if (guard.handle == INVALID_HANDLE_VALUE) {
            continue;
        }

        do {
            if (cancelled.load(std::memory_order_relaxed) ||
                stopWorker.load(std::memory_order_relaxed)) {
                return;
            }

            if ((findData.cFileName[0] == L'.' && findData.cFileName[1] == L'\0') ||
                (findData.cFileName[0] == L'.' && findData.cFileName[1] == L'.' &&
                 findData.cFileName[2] == L'\0')) {
                continue;
            }

            if (visited >= kMaxPreviewScanEntries) {
                outTruncated = true;
                return;
            }
            ++visited;

            const DWORD attrs = findData.dwFileAttributes;
            if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                continue;
            }
            if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                if (frame.depth + 1 < kMaxPreviewScanDepth) {
                    std::wstring child = frame.path;
                    if (!child.empty() && child.back() != L'\\') {
                        child.push_back(L'\\');
                    }
                    child.append(findData.cFileName);
                    stack.push_back(DirFrame{std::move(child), frame.depth + 1});
                } else {
                    outTruncated = true;
                }
            } else if ((attrs & FILE_ATTRIBUTE_DEVICE) == 0) {
                ++outFileCount;
                const std::uint64_t size =
                    (static_cast<std::uint64_t>(findData.nFileSizeHigh) << 32U) |
                    static_cast<std::uint64_t>(findData.nFileSizeLow);
                outSizeBytes = saturatingAdd(outSizeBytes, size);
                if (isPackedName(findData.cFileName)) {
                    outPackedBytes = saturatingAdd(outPackedBytes, size);
                }
            }
        } while (FindNextFileW(guard.handle, &findData) != 0);
    }
}

#else

[[nodiscard]] PathProbe probeInputPath(const std::filesystem::path &fsPath) {
    std::error_code statusEc;
    const auto status = std::filesystem::symlink_status(fsPath, statusEc);
    if (statusEc || !std::filesystem::exists(status)) {
        return PathProbe{ProbeStatus::MissingOrUnsupported, 0};
    }
    if (std::filesystem::is_symlink(status)) {
        return PathProbe{ProbeStatus::ReparseOrSymlink, 0};
    }
    if (std::filesystem::is_regular_file(status)) {
        std::error_code sizeEc;
        const auto fileSize = std::filesystem::file_size(fsPath, sizeEc);
        return PathProbe{ProbeStatus::RegularFile,
                         sizeEc ? 0ULL : static_cast<std::uint64_t>(fileSize)};
    }
    if (std::filesystem::is_directory(status)) {
        return PathProbe{ProbeStatus::Directory, 0};
    }
    return PathProbe{ProbeStatus::MissingOrUnsupported, 0};
}

void scanDirectoryPreviewImpl(const std::filesystem::path &dirPath,
                              const std::atomic_bool &cancelled, const std::atomic_bool &stopWorker,
                              std::uint64_t &outSizeBytes, std::uint64_t &outPackedBytes,
                              std::uint64_t &outFileCount, bool &outTruncated) {
    std::error_code rootEc;
    const auto rootStatus = std::filesystem::symlink_status(dirPath, rootEc);
    if (rootEc || std::filesystem::is_symlink(rootStatus) ||
        !std::filesystem::is_directory(rootStatus)) {
        return;
    }

    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(
        dirPath, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) {
        return;
    }

    const std::filesystem::recursive_directory_iterator end;
    std::uint64_t visited = 0;
    while (it != end) {
        if (cancelled.load(std::memory_order_relaxed) ||
            stopWorker.load(std::memory_order_relaxed)) {
            return;
        }
        if (visited >= kMaxPreviewScanEntries) {
            outTruncated = true;
            break;
        }
        ++visited;

        std::error_code statusEc;
        const auto status = it->symlink_status(statusEc);
        if (!statusEc) {
            if (std::filesystem::is_symlink(status)) {
                it.disable_recursion_pending();
            } else if (std::filesystem::is_regular_file(status)) {
                ++outFileCount;
                std::error_code sizeEc;
                const auto fileSize = it->file_size(sizeEc);
                if (!sizeEc) {
                    outSizeBytes =
                        saturatingAdd(outSizeBytes, static_cast<std::uint64_t>(fileSize));
                    if (isPackedName(it->path())) {
                        outPackedBytes =
                            saturatingAdd(outPackedBytes, static_cast<std::uint64_t>(fileSize));
                    }
                }
            } else if (std::filesystem::is_directory(status)) {
                if (it.depth() + 1 >= kMaxPreviewScanDepth) {
                    it.disable_recursion_pending();
                    outTruncated = true;
                }
            } else {
                it.disable_recursion_pending();
            }
        }

        std::error_code incEc;
        it.increment(incEc);
        if (incEc) {
            break;
        }
    }
}

#endif

} // namespace

PackQueueModel::PackQueueModel(QObject *parent) : QAbstractTableModel(parent) {}

PackQueueModel::~PackQueueModel() {
    cancelAllScans();
    stopWorker_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(scanMutex_);
        scanQueue_.clear();
    }
    scanCv_.notify_all();
    if (scanThread_.joinable()) {
        scanThread_.join();
    }
}

int PackQueueModel::rowCount(const QModelIndex &parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(items_.size());
}

int PackQueueModel::columnCount(const QModelIndex &parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant PackQueueModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= items_.size() || index.column() < 0 ||
        index.column() >= ColumnCount) {
        return {};
    }

    const auto &item = items_[static_cast<std::size_t>(index.row())];

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case ColumnKind:
            return item.kind == PackItemKind::Directory ? QStringLiteral("目录")
                                                        : QStringLiteral("文件");
        case ColumnArchivePath:
            if (item.hasNameCollision) {
                return QStringLiteral("[冲突] %1").arg(item.archivePathPreview);
            }
            return item.archivePathPreview;
        case ColumnSourcePath:
            return item.sourcePath;
        case ColumnSize:
            if (item.kind == PackItemKind::Directory) {
                if (item.scanning) {
                    return QStringLiteral("计算中…");
                }
                if (item.scanTruncated) {
                    return QStringLiteral("%1+ (%2+ 文件)")
                        .arg(formatBytes(item.sizeBytes))
                        .arg(item.fileCount);
                }
                return QStringLiteral("%1 (%2 文件)")
                    .arg(formatBytes(item.sizeBytes))
                    .arg(item.fileCount);
            }
            return formatBytes(item.sizeBytes);
        default:
            return {};
        }
    }

    if (role == RoleHasCollision) {
        return item.hasNameCollision;
    }

    if (role == Qt::TextAlignmentRole) {
        switch (index.column()) {
        case ColumnSize:
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        default:
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        }
    }

    if (role == Qt::ToolTipRole) {
        switch (index.column()) {
        case ColumnKind:
            return item.kind == PackItemKind::Directory ? QStringLiteral("目录")
                                                        : QStringLiteral("文件");
        case ColumnArchivePath:
            if (item.hasNameCollision) {
                return escapePlainToolTip(
                    QStringLiteral("%1\n归档内路径冲突：存在同名条目（不区分大小写）或多项输入中包"
                                   "含根目录")
                        .arg(item.archivePathPreview));
            }
            return escapePlainToolTip(item.archivePathPreview);
        case ColumnSourcePath:
            return escapePlainToolTip(item.sourcePath);
        case ColumnSize:
            if (item.kind == PackItemKind::Directory) {
                if (item.scanning) {
                    return QStringLiteral("正在后台统计目录大小与文件数…");
                }
                if (item.scanTruncated) {
                    return QStringLiteral("%1+ · 至少 %2 个文件（预览扫描达到上限 %3 条或 %4 层）")
                        .arg(formatBytesDetailed(item.sizeBytes))
                        .arg(item.fileCount)
                        .arg(kMaxPreviewScanEntries)
                        .arg(kMaxPreviewScanDepth);
                }
                return QStringLiteral("%1 · %2 个文件")
                    .arg(formatBytesDetailed(item.sizeBytes))
                    .arg(item.fileCount);
            }
            return formatBytesDetailed(item.sizeBytes);
        default:
            return {};
        }
    }

    return {};
}

QVariant PackQueueModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal) {
        return {};
    }
    if (role == Qt::TextAlignmentRole) {
        switch (section) {
        case ColumnSize:
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        case ColumnKind:
        case ColumnArchivePath:
        case ColumnSourcePath:
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        default:
            return {};
        }
    }
    if (role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
    case ColumnKind:
        return QStringLiteral("类型");
    case ColumnArchivePath:
        return QStringLiteral("归档内路径");
    case ColumnSourcePath:
        return QStringLiteral("来源位置");
    case ColumnSize:
        return QStringLiteral("大小 / 条目");
    default:
        return {};
    }
}

int PackQueueModel::addPaths(const QStringList &paths) { return addPathsDetailed(paths).added; }

AddPathsResult PackQueueModel::addPathsDetailed(const QStringList &paths) {
    AddPathsResult result;
    if (paths.isEmpty()) {
        return result;
    }

    QSet<QString> existingKeys;
    existingKeys.reserve(static_cast<qsizetype>(items_.size()));
    for (const auto &item : items_) {
        existingKeys.insert(dedupSourceKey(item.sourcePath));
    }

    std::vector<PackQueueItem> pending;
    pending.reserve(static_cast<std::size_t>(paths.size()));
    std::vector<std::pair<std::uint64_t, std::filesystem::path>> dirsToScan;

    for (const QString &rawPath : paths) {
        const QString trimmed = rawPath.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }

        const std::filesystem::path fsPath = normalizeFsPath(trimmed);
        if (fsPath.empty()) {
            ++result.skippedMissingOrUnsupported;
            continue;
        }

        const QString normalizedSource = fromFsPath(fsPath);
        const QString key = dedupSourceKey(normalizedSource);
        if (existingKeys.contains(key)) {
            ++result.skippedDuplicates;
            continue;
        }

        const PathProbe probe = probeInputPath(fsPath);
        if (probe.status == ProbeStatus::ReparseOrSymlink) {
            ++result.skippedReparseOrSymlink;
            continue;
        }
        if (probe.status == ProbeStatus::MissingOrUnsupported) {
            ++result.skippedMissingOrUnsupported;
            continue;
        }

        PackQueueItem item;
        item.entryId = ++nextEntryId_;
        item.sourcePath = normalizedSource;
        item.displayName = fromFsPath(fsPath.filename());

        if (probe.status == ProbeStatus::RegularFile) {
            item.kind = PackItemKind::File;
            item.fileCount = 1;
            item.sizeBytes = probe.fileSize;
            item.packedBytes = isPackedName(fsPath) ? probe.fileSize : 0;
            item.scanning = false;
        } else {
            item.kind = PackItemKind::Directory;
            item.scanning = true;
            dirsToScan.emplace_back(item.entryId, fsPath);
        }

        existingKeys.insert(key);
        pending.push_back(std::move(item));
    }

    if (pending.empty()) {
        return result;
    }

    result.added = static_cast<int>(pending.size());
    const bool wasScanning = isScanning();

    std::vector<ScanTask> tasksToEnqueue;
    tasksToEnqueue.reserve(dirsToScan.size());
    for (const auto &[entryId, dirPath] : dirsToScan) {
        tasksToEnqueue.push_back(
            ScanTask{entryId, dirPath, std::make_shared<std::atomic_bool>(false)});
    }

    beginResetModel();
    items_.reserve(items_.size() + pending.size());
    for (auto &item : pending) {
        items_.push_back(std::move(item));
    }
    for (const auto &task : tasksToEnqueue) {
        activeScans_.insert(task.entryId, task.cancelled);
    }
    recomputePreviewsAndCollisions();
    endResetModel();

    if (!tasksToEnqueue.empty()) {
        if (!ensureScanWorkerStarted()) {
            for (const auto &task : tasksToEnqueue) {
                activeScans_.remove(task.entryId);
                for (std::size_t i = 0; i < items_.size(); ++i) {
                    if (items_[i].entryId == task.entryId) {
                        items_[i].scanning = false;
                        const QModelIndex sizeIdx = index(static_cast<int>(i), ColumnSize);
                        emit dataChanged(sizeIdx, sizeIdx, {Qt::DisplayRole, Qt::ToolTipRole});
                        break;
                    }
                }
            }
        } else {
            {
                std::lock_guard<std::mutex> lock(scanMutex_);
                for (auto &task : tasksToEnqueue) {
                    scanQueue_.push_back(std::move(task));
                }
            }
            scanCv_.notify_one();
        }
    }

    const bool nowScanning = isScanning();
    if (!wasScanning && nowScanning) {
        emit scanningChanged(true);
    } else if (wasScanning && !nowScanning) {
        emit scanningChanged(false);
    }
    emit queueChanged();
    return result;
}

void PackQueueModel::removeRowsByIndices(QList<int> rows) {
    if (rows.isEmpty() || items_.empty()) {
        return;
    }

    std::sort(rows.begin(), rows.end(), std::greater<int>{});
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

    const int currentSize = static_cast<int>(items_.size());
    bool anyRemoved = false;
    for (const int row : rows) {
        if (row >= 0 && row < currentSize) {
            anyRemoved = true;
            break;
        }
    }
    if (!anyRemoved) {
        return;
    }

    const bool wasScanning = isScanning();

    beginResetModel();
    for (const int row : rows) {
        if (row >= 0 && row < static_cast<int>(items_.size())) {
            const std::uint64_t entryId = items_[static_cast<std::size_t>(row)].entryId;
            if (const auto it = activeScans_.find(entryId); it != activeScans_.end()) {
                it.value()->store(true, std::memory_order_release);
                activeScans_.erase(it);
            }
            items_.erase(items_.begin() + row);
        }
    }
    recomputePreviewsAndCollisions();
    endResetModel();

    if (wasScanning && !isScanning()) {
        emit scanningChanged(false);
    }
    emit queueChanged();
}

void PackQueueModel::clear() {
    if (items_.empty()) {
        return;
    }
    const bool wasScanning = isScanning();
    cancelAllScans();

    beginResetModel();
    items_.clear();
    endResetModel();

    if (wasScanning) {
        emit scanningChanged(false);
    }
    emit queueChanged();
}

QStringList PackQueueModel::sourcePaths() const {
    QStringList out;
    out.reserve(static_cast<qsizetype>(items_.size()));
    for (const auto &item : items_) {
        out.push_back(item.sourcePath);
    }
    return out;
}

const std::vector<PackQueueItem> &PackQueueModel::items() const noexcept { return items_; }

double PackQueueModel::packedShare() const noexcept {
    double packed = 0;
    double all = 0;
    for (const PackQueueItem &item : items_) {
        packed += static_cast<double>(item.packedBytes);
        all += static_cast<double>(item.sizeBytes);
    }
    return all > 0 ? packed / all : 0.0;
}

std::uint64_t PackQueueModel::totalSizeBytes() const noexcept {
    std::uint64_t total = 0;
    for (const auto &item : items_) {
        total = saturatingAdd(total, item.sizeBytes);
    }
    return total;
}

bool PackQueueModel::anyScanTruncated() const noexcept {
    return std::any_of(items_.begin(), items_.end(),
                       [](const PackQueueItem &item) { return item.scanTruncated; });
}

bool PackQueueModel::isScanning() const noexcept { return !activeScans_.isEmpty(); }

bool PackQueueModel::hasCollisions() const noexcept {
    return std::any_of(items_.begin(), items_.end(),
                       [](const PackQueueItem &item) { return item.hasNameCollision; });
}

QString PackQueueModel::suggestedArchiveName() const {
    if (items_.size() != 1) {
        return QStringLiteral("归档.sarc");
    }

    const auto &only = items_[0];
    if (only.displayName.isEmpty()) {
        return QStringLiteral("归档.sarc");
    }

    if (only.kind == PackItemKind::Directory) {
        return only.displayName + QStringLiteral(".sarc");
    }

    const QString baseName = QFileInfo(only.displayName).completeBaseName();
    if (!baseName.isEmpty()) {
        return baseName + QStringLiteral(".sarc");
    }
    return only.displayName + QStringLiteral(".sarc");
}

bool PackQueueModel::ensureScanWorkerStarted() {
    if (scanThread_.joinable()) {
        return true;
    }
    stopWorker_.store(false, std::memory_order_release);
    try {
        scanThread_ = std::thread([this]() { scanWorkerLoop(); });
        return true;
    } catch (...) {
        return false;
    }
}

void PackQueueModel::scanWorkerLoop() {
    for (;;) {
        ScanTask task;
        {
            std::unique_lock<std::mutex> lock(scanMutex_);
            scanCv_.wait(lock, [this]() {
                return stopWorker_.load(std::memory_order_acquire) || !scanQueue_.empty();
            });
            if (stopWorker_.load(std::memory_order_acquire)) {
                return;
            }
            task = std::move(scanQueue_.front());
            scanQueue_.pop_front();
        }

        if (task.cancelled->load(std::memory_order_acquire)) {
            continue;
        }

        ScanOutcome outcome;
        try {
            scanDirectoryPreviewImpl(task.dirPath, *task.cancelled, stopWorker_, outcome.sizeBytes,
                                     outcome.packedBytes, outcome.fileCount, outcome.truncated);
        } catch (...) {
            outcome.truncated = true;
        }

        if (task.cancelled->load(std::memory_order_acquire) ||
            stopWorker_.load(std::memory_order_acquire)) {
            continue;
        }

        const std::uint64_t entryId = task.entryId;
        QMetaObject::invokeMethod(
            this, [this, entryId, outcome]() { applyScanResult(entryId, outcome); },
            Qt::QueuedConnection);
    }
}

void PackQueueModel::applyScanResult(std::uint64_t entryId, const ScanOutcome &outcome) {
    const auto scanIt = activeScans_.find(entryId);
    if (scanIt == activeScans_.end()) {
        return;
    }
    activeScans_.erase(scanIt);

    for (std::size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].entryId == entryId) {
            items_[i].sizeBytes = outcome.sizeBytes;
            items_[i].packedBytes = outcome.packedBytes;
            items_[i].fileCount = outcome.fileCount;
            items_[i].scanTruncated = outcome.truncated;
            items_[i].scanning = false;
            const QModelIndex sizeIdx = index(static_cast<int>(i), ColumnSize);
            emit dataChanged(sizeIdx, sizeIdx, {Qt::DisplayRole, Qt::ToolTipRole});
            break;
        }
    }

    if (activeScans_.isEmpty()) {
        emit scanningChanged(false);
    }
    emit queueChanged();
}

void PackQueueModel::cancelAllScans() {
    for (auto it = activeScans_.begin(); it != activeScans_.end(); ++it) {
        it.value()->store(true, std::memory_order_release);
    }
    activeScans_.clear();
    std::lock_guard<std::mutex> lock(scanMutex_);
    scanQueue_.clear();
}

void PackQueueModel::recomputePreviewsAndCollisions() {
    for (auto &item : items_) {
        item.hasNameCollision = false;
    }

    if (items_.empty()) {
        return;
    }

    if (items_.size() == 1 && items_[0].kind == PackItemKind::Directory) {
        items_[0].archivePathPreview = QStringLiteral("(目录内容作为归档根)");
        items_[0].hasNameCollision = false;
        return;
    }

    QHash<QString, int> foldedCounts;
    foldedCounts.reserve(static_cast<qsizetype>(items_.size()));
    for (const auto &item : items_) {
        if (!item.displayName.isEmpty()) {
            ++foldedCounts[simpleCaseFold(item.displayName)];
        }
    }

    const bool multiItem = items_.size() > 1;
    for (auto &item : items_) {
        if (item.displayName.isEmpty()) {
            item.archivePathPreview = item.kind == PackItemKind::Directory
                                          ? QStringLiteral("(根目录 — 多项输入不可用)")
                                          : item.sourcePath;
            if (multiItem) {
                item.hasNameCollision = true;
            }
            continue;
        }

        if (item.kind == PackItemKind::Directory) {
            item.archivePathPreview = item.displayName + QLatin1Char('/');
        } else {
            item.archivePathPreview = item.displayName;
        }

        if (foldedCounts.value(simpleCaseFold(item.displayName), 0) > 1) {
            item.hasNameCollision = true;
        }
    }
}

} // namespace seedarc::gui
