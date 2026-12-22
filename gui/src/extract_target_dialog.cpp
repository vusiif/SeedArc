// SPDX-License-Identifier: GPL-3.0-or-later
#include "extract_target_dialog.hpp"

#include "form_fields.hpp"
#include "path_utils.hpp"
#include "shell_request.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>

namespace seedarc::gui {

namespace {

constexpr int kHeadingChars = 60;
constexpr int kMaxSuggestedSuffix = 200;

} // namespace

QString suggestExtractFolderName(const QString &parentDir, const QString &archivePath) {
    const QFileInfo archiveInfo(archivePath);
    QString baseName = archiveInfo.completeBaseName().trimmed();
    if (baseName.isEmpty()) {
        baseName = QStringLiteral("seedarc_output");
    }
    const QString baseCandidate = baseName + QStringLiteral("_extracted");
    const std::filesystem::path parentFs = toFsPath(parentDir);

    if (!fsPathExists(fromFsPath(parentFs / toFsPath(baseCandidate)))) {
        return baseCandidate;
    }
    for (int i = 2; i <= kMaxSuggestedSuffix; ++i) {
        const QString candidate = QStringLiteral("%1_%2").arg(baseCandidate).arg(i);
        if (!fsPathExists(fromFsPath(parentFs / toFsPath(candidate)))) {
            return candidate;
        }
    }
    return baseCandidate;
}

ExtractTargetDialog::ExtractTargetDialog(const QString &title, const QString &defaultParentDir,
                                         const QString &suggestedName, QWidget *parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("解压"));
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(metrics::kSpace6, metrics::kSpace4, metrics::kSpace6,
                               metrics::kSpace4);
    column->setSpacing(metrics::kSpace3);

    auto *heading = new QLabel(this);
    heading->setTextFormat(Qt::PlainText);
    heading->setProperty("role", QStringLiteral("cardTitle"));
    heading->ensurePolished();
    const int widest = heading->fontMetrics().averageCharWidth() * kHeadingChars;
    heading->setText(heading->fontMetrics().elidedText(title, Qt::ElideMiddle, widest));
    heading->setToolTip(plainToolTip(title));
    column->addWidget(heading);

    name_ = new QLineEdit(suggestedName, this);
    name_->setAccessibleName(QStringLiteral("文件夹名称"));
    column->addLayout(makeFieldGroup(QStringLiteral("文件夹名称"), name_, this));

    auto *row = new QWidget(this);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(metrics::kSpace2);
    parent_ = new ElidedPathEdit(row);
    parent_->setText(QDir::toNativeSeparators(defaultParentDir));
    parent_->setAccessibleName(QStringLiteral("保存到"));
    auto *browse = new QPushButton(QStringLiteral("更改…"), row);
    browse->setAutoDefault(false);
    rowLayout->addWidget(parent_, 1);
    rowLayout->addWidget(browse);
    column->addLayout(makeFieldGroup(QStringLiteral("保存到"), row, this));

    hint_ = addHint(column, this);
    column->addStretch(1);
    auto *buttons = new QHBoxLayout();
    auto *cancel = new QPushButton(QStringLiteral("取消"), this);
    cancel->setAutoDefault(false);
    start_ = new QPushButton(QStringLiteral("开始解压"), this);
    start_->setProperty("variant", QStringLiteral("primary"));
    start_->setDefault(true);
    buttons->addStretch(1);
    buttons->addWidget(cancel);
    buttons->addWidget(start_);
    column->addLayout(buttons);

    connect(browse, &QPushButton::clicked, this, [this]() {
        const QString chosen = QFileDialog::getExistingDirectory(this, QStringLiteral("保存到"),
                                                                 parent_->text().trimmed());
        if (!chosen.isEmpty()) {
            parent_->setText(QDir::toNativeSeparators(chosen));
        }
    });
    for (QLineEdit *edit : {name_, parent_}) {
        connect(edit, &QLineEdit::textChanged, this, &ExtractTargetDialog::refresh);
    }
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(start_, &QPushButton::clicked, this, &QDialog::accept);

    configureLineEditClearIcon(name_, activeThemeTokens());
    setMinimumWidth(widest + 2 * metrics::kSpace6);
    resize(minimumWidth(), 0);
    refresh();
    name_->setFocus();
    name_->selectAll();
}

void ExtractTargetDialog::refresh() {
    const QString name = name_->text().trimmed();
    const QFileInfo folder(QDir::fromNativeSeparators(parent_->text().trimmed()));
    const bool noFolder = !folder.isAbsolute() || !fsPathIsDirectory(folder.filePath());
    const bool badName = !name.isEmpty() && !isValidNewFileName(name);
    markInvalid(name_, badName);
    markInvalid(parent_, noFolder);

    target_.clear();
    QString text;
    if (name.isEmpty()) {
        text = QStringLiteral("请填写文件夹名称。");
    } else if (badName) {
        text = QStringLiteral("这个名称不能用。名称里不能有 \\ / : * ? \" < > |，不能以句点结尾，"
                              "也不能是 CON、NUL 这类系统保留的名字。");
    } else if (noFolder) {
        text = QStringLiteral("找不到要保存到的文件夹。");
    } else {
        target_ = freeOutputPath({folder.filePath(), name}, {});
        const QString free = fromFsPath(toFsPath(target_).filename());
        if (target_.isEmpty()) {
            text = QStringLiteral("同名的文件夹太多了，请换一个名称。");
        } else if (free != name) {
            text = QStringLiteral("已经有同名的，会解压到“%1”。").arg(free);
        }
    }
    setHint(hint_, text, target_.isEmpty() && !name.isEmpty());
    start_->setEnabled(!target_.isEmpty());
    // A hint of two lines needs more room than the window has.
    layout()->activate();
    const int wide = std::max(width(), minimumWidth());
    resize(wide, std::max(height(), layout()->totalHeightForWidth(wide)));
}

void ExtractTargetDialog::accept() {
    refresh(); // the folder may have changed since
    if (!target_.isEmpty()) {
        QDialog::accept();
    }
}

} // namespace seedarc::gui
