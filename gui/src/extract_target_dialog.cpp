// SPDX-License-Identifier: GPL-3.0-or-later
#include "extract_target_dialog.hpp"

#include "path_utils.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QLatin1StringView>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <filesystem>
#include <system_error>

namespace seedarc::gui {

namespace {

constexpr int kExtractDialogMinWidth = 540;
constexpr int kMaxSuggestedSuffix = 200;

bool fsEntryExists(const std::filesystem::path &path) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    return !ec && std::filesystem::exists(status);
}

bool isValidNewFolderName(const QString &name) {
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")) {
        return false;
    }
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) ||
        name.contains(QLatin1Char(':'))) {
        return false;
    }
    return true;
}

} // namespace

QString suggestExtractFolderName(const QString &parentDir, const QString &archivePath) {
    const QFileInfo archiveInfo(archivePath);
    QString baseName = archiveInfo.completeBaseName().trimmed();
    if (baseName.isEmpty()) {
        baseName = QStringLiteral("seedarc_output");
    }
    const QString baseCandidate = baseName + QStringLiteral("_extracted");
    const std::filesystem::path parentFs = toFsPath(parentDir);

    if (!fsEntryExists(parentFs / toFsPath(baseCandidate))) {
        return baseCandidate;
    }
    for (int i = 2; i <= kMaxSuggestedSuffix; ++i) {
        const QString candidate = QStringLiteral("%1_%2").arg(baseCandidate).arg(i);
        if (!fsEntryExists(parentFs / toFsPath(candidate))) {
            return candidate;
        }
    }
    return baseCandidate;
}

ExtractTargetDialog::ExtractTargetDialog(const QString &title, const QString &defaultParentDir,
                                         const QString &suggestedName, QWidget *parent)
    : QDialog(parent) {
    setWindowTitle(title);
    setMinimumWidth(kExtractDialogMinWidth);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(16, 16, 16, 16);
    rootLayout->setSpacing(12);

    auto *hintLabel = new QLabel(
        QStringLiteral("为保证安全，SeedArc 只会解压到尚不存在的新目录，绝不覆盖已有文件。"), this);
    hintLabel->setProperty("role", QStringLiteral("secondary"));
    hintLabel->setWordWrap(true);
    rootLayout->addWidget(hintLabel);

    auto *formGrid = new QGridLayout();
    formGrid->setHorizontalSpacing(8);
    formGrid->setVerticalSpacing(8);
    formGrid->setColumnStretch(1, 1);

    auto *parentLabel = new QLabel(QStringLiteral("上级目录："), this);
    parentEdit_ = new QLineEdit(QDir::toNativeSeparators(defaultParentDir), this);
    parentEdit_->setFont(monoFont());
    parentEdit_->setPlaceholderText(QStringLiteral("选择已存在的上级目录…"));
    parentEdit_->setAccessibleName(QStringLiteral("解压上级目录"));
    parentLabel->setBuddy(parentEdit_);
    auto *browseParentButton = new QPushButton(QStringLiteral("浏览…"), this);

    auto *folderLabel = new QLabel(QStringLiteral("新建目录名："), this);
    folderNameEdit_ = new QLineEdit(suggestedName, this);
    folderNameEdit_->setFont(monoFont());
    folderNameEdit_->setPlaceholderText(QStringLiteral("输入新的目标文件夹名称…"));
    folderNameEdit_->setAccessibleName(QStringLiteral("新建解压目标目录名"));
    folderLabel->setBuddy(folderNameEdit_);

    auto *previewTitle = new QLabel(QStringLiteral("目标路径："), this);
    previewLabel_ = makeRecipeLineLabel(this);

    formGrid->addWidget(parentLabel, 0, 0);
    formGrid->addWidget(parentEdit_, 0, 1);
    formGrid->addWidget(browseParentButton, 0, 2);
    formGrid->addWidget(folderLabel, 1, 0);
    formGrid->addWidget(folderNameEdit_, 1, 1, 1, 2);
    formGrid->addWidget(previewTitle, 2, 0, Qt::AlignTop);
    formGrid->addWidget(previewLabel_, 2, 1, 1, 2);
    rootLayout->addLayout(formGrid);

    validationLabel_ = new QLabel(this);
    validationLabel_->setWordWrap(true);
    rootLayout->addWidget(validationLabel_);

    auto *buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto *okBtn = buttonBox->button(QDialogButtonBox::Ok);
    okBtn->setText(QStringLiteral("开始解压"));
    okBtn->setProperty("variant", QStringLiteral("primary"));
    repolish(okBtn);
    buttonBox->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    rootLayout->addWidget(buttonBox);

    connect(browseParentButton, &QPushButton::clicked, this, [this]() {
        const QString startDir =
            parentEdit_->text().trimmed().isEmpty() ? QDir::homePath() : parentEdit_->text();
        const QString chosen =
            QFileDialog::getExistingDirectory(this, QStringLiteral("选择上级目录"), startDir);
        if (!chosen.isEmpty()) {
            parentEdit_->setText(QDir::toNativeSeparators(chosen));
        }
    });
    connect(parentEdit_, &QLineEdit::textChanged, this, [this]() { updatePreviewAndValidation(); });
    connect(folderNameEdit_, &QLineEdit::textChanged, this,
            [this]() { updatePreviewAndValidation(); });
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttonBox, &QDialogButtonBox::accepted, this, [this]() { validateAndAccept(); });

    setTabOrder(parentEdit_, browseParentButton);
    setTabOrder(browseParentButton, folderNameEdit_);
    setTabOrder(folderNameEdit_, buttonBox);

    folderNameEdit_->setFocus();
    folderNameEdit_->selectAll();
    updatePreviewAndValidation();
}

QString ExtractTargetDialog::composeTargetPath() const {
    const QString parentText = parentEdit_->text().trimmed();
    const QString folderName = folderNameEdit_->text().trimmed();
    if (parentText.isEmpty() || folderName.isEmpty()) {
        return {};
    }
    const std::filesystem::path fullPath = toFsPath(parentText) / toFsPath(folderName);
    return QDir::toNativeSeparators(fromFsPath(fullPath));
}

void ExtractTargetDialog::setValidation(const QString &text, const char *role, bool folderInvalid) {
    validationLabel_->setText(text);
    validationLabel_->setProperty("role", QLatin1StringView(role));
    repolish(validationLabel_);
    folderNameEdit_->setProperty("invalid", folderInvalid);
    repolish(folderNameEdit_);
}

void ExtractTargetDialog::updatePreviewAndValidation() {
    const QString parentText = parentEdit_->text().trimmed();
    const QString folderName = folderNameEdit_->text().trimmed();
    const QString composed = composeTargetPath();
    previewLabel_->setText(composed.isEmpty() ? QStringLiteral("—") : composed);

    if (parentText.isEmpty() || !fsPathIsDirectory(parentText)) {
        setValidation(QStringLiteral("请选择一个已存在的上级目录。"), "warnHint", false);
        return;
    }
    if (!isValidNewFolderName(folderName)) {
        setValidation(QStringLiteral("请输入合法的新目录名（不能包含路径分隔符或为 . / ..）。"),
                      "warnHint", true);
        return;
    }
    if (fsPathExists(composed)) {
        setValidation(QStringLiteral("目标目录已存在，为防止覆盖请修改目录名。"), "errorHint",
                      true);
        return;
    }
    setValidation(QStringLiteral("路径可用，将创建该新目录并安全解压。"), "secondary", false);
}

void ExtractTargetDialog::validateAndAccept() {
    const QString parentText = parentEdit_->text().trimmed();
    const QString folderName = folderNameEdit_->text().trimmed();
    if (parentText.isEmpty() || !fsPathIsDirectory(parentText)) {
        QMessageBox::warning(this, QStringLiteral("上级目录无效"),
                             QStringLiteral("请选择一个已存在的上级目录。"));
        parentEdit_->setFocus();
        return;
    }
    if (!isValidNewFolderName(folderName)) {
        QMessageBox::warning(
            this, QStringLiteral("目录名称无效"),
            QStringLiteral("请输入合法的新目录名（不能为空，也不能包含 /、\\、: 或 . / ..）。"));
        folderNameEdit_->setFocus();
        return;
    }
    const QString composed = composeTargetPath();
    if (fsPathExists(composed)) {
        QMessageBox::warning(
            this, QStringLiteral("目标目录已存在"),
            QStringLiteral(
                "目标目录已存在：\n%1\n\nSeedArc 不会覆盖已有目录，请更换一个新的目录名称。")
                .arg(composed));
        folderNameEdit_->setFocus();
        folderNameEdit_->selectAll();
        updatePreviewAndValidation();
        return;
    }
    targetPath_ = composed;
    accept();
}

} // namespace seedarc::gui
