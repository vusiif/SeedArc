// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "seedarc/solid_archive.hpp"

#include <QAbstractTableModel>
#include <QHash>
#include <QSortFilterProxyModel>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace seedarc::gui {

class ArchiveBrowserModel : public QAbstractTableModel {
    Q_OBJECT

  public:
    static constexpr std::size_t kMaxSearchResults = 10'000;

    enum Column : int {
        ColumnName = 0,
        ColumnSize = 1,
        ColumnModified = 2,
        ColumnGeneration = 3,
        ColumnFrames = 4,
        ColumnAlias = 5,
        ColumnCount = 6,
    };

    enum Role : int {
        RoleSort = Qt::UserRole,
        RoleIsDirectory = Qt::UserRole + 1,
        RoleArchivePath = Qt::UserRole + 2,
        RoleIsParentNav = Qt::UserRole + 3,
    };

    explicit ArchiveBrowserModel(QObject *parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index,
                                int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

    void setListing(seedarc::experimental::ArchiveListing listing);
    void clear();

    bool enterDirectory(const QString &archiveDirPath);
    bool goUp();
    [[nodiscard]] bool canGoUp() const noexcept;

    [[nodiscard]] QString currentPath() const;
    [[nodiscard]] QStringList breadcrumbSegments() const;

    void setSearchFilter(const QString &query);
    [[nodiscard]] QString searchFilter() const { return searchQuery_; }
    [[nodiscard]] bool isSearching() const noexcept { return !searchQuery_.isEmpty(); }
    [[nodiscard]] bool isSearchTruncated() const noexcept { return searchTruncated_; }

    [[nodiscard]] bool isParentNavAt(int row) const noexcept;
    [[nodiscard]] bool isDirectoryAt(int row) const noexcept;
    [[nodiscard]] QString archivePathAt(int row) const;

    [[nodiscard]] int folderCount() const noexcept { return currentFolderCount_; }
    [[nodiscard]] int fileCount() const noexcept { return currentFileCount_; }

  signals:
    void navigationChanged();

  private:
    struct DirNode {
        QString name;
        QString archivePath;
        std::size_t parentIndex = 0;
        std::vector<std::size_t> childDirs;   // indices into nodes_
        std::vector<std::size_t> fileIndices; // indices into files_

        std::uint64_t recursiveBytes = 0;
        std::uint64_t recursiveFiles = 0;
        std::uint64_t recursiveDirs = 0;
        bool hasLatestModified = false;
        std::int64_t latestModified = 0;
    };

    struct ViewRow {
        bool isParentNav = false;
        bool isDirectory = false;
        QString displayName;
        QString sortName; // pre-folded once to avoid allocations inside QSortFilterProxyModel
        QString archivePath;
        std::uint64_t size = 0;
        bool hasModified = false;
        std::int64_t modified = 0;
        std::uint32_t generation = 0;
        std::uint32_t frames = 0;
        std::uint64_t directItems = 0;
        std::uint64_t recursiveFiles = 0;
        std::uint64_t recursiveDirs = 0;
        bool alias = false;
    };

    std::size_t ensureDirectoryChain(const QString &dirPath);
    void computeSubtreeStatsIterative();
    void rebuildVisibleRows();

    std::vector<seedarc::experimental::ListedFile> files_;
    std::vector<DirNode> nodes_;
    QHash<QString, std::size_t> pathToNode_;

    std::size_t currentNode_ = 0;
    QString searchQuery_;
    bool searchTruncated_ = false;
    std::vector<ViewRow> rows_;
    int currentFolderCount_ = 0;
    int currentFileCount_ = 0;
};

// Sorts ArchiveBrowserModel rows using precomputed RoleSort keys while keeping ".." pinned at row
// 0 and folders grouped above files in both ascending and descending sort orders.
class ArchiveSortProxyModel : public QSortFilterProxyModel {
    Q_OBJECT

  public:
    explicit ArchiveSortProxyModel(QObject *parent = nullptr);

  protected:
    [[nodiscard]] bool lessThan(const QModelIndex &sourceLeft,
                                const QModelIndex &sourceRight) const override;
};

} // namespace seedarc::gui
