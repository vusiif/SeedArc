// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractTableModel>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace seedarc::gui {

enum class PackItemKind : std::uint8_t {
    File,
    Directory,
};

struct PackQueueItem {
    std::uint64_t entryId = 0;
    PackItemKind kind = PackItemKind::File;
    QString sourcePath;
    QString displayName;
    QString archivePathPreview;
    std::uint64_t sizeBytes = 0;
    std::uint64_t packedBytes = 0; // of those, compressed already by their names
    std::uint64_t fileCount = 0;
    bool scanning = false;
    bool scanTruncated = false;
    bool hasNameCollision = false;
};

struct AddPathsResult {
    int added = 0;
    int skippedDuplicates = 0;
    int skippedReparseOrSymlink = 0;
    int skippedMissingOrUnsupported = 0;
};

class PackQueueModel : public QAbstractTableModel {
    Q_OBJECT

  public:
    enum Column : int {
        ColumnKind = 0,
        ColumnArchivePath = 1,
        ColumnSourcePath = 2,
        ColumnSize = 3,
        ColumnCount = 4,
    };

    enum Role : int {
        RoleHasCollision = Qt::UserRole,
    };

    explicit PackQueueModel(QObject *parent = nullptr);
    ~PackQueueModel() override;

    PackQueueModel(const PackQueueModel &) = delete;
    PackQueueModel &operator=(const PackQueueModel &) = delete;

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index,
                                int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

    int addPaths(const QStringList &paths);
    AddPathsResult addPathsDetailed(const QStringList &paths);
    void removeRowsByIndices(QList<int> rows);
    void clear();

    [[nodiscard]] QStringList sourcePaths() const;
    [[nodiscard]] const std::vector<PackQueueItem> &items() const noexcept;
    [[nodiscard]] std::uint64_t totalSizeBytes() const noexcept;
    // Of what has been counted, 0 to 1.
    [[nodiscard]] double packedShare() const noexcept;
    [[nodiscard]] bool anyScanTruncated() const noexcept;
    [[nodiscard]] bool isScanning() const noexcept;
    [[nodiscard]] bool hasCollisions() const noexcept;
    [[nodiscard]] QString suggestedArchiveName() const;

  signals:
    void queueChanged();
    void scanningChanged(bool scanning);

  private:
    struct ScanTask {
        std::uint64_t entryId = 0;
        std::filesystem::path dirPath;
        std::shared_ptr<std::atomic_bool> cancelled;
    };

    struct ScanOutcome {
        std::uint64_t sizeBytes = 0;
        std::uint64_t packedBytes = 0;
        std::uint64_t fileCount = 0;
        bool truncated = false;
    };

    [[nodiscard]] bool ensureScanWorkerStarted();
    void scanWorkerLoop();
    void applyScanResult(std::uint64_t entryId, const ScanOutcome &outcome);
    void cancelAllScans();
    void recomputePreviewsAndCollisions();

    std::vector<PackQueueItem> items_;
    std::uint64_t nextEntryId_ = 0;
    QHash<std::uint64_t, std::shared_ptr<std::atomic_bool>> activeScans_;

    std::mutex scanMutex_;
    std::condition_variable scanCv_;
    std::deque<ScanTask> scanQueue_;
    std::atomic_bool stopWorker_{false};
    std::thread scanThread_;
};

} // namespace seedarc::gui
