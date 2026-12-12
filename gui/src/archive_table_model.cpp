// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive_table_model.hpp"

#include "path_utils.hpp"

#include <cstddef>
#include <utility>

namespace seedarc::gui {

ArchiveTableModel::ArchiveTableModel(QObject *parent) : QAbstractTableModel(parent) {}

int ArchiveTableModel::rowCount(const QModelIndex &parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(files_.size());
}

int ArchiveTableModel::columnCount(const QModelIndex &parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant ArchiveTableModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= files_.size() || index.column() < 0 ||
        index.column() >= ColumnCount) {
        return {};
    }

    const auto &file = files_[static_cast<std::size_t>(index.row())];

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case ColumnPath:
            return fromArchivePath(file.path);
        case ColumnSize:
            return formatBytes(file.size);
        case ColumnModified:
            return formatTimestampNs(file.modified);
        case ColumnGeneration:
            return QString::number(file.generation);
        case ColumnFrames:
            return QString::number(file.frames);
        case ColumnAlias:
            return file.alias ? QStringLiteral("是") : QStringLiteral("否");
        default:
            return {};
        }
    }

    if (role == Qt::UserRole) {
        switch (index.column()) {
        case ColumnPath:
            return fromArchivePath(file.path);
        case ColumnSize:
            return QVariant::fromValue(static_cast<quint64>(file.size));
        case ColumnModified:
            return QVariant::fromValue(static_cast<qint64>(file.modified));
        case ColumnGeneration:
            return QVariant::fromValue(static_cast<quint32>(file.generation));
        case ColumnFrames:
            return QVariant::fromValue(static_cast<quint32>(file.frames));
        case ColumnAlias:
            return file.alias;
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
        switch (index.column()) {
        case ColumnPath:
            return fromArchivePath(file.path);
        case ColumnSize:
            return formatBytesDetailed(file.size);
        default:
            return {};
        }
    }

    return {};
}

QVariant ArchiveTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal) {
        return {};
    }
    switch (section) {
    case ColumnPath:
        return QStringLiteral("路径");
    case ColumnSize:
        return QStringLiteral("大小");
    case ColumnModified:
        return QStringLiteral("修改时间 (UTC)");
    case ColumnGeneration:
        return QStringLiteral("代");
    case ColumnFrames:
        return QStringLiteral("帧数");
    case ColumnAlias:
        return QStringLiteral("别名");
    default:
        return {};
    }
}

void ArchiveTableModel::setFiles(std::vector<seedarc::experimental::ListedFile> files) {
    beginResetModel();
    files_ = std::move(files);
    endResetModel();
}

void ArchiveTableModel::clear() {
    if (files_.empty()) {
        return;
    }
    beginResetModel();
    files_.clear();
    endResetModel();
}

QString ArchiveTableModel::archivePathAt(int sourceRow) const {
    const auto *file = fileAt(sourceRow);
    if (file == nullptr) {
        return {};
    }
    return fromArchivePath(file->path);
}

const seedarc::experimental::ListedFile *ArchiveTableModel::fileAt(int sourceRow) const noexcept {
    if (sourceRow < 0 || static_cast<std::size_t>(sourceRow) >= files_.size()) {
        return nullptr;
    }
    return &files_[static_cast<std::size_t>(sourceRow)];
}

} // namespace seedarc::gui
