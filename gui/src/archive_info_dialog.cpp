// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive_info_dialog.hpp"

#include "path_utils.hpp"
#include "theme.hpp"

#include <QClipboard>
#include <QFileInfo>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace seedarc::gui {

namespace {

constexpr int kValueWidth = 300;

QString tierOf(const std::string &recipe) {
    for (const auto &tier : seedarc::experimental::tiers()) {
        if (tier.recipe == recipe) {
            return tierDisplayName(tier.name);
        }
    }
    return QStringLiteral("自定义");
}

} // namespace

ArchiveInfo archiveInfo(const seedarc::experimental::ArchiveDescription &description) {
    ArchiveInfo info;
    info.rows = {
        {QStringLiteral("原大小"), formatBytesDetailed(description.expanded_bytes)},
        {QStringLiteral("压缩后"), formatBytesDetailed(description.archive_bytes)},
        {QStringLiteral("节省"),
         formatSavedPercent(description.archive_bytes, description.expanded_bytes)},
        {QStringLiteral("文件"), QStringLiteral("%1 个").arg(description.files)},
    };
    if (description.alias_files > 0) {
        info.rows += {QStringLiteral("内容重复"),
                      QStringLiteral("%1 个，只存一份").arg(description.alias_files)};
    }
    info.rows += {QStringLiteral("压缩程度"), tierOf(description.recipe)};
    if (description.generations.size() > 1) {
        info.rows += {QStringLiteral("添加过"),
                      QStringLiteral("%1 次").arg(description.generations.size() - 1)};
    }
    info.rows += {QStringLiteral("格式"),
                  QStringLiteral("SeedArc 第 %1 版").arg(description.format_version)};
    info.rows += {QStringLiteral("配方"), fromArchivePath(description.recipe)};
    info.recipe = fromArchivePath(description.recipe);
    info.additions = description.generations.size();
    info.archiveBytes = description.archive_bytes;
    info.expandedBytes = description.expanded_bytes;
    info.seed = formatSeedHex(description.recipe_seed);
    info.rows += {QStringLiteral("Seed"), info.seed};
    return info;
}

ArchiveInfo foreignArchiveInfo(const seedarc::experimental::ForeignLayers &layers,
                               const ForeignView &view, std::uint64_t archiveBytes) {
    using seedarc::experimental::foreign_format_name;
    ArchiveInfo info;
    QString format = QString::fromUtf8(foreign_format_name(layers.outer).data());
    if (layers.inner) {
        format.prepend(QString::fromUtf8(foreign_format_name(*layers.inner).data()) +
                       QLatin1Char('.'));
    }
    info.rows = {{QStringLiteral("格式"), format}};
    if (view.allSizesKnown) {
        info.rows += {QStringLiteral("原大小"), formatBytesDetailed(view.bytes)};
    }
    info.rows += {QStringLiteral("压缩后"), formatBytesDetailed(archiveBytes)};
    info.rows += {QStringLiteral("文件"), QStringLiteral("%1 个").arg(view.files)};
    if (view.encrypted > 0) {
        info.rows += {QStringLiteral("已加密"), QStringLiteral("%1 项").arg(view.encrypted)};
    }
    if (view.skipped > 0) {
        info.rows +=
            {QStringLiteral("链接或特殊项"), QStringLiteral("%1 个，解压时跳过").arg(view.skipped)};
    }
    return info;
}

ArchiveInfoDialog::ArchiveInfoDialog(const QString &archivePath, const ArchiveInfo &info,
                                     QWidget *parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("压缩包信息"));
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(metrics::kSpace6, metrics::kSpace4, metrics::kSpace6,
                               metrics::kSpace4);
    column->setSpacing(metrics::kSpace4);
    auto *name = new QLabel(this);
    name->setTextFormat(Qt::PlainText);
    name->setProperty("role", QStringLiteral("archiveName"));
    name->setWordWrap(true);
    name->setText(QFileInfo(archivePath).fileName());
    column->addWidget(name);

    auto *grid = new QGridLayout();
    grid->setHorizontalSpacing(metrics::kSpace6);
    grid->setVerticalSpacing(metrics::kSpace2);
    grid->setColumnStretch(1, 1);
    int row = 0;
    for (const auto &[key, value] : info.rows) {
        auto *keyLabel = new QLabel(key, this);
        keyLabel->setProperty("role", QStringLiteral("muted"));
        auto *valueLabel = new QLabel(this);
        valueLabel->setTextFormat(Qt::PlainText);
        valueLabel->setText(value);
        valueLabel->setWordWrap(true);
        valueLabel->setMinimumWidth(kValueWidth);
        valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                            Qt::TextSelectableByKeyboard);
        valueLabel->setAccessibleName(key + QLatin1Char(' ') + value);
        grid->addWidget(keyLabel, row, 0, Qt::AlignTop);
        grid->addWidget(valueLabel, row, 1);
        ++row;
    }
    column->addLayout(grid);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    if (!info.seed.isEmpty()) {
        auto *copy = new QPushButton(QStringLiteral("复制 Seed"), this);
        copy->setAutoDefault(false);
        connect(copy, &QPushButton::clicked, this, [copy, seed = info.seed]() {
            QGuiApplication::clipboard()->setText(seed);
            copy->setText(QStringLiteral("已复制"));
        });
        buttons->addWidget(copy);
    }
    auto *close = new QPushButton(QStringLiteral("关闭"), this);
    close->setProperty("variant", QStringLiteral("primary"));
    close->setDefault(true);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(close);
    column->addLayout(buttons);
}

} // namespace seedarc::gui
