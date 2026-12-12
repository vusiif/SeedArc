// SPDX-License-Identifier: GPL-3.0-or-later
#include "main_window.hpp"

#include <QAbstractItemView>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPalette>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <system_error>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kSpacingSm = 8;
constexpr int kSpacingMd = 12;
constexpr int kSpacingLg = 16;

constexpr int kDefaultWindowWidth = 980;
constexpr int kDefaultWindowHeight = 740;
constexpr int kMinWindowWidth = 760;
constexpr int kMinWindowHeight = 580;

constexpr int kProgressScale = 1000;
constexpr int kElapsedTimerIntervalMs = 1000;
constexpr int kDetailEditHeight = 84;
constexpr int kActionButtonMinWidth = 92;
constexpr int kPrimaryButtonMinWidth = 116;

constexpr int kColSizeWidth = 104;
constexpr int kColModifiedWidth = 156;
constexpr int kColGenerationWidth = 56;
constexpr int kColFramesWidth = 64;
constexpr int kColAliasWidth = 60;

constexpr int kExtractDialogMinWidth = 540;
constexpr int kMaxSuggestedSuffix = 200;

QString formatRatioPercent(std::uint64_t compressedBytes, std::uint64_t originalBytes) {
    if (originalBytes == 0) {
        return QStringLiteral("—");
    }
    const double pct =
        (static_cast<double>(compressedBytes) / static_cast<double>(originalBytes)) * 100.0;
    return QStringLiteral("%1%").arg(QString::number(pct, 'f', 2));
}

QString formatElapsedSeconds(qint64 totalSeconds) {
    const qint64 clamped = std::max<qint64>(0, totalSeconds);
    const qint64 hours = clamped / 3600;
    const qint64 minutes = (clamped % 3600) / 60;
    const qint64 seconds = clamped % 60;
    if (hours > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hours, 2, 10, QLatin1Char('0'))
            .arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(seconds, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'));
}

QString operationDisplayName(OperationKind kind) {
    switch (kind) {
    case OperationKind::Pack:
        return QStringLiteral("压缩目录");
    case OperationKind::Extract:
        return QStringLiteral("解压归档");
    case OperationKind::Verify:
        return QStringLiteral("校验归档");
    case OperationKind::Inspect:
        return QStringLiteral("读取归档列表");
    case OperationKind::None:
        break;
    }
    return QStringLiteral("当前操作");
}

QString formatRecipeWithTier(std::string_view canonicalRecipe) {
    const QString recipeText = fromArchivePath(canonicalRecipe);
    for (const auto &tier : seedarc::experimental::tiers()) {
        if (tier.recipe == canonicalRecipe) {
            return QStringLiteral("%1 — %2").arg(tierDisplayName(tier.name), recipeText);
        }
    }
    return recipeText;
}

QString ensureSarcExtension(QString path) {
    path = path.trimmed();
    if (path.isEmpty()) {
        return path;
    }
    if (!path.endsWith(QStringLiteral(".sarc"), Qt::CaseInsensitive)) {
        path.append(QStringLiteral(".sarc"));
    }
    return path;
}

bool fsEntryExists(const std::filesystem::path &path) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    return !ec && std::filesystem::exists(status);
}

bool fsPathExists(const QString &path) { return fsEntryExists(toFsPath(path)); }

bool fsPathIsDirectory(const QString &path) {
    std::error_code ec;
    const bool isDir = std::filesystem::is_directory(toFsPath(path), ec);
    return !ec && isDir;
}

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

QLabel *makeValueLabel(QWidget *parent, bool monospace = false) {
    auto *label = new QLabel(QStringLiteral("—"), parent);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    label->setWordWrap(true);
    if (monospace) {
        label->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    }
    return label;
}

QLabel *makeFieldTitleLabel(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setAlignment(Qt::AlignRight | Qt::AlignTop);
    label->setStyleSheet(QStringLiteral("color: palette(placeholder-text);"));
    return label;
}

QString statusToneColor(bool darkTheme, int toneIndex) {
    // 0 = Running, 1 = Success, 2 = Warning, 3 = Error
    if (darkTheme) {
        switch (toneIndex) {
        case 0:
            return QStringLiteral("#60a5fa");
        case 1:
            return QStringLiteral("#4ade80");
        case 2:
            return QStringLiteral("#fbbf24");
        case 3:
            return QStringLiteral("#f87171");
        default:
            return {};
        }
    }
    switch (toneIndex) {
    case 0:
        return QStringLiteral("#1d4ed8");
    case 1:
        return QStringLiteral("#15803d");
    case 2:
        return QStringLiteral("#b45309");
    case 3:
        return QStringLiteral("#b91c1c");
    default:
        return {};
    }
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

class ExtractTargetDialog final : public QDialog {
  public:
    ExtractTargetDialog(const QString &title, const QString &defaultParentDir,
                        const QString &suggestedName, QWidget *parent)
        : QDialog(parent) {
        setWindowTitle(title);
        setMinimumWidth(kExtractDialogMinWidth);

        auto *rootLayout = new QVBoxLayout(this);
        rootLayout->setContentsMargins(kSpacingLg, kSpacingLg, kSpacingLg, kSpacingLg);
        rootLayout->setSpacing(kSpacingMd);

        auto *hintLabel = new QLabel(
            QStringLiteral("为保证安全，SeedArc 只会解压到尚不存在的新目录，绝不覆盖已有文件。"),
            this);
        hintLabel->setWordWrap(true);
        rootLayout->addWidget(hintLabel);

        auto *formGrid = new QGridLayout();
        formGrid->setHorizontalSpacing(kSpacingSm);
        formGrid->setVerticalSpacing(kSpacingSm);
        formGrid->setColumnStretch(1, 1);

        auto *parentLabel = new QLabel(QStringLiteral("上级目录："), this);
        parentEdit_ = new QLineEdit(QDir::toNativeSeparators(defaultParentDir), this);
        parentEdit_->setPlaceholderText(QStringLiteral("选择已存在的上级目录…"));
        parentLabel->setBuddy(parentEdit_);
        auto *browseParentButton = new QPushButton(QStringLiteral("浏览…"), this);

        auto *folderLabel = new QLabel(QStringLiteral("新建目录名："), this);
        folderNameEdit_ = new QLineEdit(suggestedName, this);
        folderNameEdit_->setPlaceholderText(QStringLiteral("输入新的目标文件夹名称…"));
        folderLabel->setBuddy(folderNameEdit_);

        auto *previewTitle = new QLabel(QStringLiteral("目标路径："), this);
        previewLabel_ = makeValueLabel(this);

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

        auto *buttonBox =
            new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        buttonBox->button(QDialogButtonBox::Ok)->setText(QStringLiteral("开始解压"));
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
        connect(parentEdit_, &QLineEdit::textChanged, this,
                [this]() { updatePreviewAndValidation(); });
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

    [[nodiscard]] QString targetDirectory() const { return targetPath_; }

  private:
    [[nodiscard]] QString composeTargetPath() const {
        const QString parentText = parentEdit_->text().trimmed();
        const QString folderName = folderNameEdit_->text().trimmed();
        if (parentText.isEmpty() || folderName.isEmpty()) {
            return {};
        }
        const std::filesystem::path fullPath = toFsPath(parentText) / toFsPath(folderName);
        return QDir::toNativeSeparators(fromFsPath(fullPath));
    }

    void updatePreviewAndValidation() {
        const QString parentText = parentEdit_->text().trimmed();
        const QString folderName = folderNameEdit_->text().trimmed();
        const QString composed = composeTargetPath();
        previewLabel_->setText(composed.isEmpty() ? QStringLiteral("—") : composed);

        const bool darkTheme = palette().color(QPalette::Window).lightness() < 128;

        if (parentText.isEmpty() || !fsPathIsDirectory(parentText)) {
            validationLabel_->setStyleSheet(
                QStringLiteral("color: %1;").arg(statusToneColor(darkTheme, 2)));
            validationLabel_->setText(QStringLiteral("请选择一个已存在的上级目录。"));
            return;
        }
        if (!isValidNewFolderName(folderName)) {
            validationLabel_->setStyleSheet(
                QStringLiteral("color: %1;").arg(statusToneColor(darkTheme, 2)));
            validationLabel_->setText(
                QStringLiteral("请输入合法的新目录名（不能包含路径分隔符或为 . / ..）。"));
            return;
        }
        if (fsPathExists(composed)) {
            validationLabel_->setStyleSheet(
                QStringLiteral("color: %1; font-weight: 600;").arg(statusToneColor(darkTheme, 3)));
            validationLabel_->setText(QStringLiteral("目标目录已存在，为防止覆盖请修改目录名。"));
            return;
        }
        validationLabel_->setStyleSheet(
            QStringLiteral("color: %1;").arg(statusToneColor(darkTheme, 1)));
        validationLabel_->setText(QStringLiteral("路径可用，将创建该新目录并安全解压。"));
    }

    void validateAndAccept() {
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
                QStringLiteral(
                    "请输入合法的新目录名（不能为空，也不能包含 /、\\、: 或 . / ..）。"));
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

    QLineEdit *parentEdit_ = nullptr;
    QLineEdit *folderNameEdit_ = nullptr;
    QLabel *previewLabel_ = nullptr;
    QLabel *validationLabel_ = nullptr;
    QString targetPath_;
};

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), runner_(new OperationRunner(this)),
      archiveModel_(new ArchiveTableModel(this)), proxyModel_(new QSortFilterProxyModel(this)),
      elapsedTimer_(new QTimer(this)) {
    proxyModel_->setSourceModel(archiveModel_);
    proxyModel_->setSortRole(Qt::UserRole);
    proxyModel_->setFilterKeyColumn(ArchiveTableModel::ColumnPath);
    proxyModel_->setFilterCaseSensitivity(Qt::CaseInsensitive);

    elapsedTimer_->setInterval(kElapsedTimerIntervalMs);

    setupUi();
    populateTiers();
    connectSignals();
    configureTabOrder();

    clearArchiveView();
    clearPackResult();
    setStatusIndicator(QStringLiteral("就绪"), QStringLiteral("请选择归档文件或目录开始操作。"),
                       StatusTone::Neutral);
    updateActionStates();
}

void MainWindow::setupUi() {
    setWindowTitle(QStringLiteral("SeedArc — 归档工具"));
    resize(kDefaultWindowWidth, kDefaultWindowHeight);
    setMinimumSize(kMinWindowWidth, kMinWindowHeight);

    auto *central = new QWidget(this);
    auto *mainLayout = new QVBoxLayout(central);
    mainLayout->setContentsMargins(kSpacingLg, kSpacingMd, kSpacingLg, kSpacingMd);
    mainLayout->setSpacing(kSpacingMd);

    tabs_ = new QTabWidget(central);
    tabs_->addTab(createBrowseTab(), QStringLiteral("浏览 / 解压 / 校验"));
    tabs_->addTab(createPackTab(), QStringLiteral("压缩目录"));
    mainLayout->addWidget(tabs_, 1);

    mainLayout->addWidget(createOperationPanel(), 0);
    setCentralWidget(central);
}

QWidget *MainWindow::createBrowseTab() {
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(kSpacingMd, kSpacingMd, kSpacingMd, kSpacingMd);
    layout->setSpacing(kSpacingMd);

    // Row 1: Archive path input
    auto *pathRow = new QHBoxLayout();
    pathRow->setSpacing(kSpacingSm);
    auto *archiveLabel = new QLabel(QStringLiteral("归档文件："), page);
    archivePathEdit_ = new QLineEdit(page);
    archivePathEdit_->setPlaceholderText(QStringLiteral("请选择或输入 .sarc 归档文件路径…"));
    archivePathEdit_->setClearButtonEnabled(true);
    archiveLabel->setBuddy(archivePathEdit_);

    browseArchiveButton_ = new QPushButton(QStringLiteral("选择归档…"), page);
    browseArchiveButton_->setMinimumWidth(kActionButtonMinWidth);

    pathRow->addWidget(archiveLabel);
    pathRow->addWidget(archivePathEdit_, 1);
    pathRow->addWidget(browseArchiveButton_);
    layout->addLayout(pathRow);

    // Row 2: Action toolbar
    auto *actionRow = new QHBoxLayout();
    actionRow->setSpacing(kSpacingSm);
    inspectButton_ = new QPushButton(QStringLiteral("打开列表"), page);
    inspectButton_->setMinimumWidth(kActionButtonMinWidth);
    verifyButton_ = new QPushButton(QStringLiteral("校验归档"), page);
    verifyButton_->setMinimumWidth(kActionButtonMinWidth);
    extractAllButton_ = new QPushButton(QStringLiteral("全部解压…"), page);
    extractAllButton_->setMinimumWidth(kActionButtonMinWidth);
    extractSelectedButton_ = new QPushButton(QStringLiteral("解压所选…"), page);
    extractSelectedButton_->setMinimumWidth(kPrimaryButtonMinWidth);

    actionRow->addWidget(inspectButton_);
    actionRow->addWidget(verifyButton_);
    actionRow->addSpacing(kSpacingSm);
    actionRow->addWidget(extractAllButton_);
    actionRow->addWidget(extractSelectedButton_);
    actionRow->addStretch(1);
    layout->addLayout(actionRow);

    // Archive summary card
    auto *summaryGroup = new QGroupBox(QStringLiteral("归档摘要"), page);
    auto *summaryGrid = new QGridLayout(summaryGroup);
    summaryGrid->setContentsMargins(kSpacingMd, kSpacingSm, kSpacingMd, kSpacingSm);
    summaryGrid->setHorizontalSpacing(kSpacingMd);
    summaryGrid->setVerticalSpacing(kSpacingSm);
    summaryGrid->setColumnStretch(1, 3);
    summaryGrid->setColumnStretch(3, 2);

    summaryRecipeLabel_ = makeValueLabel(summaryGroup);
    summarySeedLabel_ = makeValueLabel(summaryGroup, true);
    summaryVersionLabel_ = makeValueLabel(summaryGroup);
    summaryCountsLabel_ = makeValueLabel(summaryGroup);
    summaryGenFramesLabel_ = makeValueLabel(summaryGroup);
    summarySizeRatioLabel_ = makeValueLabel(summaryGroup);

    summaryGrid->addWidget(makeFieldTitleLabel(QStringLiteral("档位 / 配方："), summaryGroup), 0,
                           0);
    summaryGrid->addWidget(summaryRecipeLabel_, 0, 1);
    summaryGrid->addWidget(makeFieldTitleLabel(QStringLiteral("规范 Seed："), summaryGroup), 0, 2);
    summaryGrid->addWidget(summarySeedLabel_, 0, 3);

    summaryGrid->addWidget(makeFieldTitleLabel(QStringLiteral("文件统计："), summaryGroup), 1, 0);
    summaryGrid->addWidget(summaryCountsLabel_, 1, 1);
    summaryGrid->addWidget(makeFieldTitleLabel(QStringLiteral("格式版本："), summaryGroup), 1, 2);
    summaryGrid->addWidget(summaryVersionLabel_, 1, 3);

    summaryGrid->addWidget(makeFieldTitleLabel(QStringLiteral("大小 / 压缩比："), summaryGroup), 2,
                           0);
    summaryGrid->addWidget(summarySizeRatioLabel_, 2, 1);
    summaryGrid->addWidget(makeFieldTitleLabel(QStringLiteral("代数 / 帧数："), summaryGroup), 2,
                           2);
    summaryGrid->addWidget(summaryGenFramesLabel_, 2, 3);
    layout->addWidget(summaryGroup);

    // Filter row
    auto *filterRow = new QHBoxLayout();
    filterRow->setSpacing(kSpacingSm);
    auto *filterLabel = new QLabel(QStringLiteral("筛选："), page);
    filterEdit_ = new QLineEdit(page);
    filterEdit_->setPlaceholderText(QStringLiteral("筛选路径…"));
    filterEdit_->setClearButtonEnabled(true);
    filterLabel->setBuddy(filterEdit_);

    tableCountLabel_ = new QLabel(QStringLiteral("未加载归档"), page);
    tableCountLabel_->setStyleSheet(QStringLiteral("color: palette(placeholder-text);"));

    filterRow->addWidget(filterLabel);
    filterRow->addWidget(filterEdit_, 1);
    filterRow->addWidget(tableCountLabel_);
    layout->addLayout(filterRow);

    // Stacked empty state + file table
    tableStack_ = new QStackedWidget(page);

    auto *emptyFrame = new QFrame(tableStack_);
    emptyFrame->setObjectName(QStringLiteral("emptyStateFrame"));
    emptyFrame->setStyleSheet(
        QStringLiteral("QFrame#emptyStateFrame { border: 1px solid palette(mid); "
                       "border-radius: 4px; background-color: palette(base); }"));
    auto *emptyLayout = new QVBoxLayout(emptyFrame);
    emptyLayout->setContentsMargins(kSpacingLg, kSpacingLg, kSpacingLg, kSpacingLg);
    emptyStateLabel_ = new QLabel(
        QStringLiteral(
            "尚未加载归档\n\n请选择一个 .sarc 归档文件并点击“打开列表”，查看摘要与文件清单。"),
        emptyFrame);
    emptyStateLabel_->setAlignment(Qt::AlignCenter);
    emptyStateLabel_->setWordWrap(true);
    emptyStateLabel_->setStyleSheet(QStringLiteral("color: palette(placeholder-text);"));
    emptyLayout->addStretch(1);
    emptyLayout->addWidget(emptyStateLabel_);
    emptyLayout->addStretch(1);

    fileTableView_ = new QTableView(tableStack_);
    fileTableView_->setModel(proxyModel_);
    fileTableView_->setSelectionBehavior(QAbstractItemView::SelectRows);
    fileTableView_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    fileTableView_->setSortingEnabled(true);
    fileTableView_->setAlternatingRowColors(true);
    fileTableView_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fileTableView_->setWordWrap(false);
    fileTableView_->verticalHeader()->setVisible(false);

    auto *header = fileTableView_->horizontalHeader();
    header->setStretchLastSection(false);
    header->setHighlightSections(false);
    header->setSectionResizeMode(ArchiveTableModel::ColumnPath, QHeaderView::Stretch);
    header->setSectionResizeMode(ArchiveTableModel::ColumnSize, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveTableModel::ColumnModified, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveTableModel::ColumnGeneration, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveTableModel::ColumnFrames, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveTableModel::ColumnAlias, QHeaderView::Interactive);

    fileTableView_->setColumnWidth(ArchiveTableModel::ColumnSize, kColSizeWidth);
    fileTableView_->setColumnWidth(ArchiveTableModel::ColumnModified, kColModifiedWidth);
    fileTableView_->setColumnWidth(ArchiveTableModel::ColumnGeneration, kColGenerationWidth);
    fileTableView_->setColumnWidth(ArchiveTableModel::ColumnFrames, kColFramesWidth);
    fileTableView_->setColumnWidth(ArchiveTableModel::ColumnAlias, kColAliasWidth);
    fileTableView_->sortByColumn(ArchiveTableModel::ColumnPath, Qt::AscendingOrder);

    tableStack_->addWidget(emptyFrame);
    tableStack_->addWidget(fileTableView_);
    tableStack_->setCurrentIndex(0);

    layout->addWidget(tableStack_, 1);
    return page;
}

QWidget *MainWindow::createPackTab() {
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(kSpacingMd, kSpacingMd, kSpacingMd, kSpacingMd);
    layout->setSpacing(kSpacingMd);

    auto *settingsGroup = new QGroupBox(QStringLiteral("压缩设置"), page);
    auto *formGrid = new QGridLayout(settingsGroup);
    formGrid->setContentsMargins(kSpacingMd, kSpacingMd, kSpacingMd, kSpacingMd);
    formGrid->setHorizontalSpacing(kSpacingSm);
    formGrid->setVerticalSpacing(kSpacingSm);
    formGrid->setColumnStretch(1, 1);

    auto *sourceLabel = new QLabel(QStringLiteral("源目录："), settingsGroup);
    packSourceEdit_ = new QLineEdit(settingsGroup);
    packSourceEdit_->setPlaceholderText(QStringLiteral("请选择要压缩的文件夹…"));
    packSourceEdit_->setClearButtonEnabled(true);
    sourceLabel->setBuddy(packSourceEdit_);
    browseSourceButton_ = new QPushButton(QStringLiteral("选择目录…"), settingsGroup);
    browseSourceButton_->setMinimumWidth(kActionButtonMinWidth);

    auto *outputLabel = new QLabel(QStringLiteral("输出归档："), settingsGroup);
    packOutputEdit_ = new QLineEdit(settingsGroup);
    packOutputEdit_->setPlaceholderText(
        QStringLiteral("请选择输出 .sarc 文件路径（不会覆盖已有文件）…"));
    packOutputEdit_->setClearButtonEnabled(true);
    outputLabel->setBuddy(packOutputEdit_);
    browseOutputButton_ = new QPushButton(QStringLiteral("选择输出…"), settingsGroup);
    browseOutputButton_->setMinimumWidth(kActionButtonMinWidth);

    auto *tierLabel = new QLabel(QStringLiteral("压缩档位："), settingsGroup);
    tierCombo_ = new QComboBox(settingsGroup);
    tierCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    tierLabel->setBuddy(tierCombo_);

    auto *recipeTitleLabel = makeFieldTitleLabel(QStringLiteral("规范配方："), settingsGroup);
    tierRecipeLabel_ = makeValueLabel(settingsGroup);

    formGrid->addWidget(sourceLabel, 0, 0);
    formGrid->addWidget(packSourceEdit_, 0, 1);
    formGrid->addWidget(browseSourceButton_, 0, 2);

    formGrid->addWidget(outputLabel, 1, 0);
    formGrid->addWidget(packOutputEdit_, 1, 1);
    formGrid->addWidget(browseOutputButton_, 1, 2);

    formGrid->addWidget(tierLabel, 2, 0);
    formGrid->addWidget(tierCombo_, 2, 1, 1, 2);

    formGrid->addWidget(recipeTitleLabel, 3, 0, Qt::AlignTop);
    formGrid->addWidget(tierRecipeLabel_, 3, 1, 1, 2);

    layout->addWidget(settingsGroup);

    auto *packActionRow = new QHBoxLayout();
    packActionRow->setSpacing(kSpacingSm);
    startPackButton_ = new QPushButton(QStringLiteral("开始压缩"), page);
    startPackButton_->setMinimumWidth(kPrimaryButtonMinWidth);
    packActionRow->addWidget(startPackButton_);

    auto *safetyNote = new QLabel(
        QStringLiteral(
            "提示：压缩会拒绝符号链接与重解析点并执行写后重读校验；目标文件已存在时拒绝覆盖。"),
        page);
    safetyNote->setWordWrap(true);
    safetyNote->setStyleSheet(QStringLiteral("color: palette(placeholder-text);"));
    packActionRow->addWidget(safetyNote, 1);
    layout->addLayout(packActionRow);

    // Pack result summary card
    auto *resultGroup = new QGroupBox(QStringLiteral("压缩结果摘要"), page);
    auto *resultLayout = new QVBoxLayout(resultGroup);
    resultLayout->setContentsMargins(kSpacingMd, kSpacingSm, kSpacingMd, kSpacingMd);
    resultLayout->setSpacing(kSpacingSm);

    auto *resultGrid = new QGridLayout();
    resultGrid->setHorizontalSpacing(kSpacingMd);
    resultGrid->setVerticalSpacing(kSpacingSm);
    resultGrid->setColumnStretch(1, 3);
    resultGrid->setColumnStretch(3, 2);

    packResultPathLabel_ = makeValueLabel(resultGroup);
    packResultTierRecipeLabel_ = makeValueLabel(resultGroup);
    packResultSeedLabel_ = makeValueLabel(resultGroup, true);
    packResultCountsLabel_ = makeValueLabel(resultGroup);
    packResultInputSizeLabel_ = makeValueLabel(resultGroup);
    packResultArchiveSizeLabel_ = makeValueLabel(resultGroup);
    packResultRatioLabel_ = makeValueLabel(resultGroup);
    packResultWorkersLabel_ = makeValueLabel(resultGroup);

    resultGrid->addWidget(makeFieldTitleLabel(QStringLiteral("输出归档："), resultGroup), 0, 0);
    resultGrid->addWidget(packResultPathLabel_, 0, 1, 1, 3);

    resultGrid->addWidget(makeFieldTitleLabel(QStringLiteral("档位与配方："), resultGroup), 1, 0);
    resultGrid->addWidget(packResultTierRecipeLabel_, 1, 1);
    resultGrid->addWidget(makeFieldTitleLabel(QStringLiteral("规范 Seed："), resultGroup), 1, 2);
    resultGrid->addWidget(packResultSeedLabel_, 1, 3);

    resultGrid->addWidget(makeFieldTitleLabel(QStringLiteral("文件与目录："), resultGroup), 2, 0);
    resultGrid->addWidget(packResultCountsLabel_, 2, 1);
    resultGrid->addWidget(makeFieldTitleLabel(QStringLiteral("工作线程："), resultGroup), 2, 2);
    resultGrid->addWidget(packResultWorkersLabel_, 2, 3);

    resultGrid->addWidget(makeFieldTitleLabel(QStringLiteral("输入大小："), resultGroup), 3, 0);
    resultGrid->addWidget(packResultInputSizeLabel_, 3, 1);
    resultGrid->addWidget(makeFieldTitleLabel(QStringLiteral("压缩比："), resultGroup), 3, 2);
    resultGrid->addWidget(packResultRatioLabel_, 3, 3);

    resultGrid->addWidget(makeFieldTitleLabel(QStringLiteral("归档大小："), resultGroup), 4, 0);
    resultGrid->addWidget(packResultArchiveSizeLabel_, 4, 1, 1, 3);

    resultLayout->addLayout(resultGrid);

    auto *resultFooterRow = new QHBoxLayout();
    resultFooterRow->addStretch(1);
    openPackedArchiveButton_ = new QPushButton(QStringLiteral("在浏览页打开此归档"), resultGroup);
    openPackedArchiveButton_->setEnabled(false);
    resultFooterRow->addWidget(openPackedArchiveButton_);
    resultLayout->addLayout(resultFooterRow);

    layout->addWidget(resultGroup);
    layout->addStretch(1);
    return page;
}

QGroupBox *MainWindow::createOperationPanel() {
    auto *panel = new QGroupBox(QStringLiteral("操作进度与状态"), this);
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(kSpacingMd, kSpacingSm, kSpacingMd, kSpacingMd);
    layout->setSpacing(kSpacingSm);

    auto *statusRow = new QHBoxLayout();
    statusRow->setSpacing(kSpacingSm);

    statusTitleLabel_ = new QLabel(QStringLiteral("就绪"), panel);
    phaseLabel_ = new QLabel(panel);
    progressDetailLabel_ = new QLabel(panel);
    elapsedLabel_ = new QLabel(QStringLiteral("已用时 00:00"), panel);

    statusRow->addWidget(statusTitleLabel_);
    statusRow->addWidget(phaseLabel_, 1);
    statusRow->addWidget(progressDetailLabel_);
    statusRow->addSpacing(kSpacingSm);
    statusRow->addWidget(elapsedLabel_);
    layout->addLayout(statusRow);

    auto *progressRow = new QHBoxLayout();
    progressRow->setSpacing(kSpacingSm);

    progressBar_ = new QProgressBar(panel);
    progressBar_->setRange(0, kProgressScale);
    progressBar_->setValue(0);
    progressBar_->setTextVisible(false);

    cancelButton_ = new QPushButton(QStringLiteral("取消"), panel);
    cancelButton_->setMinimumWidth(kActionButtonMinWidth);
    cancelButton_->setEnabled(false);

    progressRow->addWidget(progressBar_, 1);
    progressRow->addWidget(cancelButton_);
    layout->addLayout(progressRow);

    detailEdit_ = new QPlainTextEdit(panel);
    detailEdit_->setReadOnly(true);
    detailEdit_->setFixedHeight(kDetailEditHeight);
    detailEdit_->setPlaceholderText(
        QStringLiteral("操作摘要与详细错误信息将显示在此处（可选择复制）…"));
    layout->addWidget(detailEdit_);

    return panel;
}

void MainWindow::populateTiers() {
    tierCombo_->clear();
    int defaultIndex = 0;
    const auto allTiers = seedarc::experimental::tiers();
    for (std::size_t i = 0; i < allTiers.size(); ++i) {
        const auto &tier = allTiers[i];
        const QString key = fromArchivePath(tier.name);
        const QString display = tierDisplayName(tier.name);
        tierCombo_->addItem(display, key);
        const QString tooltip = QStringLiteral("配方：%1\n自动并发内存预算：%2%")
                                    .arg(fromArchivePath(tier.recipe))
                                    .arg(tier.memory_budget_percent);
        tierCombo_->setItemData(static_cast<int>(i), tooltip, Qt::ToolTipRole);
        if (tier.name == seedarc::experimental::default_tier) {
            defaultIndex = static_cast<int>(i);
        }
    }
    if (tierCombo_->count() > 0) {
        tierCombo_->setCurrentIndex(defaultIndex);
        onTierSelectionChanged(defaultIndex);
    }
}

void MainWindow::connectSignals() {
    // Tab 1
    connect(browseArchiveButton_, &QPushButton::clicked, this, &MainWindow::onBrowseArchiveClicked);
    connect(archivePathEdit_, &QLineEdit::textChanged, this, &MainWindow::onArchivePathChanged);
    connect(archivePathEdit_, &QLineEdit::returnPressed, this, &MainWindow::onInspectClicked);
    connect(inspectButton_, &QPushButton::clicked, this, &MainWindow::onInspectClicked);
    connect(verifyButton_, &QPushButton::clicked, this, &MainWindow::onVerifyClicked);
    connect(extractAllButton_, &QPushButton::clicked, this, &MainWindow::onExtractAllClicked);
    connect(extractSelectedButton_, &QPushButton::clicked, this,
            &MainWindow::onExtractSelectedClicked);
    connect(filterEdit_, &QLineEdit::textChanged, this, &MainWindow::onFilterTextChanged);
    connect(fileTableView_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &MainWindow::onTableSelectionChanged);

    // Tab 2
    connect(browseSourceButton_, &QPushButton::clicked, this,
            &MainWindow::onBrowseSourceDirClicked);
    connect(browseOutputButton_, &QPushButton::clicked, this,
            &MainWindow::onBrowseOutputArchiveClicked);
    connect(packSourceEdit_, &QLineEdit::textChanged, this, &MainWindow::onPackInputsChanged);
    connect(packOutputEdit_, &QLineEdit::textChanged, this, &MainWindow::onPackInputsChanged);
    connect(tierCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onTierSelectionChanged);
    connect(startPackButton_, &QPushButton::clicked, this, &MainWindow::onStartPackClicked);
    connect(openPackedArchiveButton_, &QPushButton::clicked, this,
            &MainWindow::onOpenPackedArchiveClicked);

    // Bottom panel & timer
    connect(cancelButton_, &QPushButton::clicked, this, &MainWindow::onCancelClicked);
    connect(elapsedTimer_, &QTimer::timeout, this, &MainWindow::onElapsedTimerTick);

    // OperationRunner
    connect(runner_, &OperationRunner::runningChanged, this, &MainWindow::onRunningChanged);
    connect(runner_, &OperationRunner::progressChanged, this, &MainWindow::onProgressChanged);
    connect(runner_, &OperationRunner::expansionConfirmationRequired, this,
            &MainWindow::onExpansionConfirmationRequired);
    connect(runner_, &OperationRunner::packFinished, this, &MainWindow::onPackFinished);
    connect(runner_, &OperationRunner::extractFinished, this, &MainWindow::onExtractFinished);
    connect(runner_, &OperationRunner::verifyFinished, this, &MainWindow::onVerifyFinished);
    connect(runner_, &OperationRunner::inspectFinished, this, &MainWindow::onInspectFinished);
    connect(runner_, &OperationRunner::operationCancelled, this, &MainWindow::onOperationCancelled);
    connect(runner_, &OperationRunner::operationFailed, this, &MainWindow::onOperationFailed);
}

void MainWindow::configureTabOrder() {
    // Tab 1 logical order
    setTabOrder(archivePathEdit_, browseArchiveButton_);
    setTabOrder(browseArchiveButton_, inspectButton_);
    setTabOrder(inspectButton_, verifyButton_);
    setTabOrder(verifyButton_, extractAllButton_);
    setTabOrder(extractAllButton_, extractSelectedButton_);
    setTabOrder(extractSelectedButton_, filterEdit_);
    setTabOrder(filterEdit_, fileTableView_);

    // Tab 2 logical order
    setTabOrder(packSourceEdit_, browseSourceButton_);
    setTabOrder(browseSourceButton_, packOutputEdit_);
    setTabOrder(packOutputEdit_, browseOutputButton_);
    setTabOrder(browseOutputButton_, tierCombo_);
    setTabOrder(tierCombo_, startPackButton_);
    setTabOrder(startPackButton_, openPackedArchiveButton_);
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (!runner_->isRunning()) {
        event->accept();
        return;
    }
    const auto answer = QMessageBox::question(
        this, QStringLiteral("任务正在执行"),
        QStringLiteral("当前有正在执行的操作（%1）。是否取消该操作并退出 SeedArc？")
            .arg(operationDisplayName(runner_->currentOperation())),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        event->ignore();
        return;
    }
    runner_->cancel();
    event->accept();
}

void MainWindow::onBrowseArchiveClicked() {
    const QString currentText = archivePathEdit_->text().trimmed();
    const QString startDir =
        currentText.isEmpty() ? QDir::homePath() : QFileInfo(currentText).absolutePath();
    const QString selected =
        QFileDialog::getOpenFileName(this, QStringLiteral("选择 SeedArc 归档文件"), startDir,
                                     QStringLiteral("SeedArc 归档 (*.sarc);;所有文件 (*)"));
    if (selected.isEmpty()) {
        return;
    }
    archivePathEdit_->setText(QDir::toNativeSeparators(selected));
    if (!runner_->isRunning()) {
        onInspectClicked();
    }
}

void MainWindow::onArchivePathChanged() {
    const QString current = archivePathEdit_->text().trimmed();
    if (archiveLoaded_ && current != loadedArchivePath_) {
        clearArchiveView();
    }
    updateActionStates();
}

void MainWindow::onInspectClicked() {
    if (runner_->isRunning()) {
        return;
    }
    const QString archivePath = archivePathEdit_->text().trimmed();
    if (archivePath.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未指定归档"),
                             QStringLiteral("请先选择或输入一个 .sarc 归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    activeInspectPath_ = archivePath;
    detailEdit_->setPlainText(QStringLiteral("正在读取归档索引：%1").arg(archivePath));
    runner_->startInspect(archivePath);
}

void MainWindow::onVerifyClicked() {
    if (runner_->isRunning()) {
        return;
    }
    const QString archivePath = archivePathEdit_->text().trimmed();
    if (archivePath.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未指定归档"),
                             QStringLiteral("请先选择或输入要校验的 .sarc 归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    detailEdit_->setPlainText(QStringLiteral("正在校验归档：%1").arg(archivePath));
    runner_->startVerify(archivePath);
}

void MainWindow::onExtractAllClicked() { startExtractionFlow({}); }

void MainWindow::onExtractSelectedClicked() {
    const QStringList selected = selectedArchivePaths();
    if (selected.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("未选择文件"),
                                 QStringLiteral("请先在文件列表中选择至少一项要解压的文件。"));
        return;
    }
    startExtractionFlow(selected);
}

void MainWindow::startExtractionFlow(const QStringList &selectedPaths) {
    if (runner_->isRunning()) {
        return;
    }
    const QString archivePath = archivePathEdit_->text().trimmed();
    if (archivePath.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未指定归档"),
                             QStringLiteral("请先选择或输入要解压的 .sarc 归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    const QString dialogTitle =
        selectedPaths.isEmpty()
            ? QStringLiteral("全部解压 — 选择新目标目录")
            : QStringLiteral("解压所选 (%1 项) — 选择新目标目录").arg(selectedPaths.size());
    const QString targetDir = promptExtractTargetDir(archivePath, dialogTitle);
    if (targetDir.isEmpty()) {
        return;
    }
    if (fsPathExists(targetDir)) {
        QMessageBox::warning(
            this, QStringLiteral("目标目录已存在"),
            QStringLiteral("目标目录已存在：\n%1\n\nSeedArc 不会覆盖已有目录，请重新指定新的目录。")
                .arg(targetDir));
        return;
    }

    activeExtractTargetDir_ = targetDir;
    if (selectedPaths.isEmpty()) {
        detailEdit_->setPlainText(
            QStringLiteral("正在全部解压：\n归档：%1\n目标：%2").arg(archivePath, targetDir));
    } else {
        detailEdit_->setPlainText(QStringLiteral("正在解压所选 %1 项：\n归档：%2\n目标：%3")
                                      .arg(selectedPaths.size())
                                      .arg(archivePath, targetDir));
    }
    runner_->startExtract(archivePath, targetDir, selectedPaths);
}

QString MainWindow::promptExtractTargetDir(const QString &archivePath, const QString &dialogTitle) {
    const QFileInfo archiveInfo(archivePath);
    QString defaultParent = archiveInfo.absolutePath();
    if (defaultParent.isEmpty() || !fsPathIsDirectory(defaultParent)) {
        defaultParent = QDir::homePath();
    }
    const QString suggestedName = suggestExtractFolderName(defaultParent, archivePath);
    ExtractTargetDialog dialog(dialogTitle, defaultParent, suggestedName, this);
    if (dialog.exec() != QDialog::Accepted) {
        return {};
    }
    return dialog.targetDirectory();
}

void MainWindow::onFilterTextChanged(const QString &text) {
    proxyModel_->setFilterFixedString(text.trimmed());
    updateTableCountLabel();
    updateActionStates();
}

void MainWindow::onTableSelectionChanged() {
    updateTableCountLabel();
    updateActionStates();
}

void MainWindow::onBrowseSourceDirClicked() {
    const QString currentText = packSourceEdit_->text().trimmed();
    const QString startDir = currentText.isEmpty() ? QDir::homePath() : currentText;
    const QString chosen =
        QFileDialog::getExistingDirectory(this, QStringLiteral("选择要压缩的源目录"), startDir);
    if (chosen.isEmpty()) {
        return;
    }
    const QString nativeChosen = QDir::toNativeSeparators(chosen);
    packSourceEdit_->setText(nativeChosen);

    if (packOutputEdit_->text().trimmed().isEmpty()) {
        const QFileInfo dirInfo(nativeChosen);
        const QString dirName = dirInfo.fileName().trimmed();
        const QString parentPath = dirInfo.absolutePath();
        if (!dirName.isEmpty() && !parentPath.isEmpty()) {
            const std::filesystem::path suggested =
                toFsPath(parentPath) / toFsPath(dirName + QStringLiteral(".sarc"));
            const QString suggestedStr = QDir::toNativeSeparators(fromFsPath(suggested));
            if (!fsPathExists(suggestedStr)) {
                packOutputEdit_->setText(suggestedStr);
            }
        }
    }
}

void MainWindow::onBrowseOutputArchiveClicked() {
    QString startPath = packOutputEdit_->text().trimmed();
    if (startPath.isEmpty()) {
        const QString src = packSourceEdit_->text().trimmed();
        if (!src.isEmpty()) {
            const QFileInfo srcInfo(src);
            const QString parent = srcInfo.absolutePath();
            const QString name = srcInfo.fileName();
            if (!parent.isEmpty() && !name.isEmpty()) {
                startPath = QDir::toNativeSeparators(
                    fromFsPath(toFsPath(parent) / toFsPath(name + QStringLiteral(".sarc"))));
            }
        }
        if (startPath.isEmpty()) {
            startPath = QDir::homePath();
        }
    }

    const QString selected = QFileDialog::getSaveFileName(
        this, QStringLiteral("选择输出归档路径（新文件）"), startPath,
        QStringLiteral("SeedArc 归档 (*.sarc)"), nullptr, QFileDialog::DontConfirmOverwrite);
    if (selected.isEmpty()) {
        return;
    }
    const QString normalized = QDir::toNativeSeparators(ensureSarcExtension(selected));
    if (fsPathExists(normalized)) {
        QMessageBox::warning(
            this, QStringLiteral("输出文件已存在"),
            QStringLiteral(
                "输出文件已存在：\n%1\n\nSeedArc 不会覆盖已有文件，请选择一个新的文件名。")
                .arg(normalized));
        return;
    }
    packOutputEdit_->setText(normalized);
}

void MainWindow::onPackInputsChanged() { updateActionStates(); }

void MainWindow::onTierSelectionChanged(int index) {
    if (index < 0 || tierCombo_ == nullptr) {
        tierRecipeLabel_->setText(QStringLiteral("—"));
        return;
    }
    const QString tierKey = tierCombo_->itemData(index, Qt::UserRole).toString();
    const auto allTiers = seedarc::experimental::tiers();
    for (const auto &tier : allTiers) {
        if (fromArchivePath(tier.name) == tierKey) {
            tierRecipeLabel_->setText(QStringLiteral("%1（自动并发内存预算 %2%）")
                                          .arg(fromArchivePath(tier.recipe))
                                          .arg(tier.memory_budget_percent));
            return;
        }
    }
    tierRecipeLabel_->setText(QStringLiteral("—"));
}

void MainWindow::onStartPackClicked() {
    if (runner_->isRunning()) {
        return;
    }
    const QString sourceDir = packSourceEdit_->text().trimmed();
    if (sourceDir.isEmpty() || !fsPathIsDirectory(sourceDir)) {
        QMessageBox::warning(this, QStringLiteral("源目录无效"),
                             QStringLiteral("请选择一个已存在的源目录。"));
        packSourceEdit_->setFocus();
        return;
    }

    const QString rawOutput = packOutputEdit_->text().trimmed();
    if (rawOutput.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未指定输出路径"),
                             QStringLiteral("请指定输出的 .sarc 归档文件路径。"));
        packOutputEdit_->setFocus();
        return;
    }
    const QString outputArchive = QDir::toNativeSeparators(ensureSarcExtension(rawOutput));
    if (outputArchive != rawOutput) {
        packOutputEdit_->setText(outputArchive);
    }
    if (fsPathExists(outputArchive)) {
        QMessageBox::warning(
            this, QStringLiteral("输出文件已存在"),
            QStringLiteral("输出文件已存在：\n%1\n\nSeedArc 不会覆盖已有文件，请更换输出路径。")
                .arg(outputArchive));
        packOutputEdit_->setFocus();
        return;
    }

    const QString tierKey = tierCombo_->currentData(Qt::UserRole).toString();
    if (tierKey.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未选择档位"),
                             QStringLiteral("请选择一个有效的压缩档位。"));
        return;
    }

    activePackTierName_ = tierKey;
    activePackOutputPath_ = outputArchive;
    detailEdit_->setPlainText(
        QStringLiteral("正在压缩目录：\n源目录：%1\n输出：%2\n档位：%3")
            .arg(sourceDir, outputArchive, tierDisplayName(tierKey.toUtf8().toStdString())));
    runner_->startPack(sourceDir, outputArchive, tierKey);
}

void MainWindow::onOpenPackedArchiveClicked() {
    if (runner_->isRunning() || lastPackedArchivePath_.isEmpty()) {
        return;
    }
    archivePathEdit_->setText(lastPackedArchivePath_);
    tabs_->setCurrentIndex(0);
    onInspectClicked();
}

void MainWindow::onCancelClicked() {
    if (!runner_->isRunning()) {
        return;
    }
    cancelButton_->setEnabled(false);
    phaseLabel_->setText(QStringLiteral("正在取消…"));
    runner_->cancel();
}

void MainWindow::onElapsedTimerTick() { updateElapsedLabel(); }

void MainWindow::onRunningChanged(bool running) {
    if (running) {
        operationClock_.start();
        elapsedTimer_->start();
        updateElapsedLabel();

        // Unknown total before the first progress callback: strictly indeterminate, never fake %.
        progressBar_->setRange(0, 0);
        progressDetailLabel_->clear();
        setStatusIndicator(
            QStringLiteral("正在%1").arg(operationDisplayName(runner_->currentOperation())),
            QStringLiteral("正在启动…"), StatusTone::Running);
    } else {
        elapsedTimer_->stop();
        updateElapsedLabel();
        if (progressBar_->minimum() == 0 && progressBar_->maximum() == 0) {
            progressBar_->setRange(0, kProgressScale);
            progressBar_->setValue(0);
        }
    }
    updateActionStates();
}

void MainWindow::onProgressChanged(seedarc::experimental::ProgressPhase phase, quint64 done,
                                   quint64 total) {
    if (!runner_->isRunning()) {
        return;
    }
    const QString phaseText = progressPhaseText(phase, runner_->currentOperation());
    phaseLabel_->setText(phaseText);

    if (total == 0) {
        // Strict no-fake-progress rule: indeterminate indicator when total is unknown.
        if (progressBar_->minimum() != 0 || progressBar_->maximum() != 0) {
            progressBar_->setRange(0, 0);
        }
        if (done > 0) {
            progressDetailLabel_->setText(formatBytes(static_cast<std::uint64_t>(done)));
        } else {
            progressDetailLabel_->clear();
        }
        return;
    }

    if (progressBar_->minimum() != 0 || progressBar_->maximum() != kProgressScale) {
        progressBar_->setRange(0, kProgressScale);
    }
    const quint64 clampedDone = std::min(done, total);
    const double ratio = static_cast<double>(clampedDone) / static_cast<double>(total);
    const int barValue =
        std::clamp(static_cast<int>(std::lround(ratio * kProgressScale)), 0, kProgressScale);
    progressBar_->setValue(barValue);

    const double percent = ratio * 100.0;
    progressDetailLabel_->setText(QStringLiteral("%1 / %2 (%3%)")
                                      .arg(formatBytes(static_cast<std::uint64_t>(clampedDone)),
                                           formatBytes(static_cast<std::uint64_t>(total)),
                                           QString::number(percent, 'f', 1)));
}

void MainWindow::onExpansionConfirmationRequired(quint64 outputBytes, quint64 archiveBytes) {
    QString ratioText;
    if (archiveBytes > 0) {
        const double ratio = static_cast<double>(outputBytes) / static_cast<double>(archiveBytes);
        ratioText = QStringLiteral("约 %1 倍").arg(QString::number(ratio, 'f', 1));
    } else {
        ratioText = QStringLiteral("极高（归档大小为 0）");
    }

    const QString message =
        QStringLiteral("检测到可疑的高膨胀率，继续解压可能会占用大量磁盘空间：\n\n"
                       "预计写入大小：%1\n"
                       "归档文件大小：%2\n"
                       "膨胀倍数：%3\n\n"
                       "是否确认继续解压？")
            .arg(formatBytesDetailed(static_cast<std::uint64_t>(outputBytes)),
                 formatBytesDetailed(static_cast<std::uint64_t>(archiveBytes)), ratioText);

    const auto choice = QMessageBox::warning(this, QStringLiteral("可疑解压膨胀警告"), message,
                                             QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    runner_->respondToExpansionPrompt(choice == QMessageBox::Yes);
}

void MainWindow::onPackFinished(const seedarc::experimental::PackSummary &summary) {
    progressBar_->setRange(0, kProgressScale);
    progressBar_->setValue(kProgressScale);

    const QString ratioText = formatRatioPercent(summary.archive_bytes, summary.input_bytes);
    const QString tierLabel = tierDisplayName(activePackTierName_.toUtf8().toStdString());
    const QString recipeText = fromArchivePath(summary.recipe);
    const QString seedText = formatSeedHex(summary.recipe_seed);

    QString workersText = QStringLiteral("%1 个工作线程").arg(summary.jobs.workers);
    if (summary.jobs.automatic && !summary.jobs.limited_by.empty()) {
        workersText.append(
            QStringLiteral("（自动，受限于 %1）").arg(fromArchivePath(summary.jobs.limited_by)));
    }

    packResultPathLabel_->setText(activePackOutputPath_);
    packResultTierRecipeLabel_->setText(QStringLiteral("%1 — %2").arg(tierLabel, recipeText));
    packResultSeedLabel_->setText(seedText);
    packResultCountsLabel_->setText(
        QStringLiteral("%1 个文件，%2 个空目录（拆帧文件 %3，共 %4 帧）")
            .arg(summary.files)
            .arg(summary.empty_directories)
            .arg(summary.split_files)
            .arg(summary.frames));
    packResultInputSizeLabel_->setText(formatBytesDetailed(summary.input_bytes));
    packResultArchiveSizeLabel_->setText(formatBytesDetailed(summary.archive_bytes));
    packResultRatioLabel_->setText(ratioText);
    packResultWorkersLabel_->setText(workersText);

    lastPackedArchivePath_ = activePackOutputPath_;
    updateActionStates();

    setStatusIndicator(QStringLiteral("压缩完成"),
                       QStringLiteral("%1 个文件，压缩比 %2").arg(summary.files).arg(ratioText),
                       StatusTone::Success);
    detailEdit_->setPlainText(
        QStringLiteral("压缩完成：%1\n文件数：%2，空目录：%3，帧数：%4，%5\n输入大小：%6 → "
                       "归档大小：%7（压缩比 %8）\n档位：%9，规范 Seed：%10")
            .arg(activePackOutputPath_)
            .arg(summary.files)
            .arg(summary.empty_directories)
            .arg(summary.frames)
            .arg(workersText, formatBytesDetailed(summary.input_bytes),
                 formatBytesDetailed(summary.archive_bytes), ratioText, tierLabel, seedText));
}

void MainWindow::onExtractFinished(const seedarc::experimental::ExtractSummary &summary) {
    progressBar_->setRange(0, kProgressScale);
    progressBar_->setValue(kProgressScale);

    setStatusIndicator(
        QStringLiteral("解压完成"),
        QStringLiteral("已解压 %1 个文件，%2 个目录").arg(summary.files).arg(summary.directories),
        StatusTone::Success);
    detailEdit_->setPlainText(
        QStringLiteral("解压完成：%1\n文件数：%2，目录数：%3，总字节数：%4，解码帧数：%5")
            .arg(activeExtractTargetDir_)
            .arg(summary.files)
            .arg(summary.directories)
            .arg(formatBytesDetailed(summary.bytes))
            .arg(summary.frames));
}

void MainWindow::onVerifyFinished(const seedarc::experimental::VerifySummary &summary) {
    progressBar_->setRange(0, kProgressScale);
    progressBar_->setValue(kProgressScale);

    setStatusIndicator(QStringLiteral("校验通过"),
                       QStringLiteral("全部 %1 个文件完整性校验一致").arg(summary.files),
                       StatusTone::Success);
    detailEdit_->setPlainText(
        QStringLiteral("校验通过：所有帧与文件的 CRC32C 校验均一致。\n文件数：%1，总字节数：%2，"
                       "帧数：%3")
            .arg(summary.files)
            .arg(formatBytesDetailed(summary.bytes))
            .arg(summary.frames));
}

void MainWindow::onInspectFinished(const seedarc::experimental::ArchiveDescription &description,
                                   const seedarc::experimental::ArchiveListing &listing) {
    progressBar_->setRange(0, kProgressScale);
    progressBar_->setValue(kProgressScale);

    archiveLoaded_ = true;
    loadedArchivePath_ = activeInspectPath_;
    loadedEmptyDirs_ = description.empty_directories;

    summaryRecipeLabel_->setText(formatRecipeWithTier(description.recipe));
    summarySeedLabel_->setText(formatSeedHex(description.recipe_seed));
    summaryVersionLabel_->setText(QStringLiteral("v%1").arg(description.format_version));
    summaryCountsLabel_->setText(QStringLiteral("%1 个文件（空目录 %2，别名 %3）")
                                     .arg(description.files)
                                     .arg(description.empty_directories)
                                     .arg(description.alias_files));
    summaryGenFramesLabel_->setText(QStringLiteral("%1 代 / %2 帧")
                                        .arg(description.generations.size())
                                        .arg(description.frames));
    summarySizeRatioLabel_->setText(
        QStringLiteral("原始 %1 → 归档 %2（%3）")
            .arg(formatBytes(description.expanded_bytes), formatBytes(description.archive_bytes),
                 formatRatioPercent(description.archive_bytes, description.expanded_bytes)));

    archiveModel_->setFiles(listing.files);
    tableStack_->setCurrentIndex(1);
    updateTableCountLabel();
    updateActionStates();

    setStatusIndicator(QStringLiteral("列表已加载"),
                       QStringLiteral("%1 个文件，%2 个空目录")
                           .arg(description.files)
                           .arg(description.empty_directories),
                       StatusTone::Success);
    detailEdit_->setPlainText(
        QStringLiteral("归档已加载：%1\n档位/配方：%2，规范 Seed：%3，格式 v%4\n"
                       "文件数：%5（空目录 %6，别名 %7），%8 代 / %9 帧\n"
                       "原始展开大小：%10，归档大小：%11")
            .arg(loadedArchivePath_, formatRecipeWithTier(description.recipe),
                 formatSeedHex(description.recipe_seed))
            .arg(description.format_version)
            .arg(description.files)
            .arg(description.empty_directories)
            .arg(description.alias_files)
            .arg(description.generations.size())
            .arg(description.frames)
            .arg(formatBytesDetailed(description.expanded_bytes),
                 formatBytesDetailed(description.archive_bytes)));
}

void MainWindow::onOperationCancelled(OperationKind kind) {
    progressBar_->setRange(0, kProgressScale);
    progressBar_->setValue(0);
    progressDetailLabel_->clear();

    setStatusIndicator(
        QStringLiteral("已取消"),
        QStringLiteral("%1已取消，未留下不完整文件。").arg(operationDisplayName(kind)),
        StatusTone::Warning);
    detailEdit_->setPlainText(QStringLiteral("已取消：%1已中止。目标输出未发布，临时文件已清理。")
                                  .arg(operationDisplayName(kind)));
}

void MainWindow::onOperationFailed(OperationKind kind, seedarc::ErrorCode code,
                                   const QString &title, const QString &message) {
    progressBar_->setRange(0, kProgressScale);
    progressBar_->setValue(0);
    progressDetailLabel_->clear();

    if (kind == OperationKind::Inspect) {
        clearArchiveView();
        updateActionStates();
    }

    const QString opName = operationDisplayName(kind);
    setStatusIndicator(QStringLiteral("操作失败"), QStringLiteral("%1：%2").arg(opName, title),
                       StatusTone::Error);

    const QString fullDetail =
        QStringLiteral("操作：%1\n错误类型：%2\n核心库信息：%3")
            .arg(opName, title, message.isEmpty() ? QStringLiteral("（无附加信息）") : message);
    detailEdit_->setPlainText(fullDetail);

    const QString dialogTitle = QStringLiteral("%1失败 — %2").arg(opName, title);
    const bool isUserInputWarning =
        (code == seedarc::ErrorCode::output_conflict ||
         code == seedarc::ErrorCode::invalid_argument || code == seedarc::ErrorCode::unsafe_path);
    if (isUserInputWarning) {
        QMessageBox::warning(this, dialogTitle, fullDetail);
    } else {
        QMessageBox::critical(this, dialogTitle, fullDetail);
    }
}

void MainWindow::updateActionStates() {
    const bool running = runner_->isRunning();
    const bool hasArchivePath = !archivePathEdit_->text().trimmed().isEmpty();
    const bool hasPackPaths = !packSourceEdit_->text().trimmed().isEmpty() &&
                              !packOutputEdit_->text().trimmed().isEmpty();
    const int selectedCount = selectedRowCount();

    archivePathEdit_->setEnabled(!running);
    browseArchiveButton_->setEnabled(!running);
    inspectButton_->setEnabled(!running && hasArchivePath);
    verifyButton_->setEnabled(!running && hasArchivePath);
    extractAllButton_->setEnabled(!running && hasArchivePath);
    extractSelectedButton_->setEnabled(!running && archiveLoaded_ && selectedCount > 0);
    if (selectedCount > 0) {
        extractSelectedButton_->setText(QStringLiteral("解压所选 (%1)…").arg(selectedCount));
    } else {
        extractSelectedButton_->setText(QStringLiteral("解压所选…"));
    }

    packSourceEdit_->setEnabled(!running);
    browseSourceButton_->setEnabled(!running);
    packOutputEdit_->setEnabled(!running);
    browseOutputButton_->setEnabled(!running);
    tierCombo_->setEnabled(!running);
    startPackButton_->setEnabled(!running && hasPackPaths);
    openPackedArchiveButton_->setEnabled(!running && !lastPackedArchivePath_.isEmpty());

    cancelButton_->setEnabled(running);
}

void MainWindow::updateTableCountLabel() {
    if (!archiveLoaded_) {
        tableCountLabel_->setText(QStringLiteral("未加载归档"));
        return;
    }
    const int totalFiles = archiveModel_->rowCount();
    const int visibleFiles = proxyModel_->rowCount();
    const int selectedCount = selectedRowCount();

    QString text;
    if (visibleFiles == totalFiles) {
        text = QStringLiteral("共 %1 个文件").arg(totalFiles);
    } else {
        text = QStringLiteral("显示 %1 / %2 个文件").arg(visibleFiles).arg(totalFiles);
    }
    if (loadedEmptyDirs_ > 0) {
        text.append(QStringLiteral("，空目录 %1").arg(loadedEmptyDirs_));
    }
    if (selectedCount > 0) {
        text.append(QStringLiteral("，已选 %1 项").arg(selectedCount));
    }
    tableCountLabel_->setText(text);
}

void MainWindow::updateElapsedLabel() {
    const qint64 elapsedSec = operationClock_.isValid() ? (operationClock_.elapsed() / 1000) : 0;
    elapsedLabel_->setText(QStringLiteral("已用时 %1").arg(formatElapsedSeconds(elapsedSec)));
}

void MainWindow::setStatusIndicator(const QString &title, const QString &phase, StatusTone tone) {
    statusTitleLabel_->setText(title);
    phaseLabel_->setText(phase);

    const bool darkTheme = palette().color(QPalette::Window).lightness() < 128;

    switch (tone) {
    case StatusTone::Running:
        statusTitleLabel_->setStyleSheet(
            QStringLiteral("font-weight: 600; color: %1;").arg(statusToneColor(darkTheme, 0)));
        break;
    case StatusTone::Success:
        statusTitleLabel_->setStyleSheet(
            QStringLiteral("font-weight: 600; color: %1;").arg(statusToneColor(darkTheme, 1)));
        break;
    case StatusTone::Warning:
        statusTitleLabel_->setStyleSheet(
            QStringLiteral("font-weight: 600; color: %1;").arg(statusToneColor(darkTheme, 2)));
        break;
    case StatusTone::Error:
        statusTitleLabel_->setStyleSheet(
            QStringLiteral("font-weight: 600; color: %1;").arg(statusToneColor(darkTheme, 3)));
        break;
    case StatusTone::Neutral:
        statusTitleLabel_->setStyleSheet(QStringLiteral("font-weight: 600;"));
        break;
    }
}

void MainWindow::clearArchiveView() {
    archiveLoaded_ = false;
    loadedArchivePath_.clear();
    loadedEmptyDirs_ = 0;

    summaryRecipeLabel_->setText(QStringLiteral("—"));
    summarySeedLabel_->setText(QStringLiteral("—"));
    summaryVersionLabel_->setText(QStringLiteral("—"));
    summaryCountsLabel_->setText(QStringLiteral("—"));
    summaryGenFramesLabel_->setText(QStringLiteral("—"));
    summarySizeRatioLabel_->setText(QStringLiteral("—"));

    if (filterEdit_ != nullptr) {
        const QSignalBlocker blocker(filterEdit_);
        filterEdit_->clear();
    }
    proxyModel_->setFilterFixedString({});

    archiveModel_->clear();
    tableStack_->setCurrentIndex(0);
    updateTableCountLabel();
}

void MainWindow::clearPackResult() {
    packResultPathLabel_->setText(QStringLiteral("—"));
    packResultTierRecipeLabel_->setText(QStringLiteral("—"));
    packResultSeedLabel_->setText(QStringLiteral("—"));
    packResultCountsLabel_->setText(QStringLiteral("—"));
    packResultInputSizeLabel_->setText(QStringLiteral("—"));
    packResultArchiveSizeLabel_->setText(QStringLiteral("—"));
    packResultRatioLabel_->setText(QStringLiteral("—"));
    packResultWorkersLabel_->setText(QStringLiteral("—"));
    openPackedArchiveButton_->setEnabled(false);
}

int MainWindow::selectedRowCount() const {
    if (!archiveLoaded_ || fileTableView_ == nullptr ||
        fileTableView_->selectionModel() == nullptr) {
        return 0;
    }
    return static_cast<int>(
        fileTableView_->selectionModel()->selectedRows(ArchiveTableModel::ColumnPath).size());
}

QStringList MainWindow::selectedArchivePaths() const {
    QStringList paths;
    if (!archiveLoaded_ || fileTableView_ == nullptr ||
        fileTableView_->selectionModel() == nullptr) {
        return paths;
    }
    const QModelIndexList selectedRows =
        fileTableView_->selectionModel()->selectedRows(ArchiveTableModel::ColumnPath);
    paths.reserve(selectedRows.size());
    for (const QModelIndex &proxyIndex : selectedRows) {
        const QModelIndex sourceIndex = proxyModel_->mapToSource(proxyIndex);
        const QString archivePath = archiveModel_->archivePathAt(sourceIndex.row());
        if (!archivePath.isEmpty()) {
            paths.push_back(archivePath);
        }
    }
    return paths;
}

} // namespace seedarc::gui
