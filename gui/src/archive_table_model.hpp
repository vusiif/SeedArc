// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "seedarc/solid_archive.hpp"

#include <QAbstractTableModel>
#include <QString>
#include <QVariant>

#include <vector>

namespace seedarc::gui {

class ArchiveTableModel : public QAbstractTableModel {
    Q_OBJECT

  public:
    enum Column : int {
        ColumnPath = 0,
        ColumnSize = 1,
        ColumnModified = 2,
        ColumnGeneration = 3,
        ColumnFrames = 4,
        ColumnAlias = 5,
        ColumnCount = 6,
    };

    explicit ArchiveTableModel(QObject *parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index,
                                int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

    void setFiles(std::vector<seedarc::experimental::ListedFile> files);
    void clear();

    [[nodiscard]] QString archivePathAt(int sourceRow) const;
    [[nodiscard]] const seedarc::experimental::ListedFile *fileAt(int sourceRow) const noexcept;

  private:
    std::vector<seedarc::experimental::ListedFile> files_;
};

} // namespace seedarc::gui
