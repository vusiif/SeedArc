// SPDX-License-Identifier: GPL-3.0-or-later
#include "extract_target_dialog.hpp"

#include "path_utils.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLatin1StringView>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <array>
#include <filesystem>

namespace seedarc::gui {

namespace {

constexpr int kExtractDialogMinWidth = 540;
constexpr int kMaxSuggestedSuffix = 200;

bool isWindowsReservedDeviceName(const QString &name) {
    const qsizetype dotPos = name.indexOf(QLatin1Char('.'));
    const QString stem = (dotPos >= 0 ? name.left(dotPos) : name).trimmed().toUpper();
    static constexpr std::array<QLatin1StringView, 22> kReserved{
        QLatin1StringView("CON"),  QLatin1StringView("PRN"),  QLatin1StringView("AUX"),
        QLatin1StringView("NUL"),  QLatin1StringView("COM1"), QLatin1StringView("COM2"),
        QLatin1StringView("COM3"), QLatin1StringView("COM4"), QLatin1StringView("COM5"),
        QLatin1StringView("COM6"), QLatin1StringView("COM7"), QLatin1StringView("COM8"),
        QLatin1StringView("COM9"), QLatin1StringView("LPT1"), QLatin1StringView("LPT2"),
        QLatin1StringView("LPT3"), QLatin1StringView("LPT4"), QLatin1StringView("LPT5"),
        QLatin1StringView("LPT6"), QLatin1StringView("LPT7"), QLatin1StringView("LPT8"),
        QLatin1StringView("LPT9"),
    };
    for (const QLatin1StringView reserved : kReserved) {
        if (stem == reserved) {
            return true;
        }
    }
    return false;
}

bool isValidNewFolderName(const QString &name) {
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")) {
        return false;
    }
    if (name.endsWith(QLatin1Char('.')) || name.back().isSpace()) {
        return false;
    }
    for (const QChar ch : name) {
        const char16_t u = ch.unicode();
        if (u < 0x20U || u == u'<' || u == u'>' || u == u':' || u == u'"' || u == u'/' ||
            u == u'\\' || u == u'|' || u == u'?' || u == u'*') {
            return false;
        }
    }
    if (isWindowsReservedDeviceName(name)) {
        return false;
    }
    return true;
}

void showThemedWarning(QWidget *parent, const QString &title, const QString &text) {
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    styleThemedMessageBox(&box, box.button(QMessageBox::Ok));
    box.exec();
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
    setWindowTitle(title);
    setWindowIcon(makeAppIcon());
    setMinimumWidth(kExtractDialogMinWidth);

    const ThemeTokens &tokens = activeThemeTokens();

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                                   metrics::kSpace4);
    rootLayout->setSpacing(metrics::kSpace3);

    auto *hintLabel = new QLabel(this);
    hintLabel->setProperty("role", QStringLiteral("secondary"));
    hintLabel->setWordWrap(true);
    setProseText(
        hintLabel,
        QStringLiteral("为保证安全，SeedArc 只会解压到尚不存在的新目录，绝不覆盖已有文件。"));
    rootLayout->addWidget(hintLabel);

    parentEdit_ = new QLineEdit(QDir::toNativeSeparators(defaultParentDir), this);
    parentEdit_->setFont(monoFont());
    parentEdit_->setPlaceholderText(QStringLiteral("选择已存在的上级目录…"));
    parentEdit_->setAccessibleName(QStringLiteral("解压上级目录"));
    configureLineEditClearIcon(parentEdit_, tokens);
    auto *browseParentButton = new QPushButton(QStringLiteral("浏览…"), this);

    auto *parentGroup = new QVBoxLayout();
    parentGroup->setContentsMargins(0, 0, 0, 0);
    parentGroup->setSpacing(metrics::kSpace1);
    parentGroup->addWidget(makeFieldLabel(QStringLiteral("上级目录"), this, parentEdit_));

    auto *parentRow = new QHBoxLayout();
    parentRow->setContentsMargins(0, 0, 0, 0);
    parentRow->setSpacing(metrics::kSpace2);
    parentRow->addWidget(parentEdit_, 1);
    parentRow->addWidget(browseParentButton, 0);
    parentGroup->addLayout(parentRow);
    rootLayout->addLayout(parentGroup);

    folderNameEdit_ = new QLineEdit(suggestedName, this);
    folderNameEdit_->setFont(monoFont());
    folderNameEdit_->setPlaceholderText(QStringLiteral("输入新的目标文件夹名称…"));
    folderNameEdit_->setAccessibleName(QStringLiteral("新建解压目标目录名"));
    configureLineEditClearIcon(folderNameEdit_, tokens);
    rootLayout->addLayout(makeFieldGroup(QStringLiteral("解压目录名"), folderNameEdit_, this));

    previewLabel_ = makeRecipeLineLabel(this);
    previewLabel_->setTextFormat(Qt::PlainText);
    rootLayout->addLayout(makeFieldGroup(QStringLiteral("最终解压路径"), previewLabel_, this));

    validationLabel_ = new QLabel(this);
    validationLabel_->setTextFormat(Qt::PlainText);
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
        setValidation(
            QStringLiteral(
                "请输入合法的新目录名（不能包含非法字符、尾随句点或 Windows 保留设备名）。"),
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
        showThemedWarning(this, QStringLiteral("上级目录无效"),
                          QStringLiteral("请选择一个已存在的上级目录。"));
        parentEdit_->setFocus();
        return;
    }
    if (!isValidNewFolderName(folderName)) {
        showThemedWarning(
            this, QStringLiteral("目录名称无效"),
            QStringLiteral("请输入合法的新目录名（不能为空，不能包含 / \\ : * ? \" < > | "
                           "或控制字符，不能以句点结尾，也不能使用 . / .. 或 Windows 保留名）。"));
        folderNameEdit_->setFocus();
        return;
    }
    const QString composed = composeTargetPath();
    if (fsPathExists(composed)) {
        showThemedWarning(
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
