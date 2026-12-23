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
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace seedarc::gui {

// A file or folder of an archive, with the name it gets when it is taken away with others.
struct SubtreeItem {
    QString name; // relative, '/' separated
    QString path; // in the archive
    bool folder = false;
    std::uint64_t bytes = 0; // of a file; also 0 when the archive does not tell
    std::int64_t modified = std::numeric_limits<std::int64_t>::min(); // ListedFile::modified
};

// Something directly in a folder.
struct FolderChild {
    QString name;
    bool folder = false;
    std::uint64_t bytes = 0; // of a folder: everything below it
};

class ArchiveBrowserModel : public QAbstractTableModel {
    Q_OBJECT

  public:
    static constexpr std::size_t kMaxSearchResults = 10'000;
    // A ListedFile::modified that means "no time recorded" (entries of foreign archives); such
    // files show "—" and do not count for a directory's latest time.
    static constexpr std::int64_t kNoTime = std::numeric_limits<std::int64_t>::min();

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
        RoleIsParentNav = Qt::UserRole + 2,
    };

    explicit ArchiveBrowserModel(QObject *parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index,
                                int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

    void setListing(seedarc::experimental::ArchiveListing listing);
    // What setListing() was given; directories are empty_directories only when nothing is in them.
    [[nodiscard]] seedarc::experimental::ArchiveListing listing() const;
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

    void setGenerationFilter(std::optional<std::uint32_t> generation);
    [[nodiscard]] std::optional<std::uint32_t> generationFilter() const noexcept {
        return generationFilter_;
    }
    [[nodiscard]] bool isGenerationFiltered() const noexcept {
        return generationFilter_.has_value();
    }

    // Modification times in UTC (true) or the system's local time (false, the default).
    void setUtcTimes(bool utc);
    [[nodiscard]] bool utcTimes() const noexcept { return utcTimes_; }

    [[nodiscard]] bool isParentNavAt(int row) const noexcept;
    [[nodiscard]] bool isDirectoryAt(int row) const noexcept;
    [[nodiscard]] QString archivePathAt(int row) const;
    // The file at `row`, and its place in archive order; null for a folder.
    [[nodiscard]] const seedarc::experimental::ListedFile *fileAt(int row) const noexcept;
    [[nodiscard]] std::size_t placeAt(int row) const noexcept;
    // Of a folder: everything below it. 0 also when the archive does not tell.
    [[nodiscard]] std::uint64_t sizeAt(int row) const noexcept;
    [[nodiscard]] std::uint64_t filesBelow(int row) const noexcept; // 0 for a file
    // What is directly in the folder at `row`, the largest first, no more than `most`.
    [[nodiscard]] std::vector<FolderChild> largestIn(int row, std::size_t most) const;
    // ListedFile::decode_bytes; 0 for a directory.
    [[nodiscard]] std::uint64_t decodeBytesAt(int row) const noexcept;
    // The files and folders `paths` stand for, folders with everything below them and before it.
    // Each path is named by its last component; "(2)" and so on tell equal ones apart.
    [[nodiscard]] std::vector<SubtreeItem> itemsUnder(const QStringList &paths) const;
    // The files among them, or every file when `paths` is empty.
    [[nodiscard]] QStringList filesUnder(const QStringList &paths) const;
    [[nodiscard]] int compareRowsForSort(int leftRow, int rightRow, int column) const;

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
        std::size_t file = 0; // index into files_, unless a directory
        std::uint64_t size = 0;
        bool hasModified = false;
        std::int64_t modified = 0;
        std::uint32_t generation = 0;
        std::uint32_t frames = 0;
        std::uint64_t decodeBytes = 0;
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
    std::optional<std::uint32_t> generationFilter_;
    bool searchTruncated_ = false;
    bool utcTimes_ = false;
    std::vector<ViewRow> rows_;
    int currentFolderCount_ = 0;
    int currentFileCount_ = 0;
};

// Flat read-only table model exposing per-generation metadata from ArchiveDescription::generations.
class ArchiveGenerationsModel : public QAbstractTableModel {
    Q_OBJECT

  public:
    enum Column : int {
        ColumnIndex = 0,
        ColumnFiles = 1,
        ColumnFrames = 2,
        ColumnRawBytes = 3,
        ColumnSeed = 4,
        ColumnRecipe = 5,
        ColumnCount = 6,
    };

    enum Role : int {
        RoleGenerationIndex = Qt::UserRole,
        RoleFileCount = Qt::UserRole + 1,
        RoleFrameCount = Qt::UserRole + 2,
        RoleRawBytes = Qt::UserRole + 3,
        RoleSeedValue = Qt::UserRole + 4,
        RoleRecipeText = Qt::UserRole + 5,
    };

    explicit ArchiveGenerationsModel(QObject *parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index,
                                int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

    void setGenerations(std::vector<seedarc::experimental::GenerationDescription> generations);
    void clear();

    [[nodiscard]] std::optional<seedarc::experimental::GenerationDescription>
    generationAt(int row) const;
    [[nodiscard]] const std::vector<seedarc::experimental::GenerationDescription> &
    generations() const noexcept {
        return generations_;
    }

  private:
    std::vector<seedarc::experimental::GenerationDescription> generations_;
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
