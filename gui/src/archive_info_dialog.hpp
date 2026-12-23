// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// 压缩包信息: the numbers of an open archive, and for a .sarc its Seed and recipe.

#include "foreign_listing.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/solid_archive.hpp"

#include <QDialog>
#include <QList>
#include <QString>

#include <cstdint>
#include <utility>

namespace seedarc::gui {

struct ArchiveInfo {
    QList<std::pair<QString, QString>> rows; // name, value
    QString seed;                            // empty for an archive of another program
    // Of a .sarc; the recipe of the last addition.
    QString recipe;
    std::size_t additions = 0;
    std::uint64_t archiveBytes = 0;
    std::uint64_t expandedBytes = 0;
};

[[nodiscard]] ArchiveInfo archiveInfo(const seedarc::experimental::ArchiveDescription &description);
[[nodiscard]] ArchiveInfo foreignArchiveInfo(const seedarc::experimental::ForeignLayers &layers,
                                             const ForeignView &view, std::uint64_t archiveBytes);

class ArchiveInfoDialog final : public QDialog {
    Q_OBJECT

  public:
    ArchiveInfoDialog(const QString &archivePath, const ArchiveInfo &info,
                      QWidget *parent = nullptr);
};

} // namespace seedarc::gui
