// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive_browser_model.hpp"

#include "path_utils.hpp"

#include <QByteArray>
#include <QChar>
#include <QSet>

#include <algorithm>
#include <limits>
#include <string_view>
#include <utility>

namespace seedarc::gui {

// ListedFile::modified of a foreign archive's entry without a time (ArchiveBrowserModel::kNoTime).
constexpr std::int64_t kNoTime = ArchiveBrowserModel::kNoTime;

namespace {

[[nodiscard]] QString normalizeArchiveDirPath(QString path) {
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (path.startsWith(QLatin1Char('/'))) {
        path.remove(0, 1);
    }
    while (path.endsWith(QLatin1Char('/'))) {
        path.chop(1);
    }
    return path;
}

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

[[nodiscard]] bool isPureAscii(const QString &text) noexcept {
    for (const QChar ch : text) {
        if (ch.unicode() > 0x7FU) {
            return false;
        }
    }
    return true;
}

// Returns true when every Unicode scalar value in `text` is caseless and invariant under case
// folding (e.g., CJK/Chinese, digits, punctuation), enabling zero-allocation raw UTF-8 matching.
[[nodiscard]] bool isCaseInvariantQuery(const QString &text) {
    const auto ucs4 = text.toUcs4();
    for (const char32_t cp : ucs4) {
        const QChar::Category cat = QChar::category(cp);
        if (cat == QChar::Letter_Uppercase || cat == QChar::Letter_Lowercase ||
            cat == QChar::Letter_Titlecase) {
            return false;
        }
        if (QChar::toCaseFolded(cp) != cp || QChar::toLower(cp) != cp || QChar::toUpper(cp) != cp) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

// Fast zero-allocation ASCII case-insensitive substring search over raw UTF-8 archive paths.
[[nodiscard]] bool asciiContainsI(std::string_view haystack,
                                  std::string_view lowerNeedle) noexcept {
    if (lowerNeedle.empty()) {
        return true;
    }
    if (lowerNeedle.size() > haystack.size()) {
        return false;
    }
    const char first = lowerNeedle[0];
    const std::size_t limit = haystack.size() - lowerNeedle.size();
    for (std::size_t i = 0; i <= limit; ++i) {
        if (asciiLower(haystack[i]) != first) {
            continue;
        }
        std::size_t j = 1;
        while (j < lowerNeedle.size() && asciiLower(haystack[i + j]) == lowerNeedle[j]) {
            ++j;
        }
        if (j == lowerNeedle.size()) {
            return true;
        }
    }
    return false;
}

} // namespace

ArchiveBrowserModel::ArchiveBrowserModel(QObject *parent) : QAbstractTableModel(parent) {
    DirNode root;
    nodes_.push_back(std::move(root));
    pathToNode_.insert(QString{}, 0);
}

int ArchiveBrowserModel::rowCount(const QModelIndex &parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

int ArchiveBrowserModel::columnCount(const QModelIndex &parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant ArchiveBrowserModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= rows_.size() || index.column() < 0 ||
        index.column() >= ColumnCount) {
        return {};
    }

    const ViewRow &row = rows_[static_cast<std::size_t>(index.row())];

    if (role == RoleIsParentNav) {
        return row.isParentNav;
    }
    if (role == RoleIsDirectory) {
        return row.isDirectory;
    }

    if (role == Qt::DisplayRole) {
        if (row.isParentNav) {
            switch (index.column()) {
            case ColumnName:
                return QStringLiteral("..");
            case ColumnAlias:
                return QStringLiteral("上级目录");
            default:
                return QStringLiteral("—");
            }
        }
        switch (index.column()) {
        case ColumnName:
            return row.displayName;
        case ColumnSize:
            if (row.isDirectory && row.recursiveFiles == 0 && row.recursiveDirs == 0) {
                return QStringLiteral("0 B");
            }
            return formatBytes(row.size);
        case ColumnModified:
            return row.hasModified ? formatTimestampNs(row.modified, utcTimes_)
                                   : QStringLiteral("—");
        case ColumnGeneration:
            return row.isDirectory ? QStringLiteral("—") : QString::number(row.generation);
        case ColumnFrames:
            if (row.isDirectory) {
                return row.directItems == 0 ? QStringLiteral("空")
                                            : QStringLiteral("%1 项").arg(row.directItems);
            }
            return QString::number(row.frames);
        case ColumnAlias:
            if (row.isDirectory) {
                return QStringLiteral("文件夹");
            }
            return row.alias ? QStringLiteral("去重副本") : QStringLiteral("文件");
        default:
            return {};
        }
    }

    if (role == RoleSort) {
        switch (index.column()) {
        case ColumnName:
            return row.sortName;
        case ColumnSize:
            return QVariant::fromValue(static_cast<quint64>(row.size));
        case ColumnModified:
            return QVariant::fromValue(static_cast<qint64>(
                row.hasModified ? row.modified : std::numeric_limits<std::int64_t>::min()));
        case ColumnGeneration:
            return QVariant::fromValue(static_cast<quint32>(row.isDirectory ? 0u : row.generation));
        case ColumnFrames:
            return QVariant::fromValue(static_cast<quint64>(
                row.isDirectory ? row.directItems : static_cast<std::uint64_t>(row.frames)));
        case ColumnAlias:
            return row.isDirectory ? 0 : (row.alias ? 2 : 1);
        default:
            return {};
        }
    }

    if (role == Qt::TextAlignmentRole) {
        switch (index.column()) {
        case ColumnSize:
        case ColumnGeneration:
        case ColumnFrames:
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        case ColumnAlias:
            return static_cast<int>(Qt::AlignCenter);
        default:
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        }
    }

    if (role == Qt::ToolTipRole) {
        if (row.isParentNav) {
            return QStringLiteral("返回上一级文件夹");
        }
        switch (index.column()) {
        case ColumnName:
            if (row.isDirectory) {
                return escapePlainToolTip(QStringLiteral("%1/").arg(row.archivePath));
            }
            return escapePlainToolTip(
                QStringLiteral("%1\n大小：%2 · 第 #%3 代 · %4 帧\n单独提取需解码：%5")
                    .arg(row.archivePath, formatBytesDetailed(row.size))
                    .arg(row.generation)
                    .arg(row.frames)
                    .arg(formatBytesDetailed(row.decodeBytes)));
        case ColumnSize:
            if (row.isDirectory) {
                return QStringLiteral("共 %1 个文件，%2 个子文件夹（%3）")
                    .arg(row.recursiveFiles)
                    .arg(row.recursiveDirs)
                    .arg(formatBytesDetailed(row.size));
            }
            return formatBytesDetailed(row.size);
        case ColumnFrames:
            if (!row.isDirectory) {
                return QStringLiteral("跨越 %1 帧 · 单独提取需解码 %2")
                    .arg(row.frames)
                    .arg(formatBytesDetailed(row.decodeBytes));
            }
            return {};
        case ColumnAlias:
            if (row.isDirectory) {
                return QStringLiteral("归档内文件夹");
            }
            if (row.alias) {
                return QStringLiteral("整文件去重副本：内容与归档内另一文件完全相同，共享存储字节");
            }
            return QStringLiteral("普通文件");
        default:
            return {};
        }
    }

    return {};
}

QVariant ArchiveBrowserModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal) {
        return {};
    }
    if (role == Qt::TextAlignmentRole) {
        switch (section) {
        case ColumnSize:
        case ColumnGeneration:
        case ColumnFrames:
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        case ColumnAlias:
            return static_cast<int>(Qt::AlignCenter);
        case ColumnName:
        case ColumnModified:
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        default:
            return {};
        }
    }
    if (role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
    case ColumnName:
        return (isSearching() || isGenerationFiltered()) ? QStringLiteral("路径")
                                                         : QStringLiteral("名称");
    case ColumnSize:
        return QStringLiteral("大小");
    case ColumnModified:
        return utcTimes_ ? QStringLiteral("修改时间 (UTC)") : QStringLiteral("修改时间");
    case ColumnGeneration:
        return QStringLiteral("代");
    case ColumnFrames:
        return QStringLiteral("项 / 帧");
    case ColumnAlias:
        return QStringLiteral("类型");
    default:
        return {};
    }
}

std::size_t ArchiveBrowserModel::ensureDirectoryChain(const QString &dirPath) {
    const QString normalized = normalizeArchiveDirPath(dirPath);
    if (normalized.isEmpty()) {
        return 0;
    }
    if (const auto it = pathToNode_.constFind(normalized); it != pathToNode_.constEnd()) {
        return it.value();
    }

    const QStringList parts = normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    std::size_t cur = 0;
    QString prefix;
    prefix.reserve(normalized.size());
    for (const QString &part : parts) {
        if (!prefix.isEmpty()) {
            prefix.append(QLatin1Char('/'));
        }
        prefix.append(part);

        if (const auto it = pathToNode_.constFind(prefix); it != pathToNode_.constEnd()) {
            cur = it.value();
            continue;
        }

        const std::size_t nextIdx = nodes_.size();
        DirNode child;
        child.name = part;
        child.archivePath = prefix;
        child.parentIndex = cur;
        nodes_.push_back(std::move(child));
        nodes_[cur].childDirs.push_back(nextIdx);
        pathToNode_.insert(prefix, nextIdx);
        cur = nextIdx;
    }
    return cur;
}

void ArchiveBrowserModel::computeSubtreeStatsIterative() {
    // Accumulate direct files for each node first.
    for (DirNode &node : nodes_) {
        std::uint64_t bytes = 0;
        bool hasMod = false;
        std::int64_t latestMod = 0;
        for (const std::size_t fileIdx : node.fileIndices) {
            const auto &file = files_[fileIdx];
            bytes = saturatingAdd(bytes, file.size);
            if (file.modified != kNoTime && (!hasMod || file.modified > latestMod)) {
                hasMod = true;
                latestMod = file.modified;
            }
        }
        node.recursiveBytes = bytes;
        node.recursiveFiles = static_cast<std::uint64_t>(node.fileIndices.size());
        node.recursiveDirs = 0;
        node.hasLatestModified = hasMod;
        node.latestModified = latestMod;
    }

    // Children are always appended after their parent (idx > parentIndex), so a single reverse pass
    // propagates all subtree totals upward with zero recursion.
    for (std::size_t i = nodes_.size(); i-- > 1;) {
        const DirNode &child = nodes_[i];
        DirNode &parent = nodes_[child.parentIndex];
        parent.recursiveBytes = saturatingAdd(parent.recursiveBytes, child.recursiveBytes);
        parent.recursiveFiles += child.recursiveFiles;
        parent.recursiveDirs += 1 + child.recursiveDirs;
        if (child.hasLatestModified &&
            (!parent.hasLatestModified || child.latestModified > parent.latestModified)) {
            parent.hasLatestModified = true;
            parent.latestModified = child.latestModified;
        }
    }
}

seedarc::experimental::ArchiveListing ArchiveBrowserModel::listing() const {
    seedarc::experimental::ArchiveListing out;
    out.files = files_;
    for (std::size_t i = 1; i < nodes_.size(); ++i) { // 0: the top
        if (nodes_[i].childDirs.empty() && nodes_[i].fileIndices.empty()) {
            out.empty_directories.push_back(nodes_[i].archivePath.toUtf8().toStdString());
        }
    }
    return out;
}

void ArchiveBrowserModel::setListing(seedarc::experimental::ArchiveListing listing) {
    files_ = std::move(listing.files);
    nodes_.clear();
    pathToNode_.clear();
    const std::size_t estimatedDirs =
        std::min<std::size_t>(listing.empty_directories.size() + files_.size() / 4 + 16, 262'144);
    nodes_.reserve(estimatedDirs);
    pathToNode_.reserve(static_cast<qsizetype>(estimatedDirs));

    nodes_.push_back(DirNode{});
    pathToNode_.insert(QString{}, 0);

    for (const std::string &emptyDir : listing.empty_directories) {
        (void)ensureDirectoryChain(fromArchivePath(emptyDir));
    }

    std::string_view lastDir;
    std::size_t lastDirIdx = 0;
    bool hasLastDir = false;
    for (std::size_t i = 0; i < files_.size(); ++i) {
        const std::string &rawPath = files_[i].path;
        const std::size_t slash = rawPath.find_last_of("/\\");
        std::size_t dirIdx = 0;
        if (slash != std::string::npos && slash > 0) {
            const std::string_view parentDir{rawPath.data(), slash};
            if (hasLastDir && parentDir == lastDir) {
                dirIdx = lastDirIdx;
            } else {
                dirIdx = ensureDirectoryChain(fromArchivePath(parentDir));
                lastDir = parentDir;
                lastDirIdx = dirIdx;
                hasLastDir = true;
            }
        }
        nodes_[dirIdx].fileIndices.push_back(i);
    }

    // Keep child directories in deterministic name order for direct browsing.
    for (DirNode &node : nodes_) {
        if (node.childDirs.size() > 1) {
            std::sort(
                node.childDirs.begin(), node.childDirs.end(),
                [this](std::size_t a, std::size_t b) { return nodes_[a].name < nodes_[b].name; });
        }
    }

    computeSubtreeStatsIterative();
    currentNode_ = 0;
    searchQuery_.clear();
    generationFilter_.reset();
    searchTruncated_ = false;
    rebuildVisibleRows();
    emit navigationChanged();
}

void ArchiveBrowserModel::clear() {
    beginResetModel();
    files_.clear();
    nodes_.clear();
    pathToNode_.clear();
    nodes_.push_back(DirNode{});
    pathToNode_.insert(QString{}, 0);
    currentNode_ = 0;
    searchQuery_.clear();
    generationFilter_.reset();
    searchTruncated_ = false;
    rows_.clear();
    currentFolderCount_ = 0;
    currentFileCount_ = 0;
    endResetModel();
    emit navigationChanged();
}

bool ArchiveBrowserModel::enterDirectory(const QString &archiveDirPath) {
    const QString normalized = normalizeArchiveDirPath(archiveDirPath);
    const auto it = pathToNode_.constFind(normalized);
    if (it == pathToNode_.constEnd()) {
        return false;
    }
    if (currentNode_ == it.value() && searchQuery_.isEmpty() && !generationFilter_.has_value()) {
        return true;
    }
    currentNode_ = it.value();
    searchQuery_.clear();
    generationFilter_.reset();
    searchTruncated_ = false;
    rebuildVisibleRows();
    emit navigationChanged();
    return true;
}

bool ArchiveBrowserModel::goUp() {
    if (!canGoUp()) {
        return false;
    }
    currentNode_ = nodes_[currentNode_].parentIndex;
    rebuildVisibleRows();
    emit navigationChanged();
    return true;
}

bool ArchiveBrowserModel::canGoUp() const noexcept {
    return currentNode_ != 0 && searchQuery_.isEmpty() && !generationFilter_.has_value();
}

QString ArchiveBrowserModel::currentPath() const {
    if (currentNode_ >= nodes_.size()) {
        return {};
    }
    return nodes_[currentNode_].archivePath;
}

QStringList ArchiveBrowserModel::breadcrumbSegments() const {
    const QString cur = currentPath();
    if (cur.isEmpty()) {
        return {};
    }
    return cur.split(QLatin1Char('/'), Qt::SkipEmptyParts);
}

void ArchiveBrowserModel::setSearchFilter(const QString &query) {
    const QString trimmed = query.trimmed();
    if (trimmed == searchQuery_) {
        return;
    }
    searchQuery_ = trimmed;
    rebuildVisibleRows();
    emit navigationChanged();
}

void ArchiveBrowserModel::setGenerationFilter(std::optional<std::uint32_t> generation) {
    if (generationFilter_ == generation) {
        return;
    }
    generationFilter_ = generation;
    rebuildVisibleRows();
    emit navigationChanged();
}

void ArchiveBrowserModel::setUtcTimes(bool utc) {
    if (utcTimes_ == utc) {
        return;
    }
    utcTimes_ = utc;
    emit headerDataChanged(Qt::Horizontal, ColumnModified, ColumnModified);
    if (!rows_.empty()) {
        emit dataChanged(index(0, ColumnModified),
                         index(static_cast<int>(rows_.size()) - 1, ColumnModified),
                         {Qt::DisplayRole});
    }
}

bool ArchiveBrowserModel::isParentNavAt(int row) const noexcept {
    if (row < 0 || static_cast<std::size_t>(row) >= rows_.size()) {
        return false;
    }
    return rows_[static_cast<std::size_t>(row)].isParentNav;
}

bool ArchiveBrowserModel::isDirectoryAt(int row) const noexcept {
    if (row < 0 || static_cast<std::size_t>(row) >= rows_.size()) {
        return false;
    }
    return rows_[static_cast<std::size_t>(row)].isDirectory;
}

QString ArchiveBrowserModel::archivePathAt(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= rows_.size()) {
        return {};
    }
    return rows_[static_cast<std::size_t>(row)].archivePath;
}

const seedarc::experimental::ListedFile *ArchiveBrowserModel::fileAt(int row) const noexcept {
    return row >= 0 && row < static_cast<int>(rows_.size()) && !isDirectoryAt(row)
               ? &files_[placeAt(row)]
               : nullptr;
}

std::size_t ArchiveBrowserModel::placeAt(int row) const noexcept {
    return row >= 0 && row < static_cast<int>(rows_.size())
               ? rows_[static_cast<std::size_t>(row)].file
               : 0;
}

std::uint64_t ArchiveBrowserModel::sizeAt(int row) const noexcept {
    return row >= 0 && row < static_cast<int>(rows_.size())
               ? rows_[static_cast<std::size_t>(row)].size
               : 0;
}

std::uint64_t ArchiveBrowserModel::filesBelow(int row) const noexcept {
    return row >= 0 && row < static_cast<int>(rows_.size())
               ? rows_[static_cast<std::size_t>(row)].recursiveFiles
               : 0;
}

std::vector<FolderChild> ArchiveBrowserModel::largestIn(int row, std::size_t most) const {
    const auto node = isDirectoryAt(row) && !isParentNavAt(row)
                          ? pathToNode_.constFind(archivePathAt(row))
                          : pathToNode_.constEnd();
    if (node == pathToNode_.constEnd()) {
        return {};
    }
    const DirNode &folder = nodes_[*node];
    struct Entry {
        std::uint64_t bytes;
        std::size_t index;
        bool folder;
    };
    std::vector<Entry> entries;
    entries.reserve(folder.childDirs.size() + folder.fileIndices.size());
    for (const std::size_t i : folder.childDirs) {
        entries.push_back({nodes_[i].recursiveBytes, i, true});
    }
    for (const std::size_t i : folder.fileIndices) {
        entries.push_back({files_[i].size, i, false});
    }
    const std::size_t count = std::min(most, entries.size());
    std::partial_sort(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(count),
                      entries.end(), [](const Entry &a, const Entry &b) {
                          return a.bytes != b.bytes     ? a.bytes > b.bytes
                                 : a.folder != b.folder ? a.folder
                                                        : a.index < b.index;
                      });
    std::vector<FolderChild> children;
    children.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const Entry &entry = entries[i];
        children.push_back(
            {entry.folder ? nodes_[entry.index].name
                          : fromArchivePath(files_[entry.index].path).section(QLatin1Char('/'), -1),
             entry.folder, entry.bytes});
    }
    return children;
}

std::uint64_t ArchiveBrowserModel::decodeBytesAt(int row) const noexcept {
    return row >= 0 && row < static_cast<int>(rows_.size())
               ? rows_[static_cast<std::size_t>(row)].decodeBytes
               : 0;
}

std::vector<SubtreeItem> ArchiveBrowserModel::itemsUnder(const QStringList &paths) const {
    std::vector<SubtreeItem> items;
    QSet<QString> taken;
    QHash<QString, int> nextNumber;
    const auto nameFor = [&taken, &nextNumber](const QString &path) {
        const QString own = path.section(QLatin1Char('/'), -1);
        const QString ownFolded = own.toCaseFolded();
        if (!taken.contains(ownFolded)) {
            taken.insert(ownFolded);
            return own;
        }
        const auto dot = own.lastIndexOf(QLatin1Char('.'));
        const QString stem = dot > 0 ? own.first(dot) : own;
        const QString suffix = own.sliced(stem.size());
        int n = nextNumber.value(ownFolded, 2);
        QString name;
        QString folded;
        for (;; ++n) {
            name = QStringLiteral("%1 (%2)").arg(stem).arg(n) + suffix;
            folded = name.toCaseFolded();
            if (!taken.contains(folded)) {
                break;
            }
        }
        nextNumber.insert(ownFolded, n + 1);
        taken.insert(folded);
        return name;
    };
    const auto addFile = [&items](const seedarc::experimental::ListedFile &file,
                                  const QString &path, const QString &name) {
        items.push_back({name, path, false, file.size, file.modified});
    };

    std::vector<std::size_t> selectedDirs;
    QSet<std::size_t> selectedDirSet;
    QSet<QString> wantedFiles;
    for (const QString &path : paths) {
        const auto node = pathToNode_.constFind(path);
        if (node == pathToNode_.constEnd() || path.isEmpty()) {
            wantedFiles.insert(path);
            continue;
        }
        if (!selectedDirSet.contains(node.value())) {
            selectedDirSet.insert(node.value());
            selectedDirs.push_back(node.value());
        }
    }

    std::vector<bool> covered(files_.size(), false);
    for (const std::size_t rootIdx : selectedDirs) {
        bool underSelected = false;
        for (std::size_t p = nodes_[rootIdx].parentIndex; p != 0; p = nodes_[p].parentIndex) {
            if (selectedDirSet.contains(p)) {
                underSelected = true;
                break;
            }
        }
        if (underSelected) {
            continue;
        }
        std::vector<std::pair<std::size_t, QString>> open{
            {rootIdx, nameFor(nodes_[rootIdx].archivePath)}};
        while (!open.empty()) {
            const auto [index, name] = std::move(open.back());
            open.pop_back();
            const DirNode &dir = nodes_[index];
            items.push_back({name, dir.archivePath, true, 0, kNoTime});
            for (const std::size_t f : dir.fileIndices) {
                covered[f] = true;
                const QString file = QString::fromUtf8(files_[f].path);
                addFile(files_[f], file,
                        name + QLatin1Char('/') + file.section(QLatin1Char('/'), -1));
            }
            for (const std::size_t child : dir.childDirs) {
                open.emplace_back(child, name + QLatin1Char('/') + nodes_[child].name);
            }
        }
    }
    if (!wantedFiles.isEmpty()) {
        for (std::size_t f = 0; f < files_.size(); ++f) {
            if (covered[f]) {
                continue;
            }
            const QString path = QString::fromUtf8(files_[f].path);
            if (wantedFiles.remove(path)) {
                addFile(files_[f], path, nameFor(path));
            }
        }
    }
    return items;
}

QStringList ArchiveBrowserModel::filesUnder(const QStringList &paths) const {
    QStringList files;
    if (paths.isEmpty()) {
        files.reserve(static_cast<qsizetype>(files_.size()));
        for (const auto &file : files_) {
            files += fromArchivePath(file.path);
        }
    } else {
        for (const SubtreeItem &item : itemsUnder(paths)) {
            if (!item.folder) {
                files += item.path;
            }
        }
    }
    return files;
}

int ArchiveBrowserModel::compareRowsForSort(int leftRow, int rightRow, int column) const {
    if (leftRow < 0 || rightRow < 0 || static_cast<std::size_t>(leftRow) >= rows_.size() ||
        static_cast<std::size_t>(rightRow) >= rows_.size()) {
        return 0;
    }

    const ViewRow &left = rows_[static_cast<std::size_t>(leftRow)];
    const ViewRow &right = rows_[static_cast<std::size_t>(rightRow)];

    switch (column) {
    case ColumnName:
        return left.sortName.compare(right.sortName, Qt::CaseSensitive);
    case ColumnSize:
        return left.size < right.size ? -1 : (left.size > right.size ? 1 : 0);
    case ColumnModified: {
        const std::int64_t lMod =
            left.hasModified ? left.modified : std::numeric_limits<std::int64_t>::min();
        const std::int64_t rMod =
            right.hasModified ? right.modified : std::numeric_limits<std::int64_t>::min();
        return lMod < rMod ? -1 : (lMod > rMod ? 1 : 0);
    }
    case ColumnGeneration: {
        const std::uint32_t lGen = left.isDirectory ? 0u : left.generation;
        const std::uint32_t rGen = right.isDirectory ? 0u : right.generation;
        return lGen < rGen ? -1 : (lGen > rGen ? 1 : 0);
    }
    case ColumnFrames: {
        const std::uint64_t lVal =
            left.isDirectory ? left.directItems : static_cast<std::uint64_t>(left.frames);
        const std::uint64_t rVal =
            right.isDirectory ? right.directItems : static_cast<std::uint64_t>(right.frames);
        return lVal < rVal ? -1 : (lVal > rVal ? 1 : 0);
    }
    case ColumnAlias: {
        const int lKind = left.isDirectory ? 0 : (left.alias ? 2 : 1);
        const int rKind = right.isDirectory ? 0 : (right.alias ? 2 : 1);
        return lKind < rKind ? -1 : (lKind > rKind ? 1 : 0);
    }
    default:
        return 0;
    }
}

void ArchiveBrowserModel::rebuildVisibleRows() {
    beginResetModel();
    rows_.clear();
    currentFolderCount_ = 0;
    currentFileCount_ = 0;
    searchTruncated_ = false;

    if (generationFilter_.has_value()) {
        // Flat file-only view for the selected generation (1-to-1 with list_archive() entries
        // for that generation when searchQuery_ is empty; bounded search within the generation
        // when searchQuery_ is non-empty).
        const std::uint32_t targetGen = *generationFilter_;
        const bool hasQuery = !searchQuery_.isEmpty();
        const bool asciiQuery = hasQuery && isPureAscii(searchQuery_);
        const bool exactUtf8Query = hasQuery && !asciiQuery && isCaseInvariantQuery(searchQuery_);
        const QByteArray lowerAsciiQuery =
            asciiQuery ? searchQuery_.toLower().toLatin1() : QByteArray{};
        const QByteArray exactUtf8Bytes = exactUtf8Query ? searchQuery_.toUtf8() : QByteArray{};
        const std::string_view lowerNeedle(lowerAsciiQuery.constData(),
                                           static_cast<std::size_t>(lowerAsciiQuery.size()));
        const std::string_view exactUtf8Needle(exactUtf8Bytes.constData(),
                                               static_cast<std::size_t>(exactUtf8Bytes.size()));

        if (!hasQuery) {
            std::size_t genFileCount = 0;
            for (const auto &file : files_) {
                if (file.generation == targetGen) {
                    ++genFileCount;
                }
            }
            rows_.reserve(genFileCount);
        }

        for (const auto &file : files_) {
            if (file.generation != targetGen) {
                continue;
            }
            if (hasQuery) {
                if (asciiQuery) {
                    if (!asciiContainsI(file.path, lowerNeedle)) {
                        continue;
                    }
                } else if (exactUtf8Query) {
                    if (file.path.find(exactUtf8Needle) == std::string::npos) {
                        continue;
                    }
                }
            }
            const QString fullPath = normalizeArchiveDirPath(fromArchivePath(file.path));
            if (hasQuery && !asciiQuery && !exactUtf8Query &&
                !fullPath.contains(searchQuery_, Qt::CaseInsensitive)) {
                continue;
            }
            if (hasQuery && rows_.size() >= kMaxSearchResults) {
                searchTruncated_ = true;
                break;
            }
            ViewRow vr;
            vr.isDirectory = false;
            vr.displayName = fullPath;
            vr.sortName = fullPath.toCaseFolded();
            vr.archivePath = fullPath;
            vr.file = static_cast<std::size_t>(&file - files_.data());
            vr.size = file.size;
            vr.hasModified = file.modified != kNoTime;
            vr.modified = file.modified;
            vr.generation = file.generation;
            vr.frames = file.frames;
            vr.decodeBytes = file.decode_bytes;
            vr.alias = file.alias;
            rows_.push_back(std::move(vr));
            ++currentFileCount_;
        }
    } else if (searchQuery_.isEmpty()) {
        const DirNode &dir = nodes_[currentNode_];
        const bool showParent = currentNode_ != 0;
        rows_.reserve((showParent ? 1u : 0u) + dir.childDirs.size() + dir.fileIndices.size());

        if (showParent) {
            ViewRow parentRow;
            parentRow.isParentNav = true;
            parentRow.isDirectory = true;
            parentRow.displayName = QStringLiteral("..");
            parentRow.sortName = QStringLiteral("..");
            rows_.push_back(std::move(parentRow));
        }

        for (const std::size_t childIdx : dir.childDirs) {
            const DirNode &child = nodes_[childIdx];
            ViewRow vr;
            vr.isDirectory = true;
            vr.displayName = child.name;
            vr.sortName = child.name.toCaseFolded();
            vr.archivePath = child.archivePath;
            vr.size = child.recursiveBytes;
            vr.hasModified = child.hasLatestModified;
            vr.modified = child.latestModified;
            vr.directItems =
                static_cast<std::uint64_t>(child.childDirs.size() + child.fileIndices.size());
            vr.recursiveFiles = child.recursiveFiles;
            vr.recursiveDirs = child.recursiveDirs;
            rows_.push_back(std::move(vr));
            ++currentFolderCount_;
        }

        for (const std::size_t fileIdx : dir.fileIndices) {
            const auto &file = files_[fileIdx];
            const QString fullPath = normalizeArchiveDirPath(fromArchivePath(file.path));
            const qsizetype slash = fullPath.lastIndexOf(QLatin1Char('/'));
            ViewRow vr;
            vr.isDirectory = false;
            vr.displayName = slash >= 0 ? fullPath.mid(slash + 1) : fullPath;
            vr.sortName = vr.displayName.toCaseFolded();
            vr.archivePath = fullPath;
            vr.file = static_cast<std::size_t>(&file - files_.data());
            vr.size = file.size;
            vr.hasModified = file.modified != kNoTime;
            vr.modified = file.modified;
            vr.generation = file.generation;
            vr.frames = file.frames;
            vr.decodeBytes = file.decode_bytes;
            vr.alias = file.alias;
            rows_.push_back(std::move(vr));
            ++currentFileCount_;
        }
    } else {
        // Bounded global case-insensitive search across folders and files.
        const bool asciiQuery = isPureAscii(searchQuery_);
        const bool exactUtf8Query = !asciiQuery && isCaseInvariantQuery(searchQuery_);
        const QByteArray lowerAsciiQuery =
            asciiQuery ? searchQuery_.toLower().toLatin1() : QByteArray{};
        const QByteArray exactUtf8Bytes = exactUtf8Query ? searchQuery_.toUtf8() : QByteArray{};
        const std::string_view lowerNeedle(lowerAsciiQuery.constData(),
                                           static_cast<std::size_t>(lowerAsciiQuery.size()));
        const std::string_view exactUtf8Needle(exactUtf8Bytes.constData(),
                                               static_cast<std::size_t>(exactUtf8Bytes.size()));

        for (std::size_t i = 1; i < nodes_.size(); ++i) {
            const DirNode &node = nodes_[i];
            if (!node.archivePath.contains(searchQuery_, Qt::CaseInsensitive)) {
                continue;
            }
            if (rows_.size() >= kMaxSearchResults) {
                searchTruncated_ = true;
                break;
            }
            ViewRow vr;
            vr.isDirectory = true;
            vr.displayName = node.archivePath;
            vr.sortName = node.archivePath.toCaseFolded();
            vr.archivePath = node.archivePath;
            vr.size = node.recursiveBytes;
            vr.hasModified = node.hasLatestModified;
            vr.modified = node.latestModified;
            vr.directItems =
                static_cast<std::uint64_t>(node.childDirs.size() + node.fileIndices.size());
            vr.recursiveFiles = node.recursiveFiles;
            vr.recursiveDirs = node.recursiveDirs;
            rows_.push_back(std::move(vr));
            ++currentFolderCount_;
        }

        if (!searchTruncated_) {
            for (const auto &file : files_) {
                if (asciiQuery) {
                    if (!asciiContainsI(file.path, lowerNeedle)) {
                        continue;
                    }
                } else if (exactUtf8Query) {
                    if (file.path.find(exactUtf8Needle) == std::string::npos) {
                        continue;
                    }
                }
                const QString fullPath = normalizeArchiveDirPath(fromArchivePath(file.path));
                if (!asciiQuery && !exactUtf8Query &&
                    !fullPath.contains(searchQuery_, Qt::CaseInsensitive)) {
                    continue;
                }
                if (rows_.size() >= kMaxSearchResults) {
                    searchTruncated_ = true;
                    break;
                }
                ViewRow vr;
                vr.isDirectory = false;
                vr.displayName = fullPath;
                vr.sortName = fullPath.toCaseFolded();
                vr.archivePath = fullPath;
                vr.file = static_cast<std::size_t>(&file - files_.data());
                vr.size = file.size;
                vr.hasModified = file.modified != kNoTime;
                vr.modified = file.modified;
                vr.generation = file.generation;
                vr.frames = file.frames;
                vr.alias = file.alias;
                vr.decodeBytes = file.decode_bytes;
                rows_.push_back(std::move(vr));
                ++currentFileCount_;
            }
        }
    }

    endResetModel();
}

ArchiveSortProxyModel::ArchiveSortProxyModel(QObject *parent) : QSortFilterProxyModel(parent) {
    setSortRole(ArchiveBrowserModel::RoleSort);
}

bool ArchiveSortProxyModel::lessThan(const QModelIndex &sourceLeft,
                                     const QModelIndex &sourceRight) const {
    if (const auto *model = qobject_cast<const ArchiveBrowserModel *>(sourceModel());
        model != nullptr) {
        const int leftRow = sourceLeft.row();
        const int rightRow = sourceRight.row();
        const bool leftIsParent = model->isParentNavAt(leftRow);
        const bool rightIsParent = model->isParentNavAt(rightRow);
        if (leftIsParent != rightIsParent) {
            return sortOrder() == Qt::AscendingOrder ? leftIsParent : !leftIsParent;
        }
        const bool leftIsDir = model->isDirectoryAt(leftRow);
        const bool rightIsDir = model->isDirectoryAt(rightRow);
        if (leftIsDir != rightIsDir) {
            return sortOrder() == Qt::AscendingOrder ? leftIsDir : !leftIsDir;
        }
        return model->compareRowsForSort(leftRow, rightRow, sourceLeft.column()) < 0;
    }
    const bool leftIsParent = sourceLeft.data(ArchiveBrowserModel::RoleIsParentNav).toBool();
    const bool rightIsParent = sourceRight.data(ArchiveBrowserModel::RoleIsParentNav).toBool();
    if (leftIsParent != rightIsParent) {
        return sortOrder() == Qt::AscendingOrder ? leftIsParent : !leftIsParent;
    }
    const bool leftIsDir = sourceLeft.data(ArchiveBrowserModel::RoleIsDirectory).toBool();
    const bool rightIsDir = sourceRight.data(ArchiveBrowserModel::RoleIsDirectory).toBool();
    if (leftIsDir != rightIsDir) {
        return sortOrder() == Qt::AscendingOrder ? leftIsDir : !leftIsDir;
    }
    return QSortFilterProxyModel::lessThan(sourceLeft, sourceRight);
}

ArchiveGenerationsModel::ArchiveGenerationsModel(QObject *parent) : QAbstractTableModel(parent) {}

int ArchiveGenerationsModel::rowCount(const QModelIndex &parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(generations_.size());
}

int ArchiveGenerationsModel::columnCount(const QModelIndex &parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant ArchiveGenerationsModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= generations_.size() || index.column() < 0 ||
        index.column() >= ColumnCount) {
        return {};
    }

    const auto &gen = generations_[static_cast<std::size_t>(index.row())];

    if (role == RoleGenerationIndex) {
        return QVariant::fromValue(static_cast<quint32>(gen.index));
    }
    if (role == RoleFileCount) {
        return QVariant::fromValue(static_cast<quint64>(gen.files));
    }
    if (role == RoleFrameCount) {
        return QVariant::fromValue(static_cast<quint64>(gen.frames));
    }
    if (role == RoleRawBytes) {
        return QVariant::fromValue(static_cast<quint64>(gen.raw_bytes));
    }
    if (role == RoleSeedValue) {
        return QVariant::fromValue(static_cast<quint32>(gen.recipe_seed));
    }
    if (role == RoleRecipeText) {
        return fromArchivePath(gen.recipe);
    }

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case ColumnIndex:
            return QString::number(gen.index);
        case ColumnFiles:
            return QString::number(gen.files);
        case ColumnFrames:
            return QString::number(gen.frames);
        case ColumnRawBytes:
            return formatBytes(gen.raw_bytes);
        case ColumnSeed:
            return formatSeedHex(gen.recipe_seed);
        case ColumnRecipe:
            return fromArchivePath(gen.recipe);
        default:
            return {};
        }
    }

    if (role == Qt::TextAlignmentRole) {
        switch (index.column()) {
        case ColumnIndex:
        case ColumnFiles:
        case ColumnFrames:
        case ColumnRawBytes:
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        case ColumnSeed:
        case ColumnRecipe:
        default:
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        }
    }

    if (role == Qt::ToolTipRole) {
        switch (index.column()) {
        case ColumnIndex:
            return QStringLiteral("第 %1 代").arg(gen.index);
        case ColumnRawBytes:
            return formatBytesDetailed(gen.raw_bytes);
        case ColumnSeed:
            return formatSeedHex(gen.recipe_seed);
        case ColumnRecipe:
            return fromArchivePath(gen.recipe);
        default:
            return {};
        }
    }

    return {};
}

QVariant ArchiveGenerationsModel::headerData(int section, Qt::Orientation orientation,
                                             int role) const {
    if (orientation != Qt::Horizontal) {
        return {};
    }
    if (role == Qt::TextAlignmentRole) {
        switch (section) {
        case ColumnIndex:
        case ColumnFiles:
        case ColumnFrames:
        case ColumnRawBytes:
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        case ColumnSeed:
        case ColumnRecipe:
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        default:
            return {};
        }
    }
    if (role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
    case ColumnIndex:
        return QStringLiteral("代号");
    case ColumnFiles:
        return QStringLiteral("文件数");
    case ColumnFrames:
        return QStringLiteral("帧数");
    case ColumnRawBytes:
        return QStringLiteral("原始大小");
    case ColumnSeed:
        return QStringLiteral("规范 Seed");
    case ColumnRecipe:
        return QStringLiteral("配方");
    default:
        return {};
    }
}

void ArchiveGenerationsModel::setGenerations(
    std::vector<seedarc::experimental::GenerationDescription> generations) {
    beginResetModel();
    generations_ = std::move(generations);
    endResetModel();
}

void ArchiveGenerationsModel::clear() {
    beginResetModel();
    generations_.clear();
    endResetModel();
}

std::optional<seedarc::experimental::GenerationDescription>
ArchiveGenerationsModel::generationAt(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= generations_.size()) {
        return std::nullopt;
    }
    return generations_[static_cast<std::size_t>(row)];
}

} // namespace seedarc::gui
