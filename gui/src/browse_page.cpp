// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse_page.hpp"

#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLayoutItem>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QModelIndex>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QTableView>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <string_view>

namespace seedarc::gui {

namespace {

constexpr int kCtrlPaneWidth = 318;
constexpr int kCanvasBarMinHeight = 42;
constexpr int kNavBarMinHeight = 34;
constexpr int kFilterEditMinWidth = 140;
constexpr int kFilterEditMaxWidth = 220;
constexpr int kRatioBarHeight = 7;
constexpr int kRatioScale = 1000;

constexpr int kColSizeWidth = 84;
constexpr int kColModifiedWidth = 150;
constexpr int kColGenerationWidth = 40;
constexpr int kColFramesWidth = 60;
constexpr int kColAliasWidth = 72;

QString tierLabelFromRecipe(std::string_view canonicalRecipe) {
    for (const auto &tier : seedarc::experimental::tiers()) {
        if (tier.recipe == canonicalRecipe) {
            return tierDisplayName(tier.name);
        }
    }
    return QStringLiteral("自定义配方");
}

} // namespace

class ExplorerSortProxyModel final : public ArchiveSortProxyModel {
  public:
    explicit ExplorerSortProxyModel(QObject *parent = nullptr) : ArchiveSortProxyModel(parent) {}

    void setIcons(const QIcon &folderIcon, const QIcon &fileIcon) {
        folderIcon_ = folderIcon;
        fileIcon_ = fileIcon;
        if (rowCount() > 0) {
            emit dataChanged(index(0, ArchiveBrowserModel::ColumnName),
                             index(rowCount() - 1, ArchiveBrowserModel::ColumnName),
                             {Qt::DecorationRole});
        }
    }

    [[nodiscard]] QVariant data(const QModelIndex &proxyIndex,
                                int role = Qt::DisplayRole) const override {
        if (role == Qt::DecorationRole && proxyIndex.isValid() &&
            proxyIndex.column() == ArchiveBrowserModel::ColumnName) {
            const bool isDir =
                ArchiveSortProxyModel::data(proxyIndex, ArchiveBrowserModel::RoleIsDirectory)
                    .toBool();
            return isDir ? folderIcon_ : fileIcon_;
        }
        return ArchiveSortProxyModel::data(proxyIndex, role);
    }

  private:
    QIcon folderIcon_;
    QIcon fileIcon_;
};

BrowsePage::BrowsePage(QWidget *parent)
    : QWidget(parent), browserModel_(new ArchiveBrowserModel(this)),
      proxyModel_(new ExplorerSortProxyModel(this)), filterDebounceTimer_(new QTimer(this)),
      tokens_(themeTokens(PaletteId::Cobalt, true)) {
    setAcceptDrops(true);

    filterDebounceTimer_->setSingleShot(true);
    filterDebounceTimer_->setInterval(150);
    connect(filterDebounceTimer_, &QTimer::timeout, this, [this]() {
        if (archiveLoaded_ && filterEdit_ != nullptr) {
            browserModel_->setSearchFilter(filterEdit_->text());
        }
    });

    proxyModel_->setSourceModel(browserModel_);
    proxyModel_->setSortRole(ArchiveBrowserModel::RoleSort);

    setupUi();
    applyThemeColors(tokens_);
    clearArchiveView();
    updateActionStates();
}

void BrowsePage::setupUi() {
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(createLeftControlPane(), 0);
    root->addWidget(createRightCanvasPane(), 1);
}

QWidget *BrowsePage::createLeftControlPane() {
    auto *pane = new QWidget(this);
    pane->setObjectName(QStringLiteral("CtrlPane"));
    pane->setAttribute(Qt::WA_StyledBackground, true);
    pane->setFixedWidth(kCtrlPaneWidth);

    auto *paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);

    // Fixed top header
    auto *ctrlTop = new QWidget(pane);
    ctrlTop->setObjectName(QStringLiteral("CtrlTop"));
    ctrlTop->setAttribute(Qt::WA_StyledBackground, true);

    auto *topLayout = new QVBoxLayout(ctrlTop);
    topLayout->setContentsMargins(13, 12, 13, 10);
    topLayout->setSpacing(9);

    auto *headingRow = new QHBoxLayout();
    headingRow->setContentsMargins(0, 0, 0, 0);
    headingRow->setSpacing(6);

    auto *titleLabel = new QLabel(QStringLiteral("浏览 / 解压 / 校验"), ctrlTop);
    titleLabel->setProperty("role", QStringLiteral("title"));

    versionBadge_ = new QLabel(QStringLiteral("未加载"), ctrlTop);
    versionBadge_->setProperty("badge", QStringLiteral("neutral"));
    versionBadge_->setFont(monoFont(8.5));

    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);
    headingRow->addWidget(versionBadge_);
    topLayout->addLayout(headingRow);

    auto *headingSep = new QFrame(ctrlTop);
    headingSep->setFrameShape(QFrame::HLine);
    headingSep->setObjectName(QStringLiteral("RailSeparator"));
    topLayout->addWidget(headingSep);

    archivePathEdit_ = new QLineEdit(ctrlTop);
    archivePathEdit_->setFont(monoFont());
    archivePathEdit_->setPlaceholderText(QStringLiteral("选择或拖放 .sarc 归档文件…"));
    archivePathEdit_->setClearButtonEnabled(true);
    archivePathEdit_->setAccessibleName(QStringLiteral("归档文件路径"));

    auto *pathGroup = new QVBoxLayout();
    pathGroup->setContentsMargins(0, 0, 0, 0);
    pathGroup->setSpacing(4);
    pathGroup->addWidget(
        makeFieldLabel(QStringLiteral("归档文件 (.sarc)"), ctrlTop, archivePathEdit_));

    auto *pathRow = new QHBoxLayout();
    pathRow->setContentsMargins(0, 0, 0, 0);
    pathRow->setSpacing(6);

    browseButton_ = new QPushButton(QStringLiteral("浏览"), ctrlTop);
    browseButton_->setAccessibleName(QStringLiteral("选择归档文件"));
    refreshButton_ = new QPushButton(QStringLiteral("刷新"), ctrlTop);
    refreshButton_->setProperty("size", QStringLiteral("sm"));
    refreshButton_->setAccessibleName(QStringLiteral("重新读取归档列表"));

    pathRow->addWidget(archivePathEdit_, 1);
    pathRow->addWidget(browseButton_, 0);
    pathRow->addWidget(refreshButton_, 0);
    pathGroup->addLayout(pathRow);
    topLayout->addLayout(pathGroup);

    auto *btnGrid = new QGridLayout();
    btnGrid->setContentsMargins(0, 0, 0, 0);
    btnGrid->setHorizontalSpacing(6);
    btnGrid->setVerticalSpacing(6);
    btnGrid->setColumnStretch(0, 1);
    btnGrid->setColumnStretch(1, 1);

    extractAllButton_ = new QPushButton(QStringLiteral("全部解压"), ctrlTop);
    extractAllButton_->setProperty("variant", QStringLiteral("primary"));
    extractAllButton_->setMinimumHeight(32);

    extractSelectedButton_ = new QPushButton(QStringLiteral("解压所选"), ctrlTop);
    extractSelectedButton_->setMinimumHeight(32);

    verifyButton_ = new QPushButton(QStringLiteral("校验归档完整性"), ctrlTop);
    verifyButton_->setMinimumHeight(30);

    btnGrid->addWidget(extractAllButton_, 0, 0);
    btnGrid->addWidget(extractSelectedButton_, 0, 1);
    btnGrid->addWidget(verifyButton_, 1, 0, 1, 2);
    topLayout->addLayout(btnGrid);

    paneLayout->addWidget(ctrlTop, 0);

    // Scrollable summary cards
    auto *scrollArea = new QScrollArea(pane);
    scrollArea->setObjectName(QStringLiteral("CtrlScroll"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    configureStableVerticalScrollBar(scrollArea);

    auto *scrollContent = new QWidget(scrollArea);
    auto *scrollLayout = new QVBoxLayout(scrollContent);
    scrollLayout->setContentsMargins(13, 10, 3, 12);
    scrollLayout->setSpacing(9);

    // Card 1: Compression ratio
    auto *ratioCard = new QFrame(scrollContent);
    ratioCard->setProperty("card", true);
    auto *ratioLayout = new QVBoxLayout(ratioCard);
    ratioLayout->setContentsMargins(11, 9, 11, 10);
    ratioLayout->setSpacing(7);

    auto *ratioHeader = new QHBoxLayout();
    ratioHeader->setContentsMargins(0, 0, 0, 0);
    auto *ratioTitle = new QLabel(QStringLiteral("压缩效率"), ratioCard);
    ratioTitle->setProperty("role", QStringLiteral("cardTitle"));

    ratioBadge_ = new QLabel(QStringLiteral("—"), ratioCard);
    ratioBadge_->setProperty("badge", QStringLiteral("accent"));
    ratioBadge_->setFont(monoFont(8.5));

    ratioHeader->addWidget(ratioTitle);
    ratioHeader->addStretch(1);
    ratioHeader->addWidget(ratioBadge_);
    ratioLayout->addLayout(ratioHeader);

    sizeRatioValue_ = makeKvValue(ratioCard, true);
    ratioLayout->addLayout(makeKvRow(QStringLiteral("归档 / 原始"), sizeRatioValue_, ratioCard));

    ratioBar_ = new QProgressBar(ratioCard);
    ratioBar_->setRange(0, kRatioScale);
    ratioBar_->setValue(0);
    ratioBar_->setTextVisible(false);
    ratioBar_->setFixedHeight(kRatioBarHeight);
    ratioLayout->addWidget(ratioBar_);
    scrollLayout->addWidget(ratioCard);

    // Card 2: Canonical Seed & Summary
    auto *seedCard = new QFrame(scrollContent);
    seedCard->setProperty("card", true);
    auto *seedLayout = new QVBoxLayout(seedCard);
    seedLayout->setContentsMargins(11, 9, 11, 10);
    seedLayout->setSpacing(7);

    auto *seedTitle = new QLabel(QStringLiteral("规范 Seed 与摘要"), seedCard);
    seedTitle->setProperty("role", QStringLiteral("cardTitle"));
    seedLayout->addWidget(seedTitle);

    auto *seedActionRow = new QHBoxLayout();
    seedActionRow->setContentsMargins(0, 0, 0, 0);
    seedActionRow->setSpacing(6);

    seedBadge_ = new QLabel(QStringLiteral("—"), seedCard);
    seedBadge_->setProperty("badge", QStringLiteral("neutral"));
    seedBadge_->setFont(monoFont(8.5));
    seedBadge_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);

    copySeedButton_ = new QPushButton(QStringLiteral("复制 Seed"), seedCard);
    copySeedButton_->setProperty("variant", QStringLiteral("ghost"));
    copySeedButton_->setProperty("size", QStringLiteral("sm"));
    copySeedButton_->setIconSize(QSize(12, 12));
    copySeedButton_->setEnabled(false);
    copySeedButton_->setAccessibleName(QStringLiteral("复制归档的规范 Seed"));

    seedActionRow->addWidget(seedBadge_);
    seedActionRow->addStretch(1);
    seedActionRow->addWidget(copySeedButton_);
    seedLayout->addLayout(seedActionRow);

    tierValue_ = makeKvValue(seedCard);
    countsValue_ = makeKvValue(seedCard, true);
    genFramesValue_ = makeKvValue(seedCard, true);
    decodeMemValue_ = makeKvValue(seedCard, true);

    seedLayout->addLayout(makeKvRow(QStringLiteral("档位"), tierValue_, seedCard));
    seedLayout->addLayout(
        makeKvRow(QStringLiteral("文件 / 空目录 / 别名"), countsValue_, seedCard));
    seedLayout->addLayout(makeKvRow(QStringLiteral("代数 / 帧数"), genFramesValue_, seedCard));
    seedLayout->addLayout(makeKvRow(QStringLiteral("解包内存预估"), decodeMemValue_, seedCard));

    recipeLineLabel_ = makeRecipeLineLabel(seedCard);
    seedLayout->addWidget(recipeLineLabel_);
    scrollLayout->addWidget(seedCard);

    scrollLayout->addStretch(1);
    scrollArea->setWidget(scrollContent);
    paneLayout->addWidget(scrollArea, 1);

    // Wire left signals
    connect(browseButton_, &QPushButton::clicked, this, &BrowsePage::onBrowseArchiveClicked);
    connect(refreshButton_, &QPushButton::clicked, this, &BrowsePage::onRefreshClicked);
    connect(archivePathEdit_, &QLineEdit::textChanged, this, &BrowsePage::onArchivePathEdited);
    connect(archivePathEdit_, &QLineEdit::returnPressed, this, &BrowsePage::onRefreshClicked);
    connect(extractAllButton_, &QPushButton::clicked, this, &BrowsePage::onExtractAllClicked);
    connect(extractSelectedButton_, &QPushButton::clicked, this,
            &BrowsePage::onExtractSelectedClicked);
    connect(verifyButton_, &QPushButton::clicked, this, &BrowsePage::onVerifyClicked);
    connect(copySeedButton_, &QPushButton::clicked, this, &BrowsePage::onCopySeedClicked);

    return pane;
}

QWidget *BrowsePage::createRightCanvasPane() {
    auto *canvas = new QWidget(this);
    canvas->setObjectName(QStringLiteral("CanvasPane"));
    canvas->setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(canvas);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Canvas bar
    auto *bar = new QWidget(canvas);
    bar->setObjectName(QStringLiteral("CanvasBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setMinimumHeight(kCanvasBarMinHeight);

    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(14, 6, 14, 6);
    barLayout->setSpacing(8);

    auto *barTitle = new QLabel(QStringLiteral("归档文件清单"), bar);
    QFont titleFont = barTitle->font();
    titleFont.setWeight(QFont::DemiBold);
    barTitle->setFont(titleFont);

    filterEdit_ = new QLineEdit(bar);
    filterEdit_->setPlaceholderText(QStringLiteral("筛选归档内路径…"));
    filterEdit_->setClearButtonEnabled(true);
    filterEdit_->setMinimumWidth(kFilterEditMinWidth);
    filterEdit_->setMaximumWidth(kFilterEditMaxWidth);
    filterEdit_->setAccessibleName(QStringLiteral("筛选归档内路径"));

    selectionCountLabel_ = new QLabel(QStringLiteral("未加载归档"), bar);
    selectionCountLabel_->setProperty("role", QStringLiteral("muted"));

    barLayout->addWidget(barTitle);
    barLayout->addStretch(1);
    barLayout->addWidget(filterEdit_);
    barLayout->addWidget(selectionCountLabel_);
    layout->addWidget(bar, 0);

    // Explorer breadcrumb navigation bar (shown when an archive is loaded)
    navBar_ = new QWidget(canvas);
    navBar_->setObjectName(QStringLiteral("NavBar"));
    navBar_->setAttribute(Qt::WA_StyledBackground, true);
    navBar_->setMinimumHeight(kNavBarMinHeight);

    auto *navLayout = new QHBoxLayout(navBar_);
    navLayout->setContentsMargins(10, 0, 14, 0);
    navLayout->setSpacing(6);

    upButton_ = new QPushButton(QStringLiteral("↑ 上一级"), navBar_);
    upButton_->setProperty("variant", QStringLiteral("ghost"));
    upButton_->setProperty("size", QStringLiteral("sm"));
    upButton_->setToolTip(QStringLiteral("返回上一级文件夹 (Backspace)"));
    navLayout->addWidget(upButton_, 0, Qt::AlignVCenter);

    auto *navSep = new QFrame(navBar_);
    navSep->setFrameShape(QFrame::VLine);
    navSep->setObjectName(QStringLiteral("NavSeparator"));
    navSep->setFixedSize(1, 16);
    navLayout->addWidget(navSep, 0, Qt::AlignVCenter);

    breadcrumbContainer_ = new QWidget(navBar_);
    breadcrumbLayout_ = new QHBoxLayout(breadcrumbContainer_);
    breadcrumbLayout_->setContentsMargins(0, 0, 0, 0);
    breadcrumbLayout_->setSpacing(2);
    navLayout->addWidget(breadcrumbContainer_, 1, Qt::AlignVCenter);

    dirSummaryLabel_ = new QLabel(navBar_);
    dirSummaryLabel_->setProperty("role", QStringLiteral("muted"));
    navLayout->addWidget(dirSummaryLabel_, 0, Qt::AlignVCenter);

    navBar_->setVisible(false);
    layout->addWidget(navBar_, 0);

    // Stacked empty state + archive explorer table + empty folder state
    tableStack_ = new QStackedWidget(canvas);

    auto *emptyPage = new QWidget(tableStack_);
    auto *emptyLayout = new QVBoxLayout(emptyPage);
    emptyLayout->setContentsMargins(32, 32, 32, 32);

    auto *emptyFrame = new QFrame(emptyPage);
    emptyFrame->setProperty("card", true);
    auto *emptyInner = new QVBoxLayout(emptyFrame);
    emptyInner->setContentsMargins(28, 36, 28, 36);
    emptyInner->setSpacing(8);

    auto *emptyTitle = new QLabel(QStringLiteral("尚未加载归档"), emptyFrame);
    emptyTitle->setAlignment(Qt::AlignCenter);
    emptyTitle->setProperty("role", QStringLiteral("title"));

    auto *emptySub = new QLabel(QStringLiteral("选择或拖放一个 .sarc 归档文件到此处\n"
                                               "查看压缩摘要、规范 Seed 与归档内文件清单"),
                                emptyFrame);
    emptySub->setAlignment(Qt::AlignCenter);
    emptySub->setProperty("role", QStringLiteral("muted"));
    emptySub->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);

    emptyInner->addWidget(emptyTitle);
    emptyInner->addWidget(emptySub);

    emptyLayout->addStretch(1);
    emptyLayout->addWidget(emptyFrame, 0, Qt::AlignCenter);
    emptyLayout->addStretch(1);

    fileTableView_ = new QTableView(tableStack_);
    fileTableView_->setModel(proxyModel_);
    fileTableView_->setSelectionBehavior(QAbstractItemView::SelectRows);
    fileTableView_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    fileTableView_->setSortingEnabled(true);
    fileTableView_->setAlternatingRowColors(true);
    fileTableView_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fileTableView_->setWordWrap(false);
    fileTableView_->setShowGrid(false);
    fileTableView_->setIconSize(QSize(15, 15));
    fileTableView_->verticalHeader()->setVisible(false);
    fileTableView_->verticalHeader()->setDefaultSectionSize(32);
    fileTableView_->setAccessibleName(QStringLiteral("归档文件列表"));
    fileTableView_->installEventFilter(this);
    installFullRowHover(fileTableView_);

    auto *header = fileTableView_->horizontalHeader();
    header->setStretchLastSection(false);
    header->setHighlightSections(false);
    header->setMinimumSectionSize(36);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnName, QHeaderView::Stretch);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnSize, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnModified, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnGeneration, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnFrames, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnAlias, QHeaderView::Interactive);

    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnSize, kColSizeWidth);
    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnModified, kColModifiedWidth);
    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnGeneration, kColGenerationWidth);
    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnFrames, kColFramesWidth);
    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnAlias, kColAliasWidth);
    fileTableView_->sortByColumn(ArchiveBrowserModel::ColumnName, Qt::AscendingOrder);

    // Empty folder / empty search state (index 2)
    auto *emptyDirPage = new QWidget(tableStack_);
    auto *emptyDirLayout = new QVBoxLayout(emptyDirPage);
    emptyDirLayout->setContentsMargins(32, 32, 32, 32);

    auto *emptyDirFrame = new QFrame(emptyDirPage);
    emptyDirFrame->setProperty("card", true);
    auto *emptyDirInner = new QVBoxLayout(emptyDirFrame);
    emptyDirInner->setContentsMargins(28, 28, 28, 28);
    emptyDirInner->setSpacing(10);

    auto *emptyDirTitle = new QLabel(QStringLiteral("当前文件夹为空或无匹配项"), emptyDirFrame);
    emptyDirTitle->setAlignment(Qt::AlignCenter);
    emptyDirTitle->setProperty("role", QStringLiteral("title"));

    emptyDirUpButton_ = new QPushButton(QStringLiteral("← 返回上一级"), emptyDirFrame);
    emptyDirUpButton_->setProperty("size", QStringLiteral("sm"));

    emptyDirInner->addWidget(emptyDirTitle);
    emptyDirInner->addWidget(emptyDirUpButton_, 0, Qt::AlignCenter);

    emptyDirLayout->addStretch(1);
    emptyDirLayout->addWidget(emptyDirFrame, 0, Qt::AlignCenter);
    emptyDirLayout->addStretch(1);

    tableStack_->addWidget(emptyPage);
    tableStack_->addWidget(fileTableView_);
    tableStack_->addWidget(emptyDirPage);
    tableStack_->setCurrentIndex(0);
    layout->addWidget(tableStack_, 1);

    connect(upButton_, &QPushButton::clicked, this, &BrowsePage::onUpClicked);
    connect(emptyDirUpButton_, &QPushButton::clicked, this, &BrowsePage::onUpClicked);
    connect(filterEdit_, &QLineEdit::textChanged, this, &BrowsePage::onFilterTextChanged);
    connect(fileTableView_, &QTableView::doubleClicked, this, &BrowsePage::onRowActivated);
    connect(fileTableView_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &BrowsePage::onTableSelectionChanged);
    connect(browserModel_, &ArchiveBrowserModel::navigationChanged, this,
            &BrowsePage::onNavigationChanged);

    return canvas;
}

void BrowsePage::openArchivePath(const QString &archivePath, bool triggerInspect) {
    if (running_) {
        return;
    }
    const QString nativePath = QDir::toNativeSeparators(archivePath.trimmed());
    if (nativePath.isEmpty()) {
        return;
    }
    archivePathEdit_->setText(nativePath);
    if (triggerInspect) {
        emit inspectRequested(nativePath);
    }
}

void BrowsePage::setArchiveData(const QString &archivePath,
                                const seedarc::experimental::ArchiveDescription &description,
                                const seedarc::experimental::ArchiveListing &listing) {
    filterDebounceTimer_->stop();
    archiveLoaded_ = true;
    loadedArchivePath_ = archivePath;
    loadedFileCount_ = description.files;
    loadedSeedHex_ = formatSeedHex(description.recipe_seed);

    versionBadge_->setText(QStringLiteral("v%1").arg(description.format_version));

    const QString ratioText =
        formatRatioPercent(description.archive_bytes, description.expanded_bytes);
    ratioBadge_->setText(ratioText);
    sizeRatioValue_->setText(QStringLiteral("%1 / %2").arg(
        formatBytes(description.archive_bytes), formatBytes(description.expanded_bytes)));
    if (description.expanded_bytes > 0) {
        const double ratio = static_cast<double>(description.archive_bytes) /
                             static_cast<double>(description.expanded_bytes);
        const int barVal =
            std::clamp(static_cast<int>(std::lround(ratio * static_cast<double>(kRatioScale))), 0,
                       kRatioScale);
        ratioBar_->setValue(barVal);
    } else {
        ratioBar_->setValue(0);
    }

    seedBadge_->setText(loadedSeedHex_);
    tierValue_->setText(tierLabelFromRecipe(description.recipe));
    countsValue_->setText(QStringLiteral("%1 / %2 / %3")
                              .arg(description.files)
                              .arg(description.empty_directories)
                              .arg(description.alias_files));
    genFramesValue_->setText(QStringLiteral("%1 代 · %2 帧")
                                 .arg(description.generations.size())
                                 .arg(description.frames));

    const auto decodeMem = seedarc::experimental::recipe_decode_memory(description.recipe);
    decodeMemValue_->setText(decodeMem ? formatBytes(*decodeMem) : QStringLiteral("—"));

    recipeLineLabel_->setText(fromArchivePath(description.recipe));

    if (filterEdit_ != nullptr) {
        const QSignalBlocker blocker(filterEdit_);
        filterEdit_->clear();
    }
    browserModel_->setListing(listing);
    navBar_->setVisible(true);
    onNavigationChanged();
    emit archiveStateChanged();
}

void BrowsePage::clearArchiveView() {
    filterDebounceTimer_->stop();
    archiveLoaded_ = false;
    loadedArchivePath_.clear();
    loadedSeedHex_.clear();
    loadedFileCount_ = 0;

    versionBadge_->setText(QStringLiteral("未加载"));
    ratioBadge_->setText(QStringLiteral("—"));
    sizeRatioValue_->setText(QStringLiteral("—"));
    ratioBar_->setValue(0);

    seedBadge_->setText(QStringLiteral("—"));
    tierValue_->setText(QStringLiteral("—"));
    countsValue_->setText(QStringLiteral("—"));
    genFramesValue_->setText(QStringLiteral("—"));
    decodeMemValue_->setText(QStringLiteral("—"));
    recipeLineLabel_->setText(QStringLiteral("—"));

    if (filterEdit_ != nullptr) {
        const QSignalBlocker blocker(filterEdit_);
        filterEdit_->clear();
    }

    browserModel_->clear();
    navBar_->setVisible(false);
    tableStack_->setCurrentIndex(0);
    updateSelectionCountLabel();
    updateActionStates();
    emit archiveStateChanged();
}

void BrowsePage::setRunning(bool running) {
    running_ = running;
    archivePathEdit_->setEnabled(!running);
    browseButton_->setEnabled(!running);
    updateActionStates();
}

void BrowsePage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    copySeedButton_->setIcon(makeIcon(IconKind::Copy, tokens_.textSecondary, 12));
    proxyModel_->setIcons(makeIcon(IconKind::Folder, tokens_.accentFg, 15),
                          makeIcon(IconKind::File, tokens_.textMuted, 15));
}

void BrowsePage::dragEnterEvent(QDragEnterEvent *event) {
    if (event == nullptr) {
        return;
    }
    if (running_ || !event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile() &&
            url.toLocalFile().endsWith(QStringLiteral(".sarc"), Qt::CaseInsensitive)) {
            event->acceptProposedAction();
            return;
        }
    }
    event->ignore();
}

void BrowsePage::dropEvent(QDropEvent *event) {
    if (running_ || event == nullptr || !event->mimeData()->hasUrls()) {
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            const QString path = url.toLocalFile();
            if (path.endsWith(QStringLiteral(".sarc"), Qt::CaseInsensitive)) {
                openArchivePath(path, true);
                event->acceptProposedAction();
                return;
            }
        }
    }
}

bool BrowsePage::eventFilter(QObject *watched, QEvent *event) {
    if (watched == fileTableView_ && event != nullptr && event->type() == QEvent::KeyPress) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Backspace) {
            if (browserModel_->canGoUp() || browserModel_->isSearching()) {
                onUpClicked();
                return true;
            }
        } else if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (fileTableView_->selectionModel() != nullptr) {
                const QModelIndexList rows =
                    fileTableView_->selectionModel()->selectedRows(ArchiveBrowserModel::ColumnName);
                if (rows.size() == 1) {
                    const QModelIndex src = proxyModel_->mapToSource(rows.front());
                    if (browserModel_->isDirectoryAt(src.row())) {
                        onRowActivated(rows.front());
                        return true;
                    }
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void BrowsePage::onBrowseArchiveClicked() {
    const QString current = archivePathEdit_->text().trimmed();
    const QString startDir =
        current.isEmpty() ? QDir::homePath() : QFileInfo(current).absolutePath();
    const QString selected =
        QFileDialog::getOpenFileName(this, QStringLiteral("选择 SeedArc 归档文件"), startDir,
                                     QStringLiteral("SeedArc 归档 (*.sarc);;所有文件 (*)"));
    if (selected.isEmpty()) {
        return;
    }
    openArchivePath(selected, true);
}

void BrowsePage::onArchivePathEdited() {
    const QString current = archivePathEdit_->text().trimmed();
    if (archiveLoaded_ && current != loadedArchivePath_) {
        clearArchiveView();
    }
    updateActionStates();
}

void BrowsePage::onRefreshClicked() {
    if (running_) {
        return;
    }
    const QString path = archivePathEdit_->text().trimmed();
    if (path.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未指定归档"),
                             QStringLiteral("请先选择或输入一个 .sarc 归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    emit inspectRequested(path);
}

void BrowsePage::onVerifyClicked() {
    if (running_) {
        return;
    }
    const QString path = archivePathEdit_->text().trimmed();
    if (path.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未指定归档"),
                             QStringLiteral("请先选择或输入要校验的 .sarc 归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    emit verifyRequested(path);
}

void BrowsePage::onExtractAllClicked() {
    if (running_) {
        return;
    }
    const QString path = archivePathEdit_->text().trimmed();
    if (path.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未指定归档"),
                             QStringLiteral("请先选择或输入要解压的 .sarc 归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    emit extractRequested(path, {});
}

void BrowsePage::onExtractSelectedClicked() {
    if (running_) {
        return;
    }
    const QString path = archivePathEdit_->text().trimmed();
    if (path.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未指定归档"),
                             QStringLiteral("请先选择或输入要解压的 .sarc 归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    const QStringList selected = selectedArchivePaths();
    if (selected.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("未选择文件"),
                                 QStringLiteral("请先在文件列表中选择至少一项要解压的文件。"));
        return;
    }
    emit extractRequested(path, selected);
}

void BrowsePage::onCopySeedClicked() {
    if (loadedSeedHex_.isEmpty()) {
        return;
    }
    if (QClipboard *cb = QApplication::clipboard(); cb != nullptr) {
        cb->setText(loadedSeedHex_);
    }
    copySeedButton_->setText(QStringLiteral("已复制"));
    QPointer<QPushButton> btn(copySeedButton_);
    QTimer::singleShot(1500, this, [btn]() {
        if (btn != nullptr) {
            btn->setText(QStringLiteral("复制 Seed"));
        }
    });
}

void BrowsePage::onFilterTextChanged(const QString &text) {
    if (!archiveLoaded_) {
        return;
    }
    if (text.trimmed().isEmpty()) {
        filterDebounceTimer_->stop();
        browserModel_->setSearchFilter(QString{});
        return;
    }
    filterDebounceTimer_->start();
}

void BrowsePage::onTableSelectionChanged() {
    updateSelectionCountLabel();
    updateActionStates();
}

void BrowsePage::onRowActivated(const QModelIndex &proxyIndex) {
    if (!archiveLoaded_ || !proxyIndex.isValid()) {
        return;
    }
    const QModelIndex sourceIndex = proxyModel_->mapToSource(proxyIndex);
    if (browserModel_->isParentNavAt(sourceIndex.row())) {
        onUpClicked();
        return;
    }
    if (!browserModel_->isDirectoryAt(sourceIndex.row())) {
        return;
    }
    const QString targetDir = browserModel_->archivePathAt(sourceIndex.row());
    if (browserModel_->isSearching() && filterEdit_ != nullptr) {
        const QSignalBlocker blocker(filterEdit_);
        filterEdit_->clear();
    }
    browserModel_->enterDirectory(targetDir);
}

void BrowsePage::onUpClicked() {
    if (!archiveLoaded_) {
        return;
    }
    if (browserModel_->isSearching()) {
        filterEdit_->clear();
        return;
    }
    browserModel_->goUp();
}

void BrowsePage::onNavigationChanged() {
    if (fileTableView_ != nullptr && fileTableView_->selectionModel() != nullptr) {
        fileTableView_->selectionModel()->clearSelection();
    }
    rebuildBreadcrumbs();
    syncTableStack();
    updateSelectionCountLabel();
    updateActionStates();
}

void BrowsePage::rebuildBreadcrumbs() {
    if (breadcrumbLayout_ == nullptr) {
        return;
    }
    const bool focusWasInBreadcrumbs =
        breadcrumbContainer_ != nullptr && QApplication::focusWidget() != nullptr &&
        breadcrumbContainer_->isAncestorOf(QApplication::focusWidget());

    while (QLayoutItem *item = breadcrumbLayout_->takeAt(0)) {
        if (QWidget *w = item->widget(); w != nullptr) {
            w->deleteLater();
        }
        delete item;
    }

    const bool searching = browserModel_->isSearching();
    upButton_->setEnabled(archiveLoaded_ && (browserModel_->canGoUp() || searching));
    upButton_->setText(searching ? QStringLiteral("← 退出搜索") : QStringLiteral("↑ 上一级"));

    if (!archiveLoaded_) {
        dirSummaryLabel_->clear();
        return;
    }

    if (searching) {
        auto *searchLabel =
            new QLabel(QStringLiteral("全归档搜索：“%1”").arg(browserModel_->searchFilter()),
                       breadcrumbContainer_);
        searchLabel->setProperty("role", QStringLiteral("secondary"));
        breadcrumbLayout_->addWidget(searchLabel);
        breadcrumbLayout_->addStretch(1);
        const QString truncSuffix =
            browserModel_->isSearchTruncated() ? QStringLiteral("+（已截断上限）") : QString();
        dirSummaryLabel_->setText(QStringLiteral("匹配 %1%2 项（%3 文件夹 · %4 文件）")
                                      .arg(browserModel_->rowCount())
                                      .arg(truncSuffix)
                                      .arg(browserModel_->folderCount())
                                      .arg(browserModel_->fileCount()));
        if (focusWasInBreadcrumbs && upButton_->isEnabled()) {
            upButton_->setFocus();
        }
        return;
    }

    QPushButton *lastCrumbBtn = nullptr;
    auto *rootBtn = new QPushButton(QStringLiteral("归档根目录"), breadcrumbContainer_);
    rootBtn->setProperty("variant", QStringLiteral("ghost"));
    rootBtn->setProperty("size", QStringLiteral("sm"));
    const QStringList segments = browserModel_->breadcrumbSegments();
    if (segments.isEmpty()) {
        QFont f = rootBtn->font();
        f.setWeight(QFont::DemiBold);
        rootBtn->setFont(f);
    }
    connect(rootBtn, &QPushButton::clicked, this,
            [this]() { browserModel_->enterDirectory(QString{}); });
    breadcrumbLayout_->addWidget(rootBtn);
    lastCrumbBtn = rootBtn;

    // Collapse deep middle segments so the breadcrumb bar never clips at 980px window width.
    constexpr qsizetype kMaxVisibleTailSegments = 3;
    qsizetype startIdx = 0;
    QString accum;
    if (segments.size() > kMaxVisibleTailSegments) {
        startIdx = segments.size() - kMaxVisibleTailSegments;
        for (qsizetype i = 0; i < startIdx; ++i) {
            if (!accum.isEmpty()) {
                accum.append(QLatin1Char('/'));
            }
            accum.append(segments[i]);
        }
        auto *sep = new QLabel(QStringLiteral("›"), breadcrumbContainer_);
        sep->setProperty("role", QStringLiteral("muted"));
        breadcrumbLayout_->addWidget(sep);

        auto *ellipsisBtn = new QPushButton(QStringLiteral("…"), breadcrumbContainer_);
        ellipsisBtn->setProperty("variant", QStringLiteral("ghost"));
        ellipsisBtn->setProperty("size", QStringLiteral("sm"));
        ellipsisBtn->setToolTip(QStringLiteral("跳转到 %1").arg(accum));
        const QString collapsedTarget = accum;
        connect(ellipsisBtn, &QPushButton::clicked, this,
                [this, collapsedTarget]() { browserModel_->enterDirectory(collapsedTarget); });
        breadcrumbLayout_->addWidget(ellipsisBtn);
    }

    for (qsizetype i = startIdx; i < segments.size(); ++i) {
        if (!accum.isEmpty()) {
            accum.append(QLatin1Char('/'));
        }
        accum.append(segments[i]);

        auto *sep = new QLabel(QStringLiteral("›"), breadcrumbContainer_);
        sep->setProperty("role", QStringLiteral("muted"));
        breadcrumbLayout_->addWidget(sep);

        auto *segBtn = new QPushButton(segments[i], breadcrumbContainer_);
        segBtn->setProperty("variant", QStringLiteral("ghost"));
        segBtn->setProperty("size", QStringLiteral("sm"));
        if (i + 1 == segments.size()) {
            QFont f = segBtn->font();
            f.setWeight(QFont::DemiBold);
            segBtn->setFont(f);
        }
        const QString targetPath = accum;
        connect(segBtn, &QPushButton::clicked, this,
                [this, targetPath]() { browserModel_->enterDirectory(targetPath); });
        breadcrumbLayout_->addWidget(segBtn);
        lastCrumbBtn = segBtn;
    }
    breadcrumbLayout_->addStretch(1);

    if (focusWasInBreadcrumbs && lastCrumbBtn != nullptr) {
        lastCrumbBtn->setFocus();
    }

    dirSummaryLabel_->setText(QStringLiteral("%1 个文件夹 · %2 个文件")
                                  .arg(browserModel_->folderCount())
                                  .arg(browserModel_->fileCount()));
}

void BrowsePage::syncTableStack() {
    if (!archiveLoaded_) {
        tableStack_->setCurrentIndex(0);
        return;
    }
    if (browserModel_->folderCount() == 0 && browserModel_->fileCount() == 0) {
        emptyDirUpButton_->setVisible(browserModel_->canGoUp() || browserModel_->isSearching());
        emptyDirUpButton_->setText(browserModel_->isSearching() ? QStringLiteral("← 清空搜索")
                                                                : QStringLiteral("← 返回上一级"));
        tableStack_->setCurrentIndex(2);
    } else {
        tableStack_->setCurrentIndex(1);
    }
}

void BrowsePage::updateActionStates() {
    const bool hasPath = !archivePathEdit_->text().trimmed().isEmpty();
    const int selectedCount = selectedRowCount();

    refreshButton_->setEnabled(!running_ && hasPath);
    verifyButton_->setEnabled(!running_ && hasPath);
    extractAllButton_->setEnabled(!running_ && hasPath);
    extractSelectedButton_->setEnabled(!running_ && archiveLoaded_ && selectedCount > 0);
    copySeedButton_->setEnabled(archiveLoaded_ && !loadedSeedHex_.isEmpty());

    if (selectedCount > 0) {
        extractSelectedButton_->setText(QStringLiteral("解压所选 (%1)").arg(selectedCount));
    } else {
        extractSelectedButton_->setText(QStringLiteral("解压所选"));
    }
}

void BrowsePage::updateSelectionCountLabel() {
    if (!archiveLoaded_) {
        selectionCountLabel_->setText(QStringLiteral("未加载归档"));
        return;
    }
    const int visibleEntries = browserModel_->folderCount() + browserModel_->fileCount();
    const int selectedCount = selectedRowCount();

    if (browserModel_->isSearching()) {
        selectionCountLabel_->setText(
            QStringLiteral("已选 %1 项 / 命中 %2 项").arg(selectedCount).arg(visibleEntries));
    } else {
        selectionCountLabel_->setText(
            QStringLiteral("已选 %1 项 / 当前 %2 项").arg(selectedCount).arg(visibleEntries));
    }
}

int BrowsePage::selectedRowCount() const { return static_cast<int>(selectedArchivePaths().size()); }

QStringList BrowsePage::selectedArchivePaths() const {
    QStringList paths;
    if (!archiveLoaded_ || fileTableView_ == nullptr ||
        fileTableView_->selectionModel() == nullptr) {
        return paths;
    }
    const QModelIndexList selectedRows =
        fileTableView_->selectionModel()->selectedRows(ArchiveBrowserModel::ColumnName);
    paths.reserve(selectedRows.size());
    for (const QModelIndex &proxyIndex : selectedRows) {
        const QModelIndex sourceIndex = proxyModel_->mapToSource(proxyIndex);
        if (browserModel_->isParentNavAt(sourceIndex.row())) {
            continue;
        }
        const QString archivePath = browserModel_->archivePathAt(sourceIndex.row());
        if (!archivePath.isEmpty()) {
            paths.push_back(archivePath);
        }
    }
    return paths;
}

} // namespace seedarc::gui
