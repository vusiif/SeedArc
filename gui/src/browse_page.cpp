// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse_page.hpp"

#include "motion.hpp"
#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QBrush>
#include <QClipboard>
#include <QColor>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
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

constexpr int kCtrlPaneWidth = metrics::kCtrlPaneWidth;
constexpr int kCanvasBarMinHeight = metrics::kTopBarMinHeight;
constexpr int kNavBarMinHeight = 36;
constexpr int kFilterEditMinWidth = 140;
constexpr int kFilterEditMaxWidth = 220;
constexpr int kRatioBarHeight = 8;
constexpr int kRatioScale = 1000;
constexpr int kIconBtnWidth = 28;
constexpr int kMinTouchTargetWidth = 24;

constexpr int kStackEmptyUnloaded = 0;
constexpr int kStackFileTable = 1;
constexpr int kStackEmptyOrNoMatch = 2;
constexpr int kStackLoading = 3;

constexpr int kColSizeWidth = 104;
constexpr int kColModifiedWidth = 176;
constexpr int kColGenerationWidth = 36;
constexpr int kColFramesWidth = 56;
constexpr int kColAliasWidth = 72;

QString tierLabelFromRecipe(std::string_view canonicalRecipe) {
    for (const auto &tier : seedarc::experimental::tiers()) {
        if (tier.recipe == canonicalRecipe) {
            return tierDisplayName(tier.name);
        }
    }
    return QStringLiteral("自定义配方");
}

void showThemedDialog(QWidget *parent, QMessageBox::Icon icon, const QString &title,
                      const QString &text) {
    QMessageBox box(icon, title, text, QMessageBox::Ok, parent);
    styleThemedMessageBox(&box, box.button(QMessageBox::Ok));
    box.exec();
}

} // namespace

class ExplorerSortProxyModel final : public ArchiveSortProxyModel {
  public:
    explicit ExplorerSortProxyModel(QObject *parent = nullptr) : ArchiveSortProxyModel(parent) {}

    void setThemeVisuals(const QIcon &folderIcon, const QIcon &fileIcon, const QColor &accentFg) {
        folderIcon_ = folderIcon;
        fileIcon_ = fileIcon;
        accentFg_ = accentFg;
        if (rowCount() > 0) {
            emit dataChanged(index(0, ArchiveBrowserModel::ColumnName),
                             index(rowCount() - 1, ArchiveBrowserModel::ColumnName),
                             {Qt::DecorationRole});
            emit dataChanged(index(0, ArchiveBrowserModel::ColumnFrames),
                             index(rowCount() - 1, ArchiveBrowserModel::ColumnAlias),
                             {Qt::ForegroundRole});
        }
    }

    [[nodiscard]] QVariant data(const QModelIndex &proxyIndex,
                                int role = Qt::DisplayRole) const override {
        if (!proxyIndex.isValid()) {
            return ArchiveSortProxyModel::data(proxyIndex, role);
        }
        if (role == Qt::DecorationRole && proxyIndex.column() == ArchiveBrowserModel::ColumnName) {
            const bool isDir =
                ArchiveSortProxyModel::data(proxyIndex, ArchiveBrowserModel::RoleIsDirectory)
                    .toBool();
            return isDir ? folderIcon_ : fileIcon_;
        }
        if (role == Qt::FontRole) {
            switch (proxyIndex.column()) {
            case ArchiveBrowserModel::ColumnSize:
            case ArchiveBrowserModel::ColumnModified:
            case ArchiveBrowserModel::ColumnGeneration:
            case ArchiveBrowserModel::ColumnFrames:
                return monoFont(9.0);
            default:
                break;
            }
        }
        if (role == Qt::ForegroundRole &&
            (proxyIndex.column() == ArchiveBrowserModel::ColumnAlias ||
             proxyIndex.column() == ArchiveBrowserModel::ColumnFrames)) {
            if (ArchiveSortProxyModel::data(proxyIndex, Qt::DisplayRole).toString() ==
                QStringLiteral("去重副本")) {
                return QBrush(accentFg_);
            }
        }
        return ArchiveSortProxyModel::data(proxyIndex, role);
    }

  private:
    QIcon folderIcon_;
    QIcon fileIcon_;
    QColor accentFg_;
};

BrowsePage::BrowsePage(QWidget *parent)
    : QWidget(parent), browserModel_(new ArchiveBrowserModel(this)),
      proxyModel_(new ExplorerSortProxyModel(this)), filterDebounceTimer_(new QTimer(this)),
      copyFeedbackTimer_(new QTimer(this)), tokens_(themeTokens(PaletteId::Cobalt, true)) {
    setAcceptDrops(true);

    filterDebounceTimer_->setSingleShot(true);
    filterDebounceTimer_->setInterval(150);
    connect(filterDebounceTimer_, &QTimer::timeout, this, [this]() {
        if (archiveLoaded_ && filterEdit_ != nullptr) {
            browserModel_->setSearchFilter(filterEdit_->text());
        }
    });

    copyFeedbackTimer_->setSingleShot(true);
    copyFeedbackTimer_->setInterval(1500);
    connect(copyFeedbackTimer_, &QTimer::timeout, this, &BrowsePage::resetCopySeedFeedback);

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
    topLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace3, metrics::kSpace4,
                                  metrics::kSpace3);
    topLayout->setSpacing(metrics::kSpace3);

    auto *headingRow = new QHBoxLayout();
    headingRow->setContentsMargins(0, 0, 0, 0);
    headingRow->setSpacing(metrics::kSpace2);

    auto *titleLabel = new QLabel(QStringLiteral("浏览 / 解压 / 校验"), ctrlTop);
    titleLabel->setProperty("role", QStringLiteral("pageTitle"));

    versionBadge_ = new QLabel(QStringLiteral("未加载"), ctrlTop);
    versionBadge_->setProperty("badge", QStringLiteral("neutral"));
    versionBadge_->setFont(monoFont(8.5));

    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);
    headingRow->addWidget(versionBadge_);
    topLayout->addLayout(headingRow);

    archivePathEdit_ = new QLineEdit(ctrlTop);
    archivePathEdit_->setFont(monoFont());
    archivePathEdit_->setPlaceholderText(QStringLiteral("选择或拖放 .sarc 归档文件…"));
    archivePathEdit_->setClearButtonEnabled(true);
    archivePathEdit_->setAccessibleName(QStringLiteral("归档文件路径"));

    auto *pathGroup = new QVBoxLayout();
    pathGroup->setContentsMargins(0, 0, 0, 0);
    pathGroup->setSpacing(metrics::kSpace1);
    pathGroup->addWidget(
        makeFieldLabel(QStringLiteral("归档文件 (.sarc)"), ctrlTop, archivePathEdit_));

    auto *pathRow = new QHBoxLayout();
    pathRow->setContentsMargins(0, 0, 0, 0);
    pathRow->setSpacing(metrics::kSpace2);

    browseButton_ = new QPushButton(QStringLiteral("浏览"), ctrlTop);
    browseButton_->setAccessibleName(QStringLiteral("选择归档文件"));

    refreshButton_ = new QPushButton(ctrlTop);
    refreshButton_->setProperty("variant", QStringLiteral("ghost"));
    refreshButton_->setProperty("size", QStringLiteral("sm"));
    refreshButton_->setIconSize(QSize(14, 14));
    refreshButton_->setFixedWidth(kIconBtnWidth);
    refreshButton_->setMinimumHeight(kIconBtnWidth);
    refreshButton_->setStyleSheet(QStringLiteral("QPushButton { padding: 4px; min-width: 28px; }"
                                                 "QPushButton:focus { padding: 4px; }"));
    refreshButton_->setToolTip(QStringLiteral("重新读取归档列表"));
    refreshButton_->setAccessibleName(QStringLiteral("重新读取归档列表"));

    pathRow->addWidget(archivePathEdit_, 1);
    pathRow->addWidget(browseButton_, 0);
    pathRow->addWidget(refreshButton_, 0);
    pathGroup->addLayout(pathRow);
    topLayout->addLayout(pathGroup);

    actionButtonsWidget_ = new QWidget(ctrlTop);
    auto *btnGrid = new QGridLayout(actionButtonsWidget_);
    btnGrid->setContentsMargins(0, 0, 0, 0);
    btnGrid->setHorizontalSpacing(metrics::kSpace2);
    btnGrid->setVerticalSpacing(metrics::kSpace2);
    btnGrid->setColumnStretch(0, 1);
    btnGrid->setColumnStretch(1, 1);

    extractAllButton_ = new QPushButton(QStringLiteral("全部解压"), actionButtonsWidget_);
    extractAllButton_->setProperty("variant", QStringLiteral("primary"));
    extractAllButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);

    extractSelectedButton_ = new QPushButton(QStringLiteral("解压所选"), actionButtonsWidget_);
    extractSelectedButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);

    verifyButton_ = new QPushButton(QStringLiteral("校验归档完整性"), actionButtonsWidget_);
    verifyButton_->setProperty("variant", QStringLiteral("ghost"));
    verifyButton_->setMinimumHeight(32);

    btnGrid->addWidget(extractAllButton_, 0, 0);
    btnGrid->addWidget(extractSelectedButton_, 0, 1);
    btnGrid->addWidget(verifyButton_, 1, 0, 1, 2);
    topLayout->addWidget(actionButtonsWidget_);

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
    scrollLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace3, metrics::kSpace2,
                                     metrics::kSpace4);
    scrollLayout->setSpacing(metrics::kSpace3);

    // Card 1: Compression ratio
    ratioCard_ = new QFrame(scrollContent);
    ratioCard_->setProperty("card", true);
    auto *ratioLayout = new QVBoxLayout(ratioCard_);
    ratioLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                    metrics::kSpace3);
    ratioLayout->setSpacing(metrics::kSpace2);

    auto *ratioHeader = new QHBoxLayout();
    ratioHeader->setContentsMargins(0, 0, 0, 0);
    ratioHeader->setSpacing(metrics::kSpace2);
    auto *ratioTitle = new QLabel(QStringLiteral("压缩效率"), ratioCard_);
    ratioTitle->setProperty("role", QStringLiteral("cardTitle"));

    ratioBadge_ = new QLabel(QStringLiteral("—"), ratioCard_);
    ratioBadge_->setProperty("badge", QStringLiteral("accent"));
    ratioBadge_->setFont(monoFont(8.5));

    ratioHeader->addWidget(ratioTitle);
    ratioHeader->addStretch(1);
    ratioHeader->addWidget(ratioBadge_);
    ratioLayout->addLayout(ratioHeader);

    sizeRatioValue_ = makeKvValue(ratioCard_, true);
    ratioLayout->addLayout(makeKvRow(QStringLiteral("归档 / 原始"), sizeRatioValue_, ratioCard_));

    ratioBar_ = new QProgressBar(ratioCard_);
    ratioBar_->setRange(0, kRatioScale);
    ratioBar_->setValue(0);
    ratioBar_->setTextVisible(false);
    ratioBar_->setFixedHeight(kRatioBarHeight);
    ratioLayout->addWidget(ratioBar_);
    scrollLayout->addWidget(ratioCard_);

    // Card 2: Canonical Seed & Summary
    seedCard_ = new QFrame(scrollContent);
    seedCard_->setProperty("card", true);
    auto *seedLayout = new QVBoxLayout(seedCard_);
    seedLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                   metrics::kSpace3);
    seedLayout->setSpacing(metrics::kSpace2);

    auto *seedTitle = new QLabel(QStringLiteral("规范 Seed 与摘要"), seedCard_);
    seedTitle->setProperty("role", QStringLiteral("cardTitle"));
    seedLayout->addWidget(seedTitle);

    auto *seedActionRow = new QHBoxLayout();
    seedActionRow->setContentsMargins(0, 0, 0, 0);
    seedActionRow->setSpacing(metrics::kSpace2);

    seedBadge_ = new QLabel(QStringLiteral("—"), seedCard_);
    seedBadge_->setProperty("badge", QStringLiteral("neutral"));
    seedBadge_->setFont(monoFont(8.5));
    seedBadge_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);

    copySeedButton_ = new QPushButton(QStringLiteral("复制 Seed"), seedCard_);
    copySeedButton_->setProperty("variant", QStringLiteral("ghost"));
    copySeedButton_->setProperty("size", QStringLiteral("sm"));
    copySeedButton_->setIconSize(QSize(14, 14));
    copySeedButton_->setEnabled(false);
    copySeedButton_->setAccessibleName(QStringLiteral("复制归档的规范 Seed"));

    seedActionRow->addWidget(seedBadge_);
    seedActionRow->addStretch(1);
    seedActionRow->addWidget(copySeedButton_);
    seedLayout->addLayout(seedActionRow);

    tierValue_ = makeKvValue(seedCard_);
    countsValue_ = makeKvValue(seedCard_, true);
    genFramesValue_ = makeKvValue(seedCard_, true);
    decodeMemValue_ = makeKvValue(seedCard_, true);

    seedLayout->addLayout(makeKvRow(QStringLiteral("档位"), tierValue_, seedCard_));
    seedLayout->addLayout(makeKvRow(QStringLiteral("归档内容"), countsValue_, seedCard_));
    seedLayout->addLayout(makeKvRow(QStringLiteral("固实结构"), genFramesValue_, seedCard_));
    seedLayout->addLayout(makeKvRow(QStringLiteral("解包内存预估"), decodeMemValue_, seedCard_));

    recipeLineLabel_ = makeRecipeLineLabel(seedCard_);
    seedLayout->addWidget(recipeLineLabel_);
    scrollLayout->addWidget(seedCard_);

    // Card 3: Recent Archives (shown when no archive is loaded)
    recentCard_ = new QFrame(scrollContent);
    recentCard_->setProperty("card", true);
    auto *recentLayout = new QVBoxLayout(recentCard_);
    recentLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                     metrics::kSpace3);
    recentLayout->setSpacing(metrics::kSpace2);

    auto *recentHeader = new QHBoxLayout();
    recentHeader->setContentsMargins(0, 0, 0, 0);
    recentHeader->setSpacing(metrics::kSpace2);
    auto *recentTitle = new QLabel(QStringLiteral("最近打开"), recentCard_);
    recentTitle->setProperty("role", QStringLiteral("cardTitle"));

    clearRecentButton_ = new QPushButton(QStringLiteral("清空"), recentCard_);
    clearRecentButton_->setProperty("variant", QStringLiteral("ghost"));
    clearRecentButton_->setProperty("size", QStringLiteral("sm"));
    clearRecentButton_->setVisible(false);
    clearRecentButton_->setAccessibleName(QStringLiteral("清空最近打开的归档记录"));

    recentHeader->addWidget(recentTitle);
    recentHeader->addStretch(1);
    recentHeader->addWidget(clearRecentButton_);
    recentLayout->addLayout(recentHeader);

    recentListContainer_ = new QWidget(recentCard_);
    recentListLayout_ = new QVBoxLayout(recentListContainer_);
    recentListLayout_->setContentsMargins(0, 0, 0, 0);
    recentListLayout_->setSpacing(metrics::kSpace1);
    recentLayout->addWidget(recentListContainer_);

    recentEmptyLabel_ = new QLabel(QStringLiteral("暂无最近打开的归档"), recentCard_);
    recentEmptyLabel_->setProperty("role", QStringLiteral("muted"));
    recentEmptyLabel_->setWordWrap(true);
    recentLayout->addWidget(recentEmptyLabel_);
    scrollLayout->addWidget(recentCard_);

    // Card 4: Extraction & verification runtime parameters (always visible)
    extractRuntimeCard_ = new QFrame(scrollContent);
    extractRuntimeCard_->setProperty("card", true);
    auto *rtLayout = new QVBoxLayout(extractRuntimeCard_);
    rtLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                 metrics::kSpace3);
    rtLayout->setSpacing(metrics::kSpace2);

    auto *rtHeader = new QHBoxLayout();
    rtHeader->setContentsMargins(0, 0, 0, 0);
    rtHeader->setSpacing(metrics::kSpace2);
    auto *rtTitle = new QLabel(QStringLiteral("解压与校验参数"), extractRuntimeCard_);
    rtTitle->setProperty("role", QStringLiteral("cardTitle"));

    openSettingsButton_ = new QPushButton(QStringLiteral("调整"), extractRuntimeCard_);
    openSettingsButton_->setProperty("variant", QStringLiteral("ghost"));
    openSettingsButton_->setProperty("size", QStringLiteral("sm"));
    openSettingsButton_->setAccessibleName(QStringLiteral("前往全局设置调整解压与校验参数"));

    rtHeader->addWidget(rtTitle);
    rtHeader->addStretch(1);
    rtHeader->addWidget(openSettingsButton_);
    rtLayout->addLayout(rtHeader);

    runtimeJobsValue_ = makeKvValue(extractRuntimeCard_, true);
    runtimeMemValue_ = makeKvValue(extractRuntimeCard_, true);
    runtimeMaxOutValue_ = makeKvValue(extractRuntimeCard_, true);
    runtimeRecheckValue_ = makeKvValue(extractRuntimeCard_);
    runtimeRecheckValue_->setText(QStringLiteral("开启 (CRC32C)"));

    rtLayout->addLayout(
        makeKvRow(QStringLiteral("解码线程"), runtimeJobsValue_, extractRuntimeCard_));
    rtLayout->addLayout(
        makeKvRow(QStringLiteral("内存预算"), runtimeMemValue_, extractRuntimeCard_));
    rtLayout->addLayout(
        makeKvRow(QStringLiteral("输出上限"), runtimeMaxOutValue_, extractRuntimeCard_));
    rtLayout->addLayout(
        makeKvRow(QStringLiteral("落盘校验"), runtimeRecheckValue_, extractRuntimeCard_));
    scrollLayout->addWidget(extractRuntimeCard_);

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
    connect(clearRecentButton_, &QPushButton::clicked, this,
            &BrowsePage::clearRecentArchivesRequested);
    connect(openSettingsButton_, &QPushButton::clicked, this, &BrowsePage::openSettingsRequested);

    setRuntimeSummary(RuntimeConfig{});
    rebuildRecentList();

    return pane;
}

QWidget *BrowsePage::createRightCanvasPane() {
    auto *canvas = new QWidget(this);
    canvas->setObjectName(QStringLiteral("CanvasPane"));
    canvas->setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(canvas);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Top filter bar (controls left-aligned; middle-right stays open for window dragging)
    auto *bar = new QWidget(canvas);
    bar->setObjectName(QStringLiteral("CanvasBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(kCanvasBarMinHeight);

    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace1,
                                  metrics::kSpace3 + metrics::kCaptionControlsWidth,
                                  metrics::kSpace1);
    barLayout->setSpacing(metrics::kSpace2);

    filterEdit_ = new QLineEdit(bar);
    filterEdit_->setPlaceholderText(QStringLiteral("筛选路径…"));
    filterEdit_->setClearButtonEnabled(true);
    filterEdit_->setMinimumWidth(kFilterEditMinWidth);
    filterEdit_->setMaximumWidth(kFilterEditMaxWidth);
    filterEdit_->setAccessibleName(QStringLiteral("筛选归档内路径"));

    selectionCountLabel_ = new QLabel(QStringLiteral("未加载归档"), bar);
    selectionCountLabel_->setProperty("role", QStringLiteral("muted"));

    barLayout->addWidget(filterEdit_, 0, Qt::AlignVCenter);
    barLayout->addWidget(selectionCountLabel_, 0, Qt::AlignVCenter);
    barLayout->addStretch(1);
    layout->addWidget(bar, 0);

    // Explorer breadcrumb navigation bar (shown when an archive is loaded)
    navBar_ = new QWidget(canvas);
    navBar_->setObjectName(QStringLiteral("NavBar"));
    navBar_->setAttribute(Qt::WA_StyledBackground, true);
    navBar_->setMinimumHeight(kNavBarMinHeight);

    auto *navLayout = new QHBoxLayout(navBar_);
    navLayout->setContentsMargins(metrics::kSpace3, 0, metrics::kSpace4, 0);
    navLayout->setSpacing(metrics::kSpace2);

    upButton_ = new QPushButton(QStringLiteral("上一级"), navBar_);
    upButton_->setProperty("variant", QStringLiteral("ghost"));
    upButton_->setProperty("size", QStringLiteral("sm"));
    upButton_->setIconSize(QSize(14, 14));
    upButton_->setToolTip(QStringLiteral("返回上一级 (Backspace)"));
    navLayout->addWidget(upButton_, 0, Qt::AlignVCenter);

    auto *navSep = new QFrame(navBar_);
    navSep->setFrameShape(QFrame::VLine);
    navSep->setObjectName(QStringLiteral("NavSeparator"));
    navSep->setFixedSize(1, 16);
    navLayout->addWidget(navSep, 0, Qt::AlignVCenter);

    breadcrumbContainer_ = new QWidget(navBar_);
    breadcrumbLayout_ = new QHBoxLayout(breadcrumbContainer_);
    breadcrumbLayout_->setContentsMargins(0, 0, 0, 0);
    breadcrumbLayout_->setSpacing(metrics::kSpace1);
    navLayout->addWidget(breadcrumbContainer_, 1, Qt::AlignVCenter);

    dirSummaryLabel_ = new QLabel(navBar_);
    dirSummaryLabel_->setProperty("role", QStringLiteral("muted"));
    navLayout->addWidget(dirSummaryLabel_, 0, Qt::AlignVCenter);

    navBar_->setVisible(false);
    layout->addWidget(navBar_, 0);

    // Stacked states: 0 = unloaded empty, 1 = table, 2 = empty folder / zero search, 3 = loading
    tableStack_ = new QStackedWidget(canvas);

    // Index 0: Unloaded empty state with dropWell and primary CTA
    auto *emptyPage = new QWidget(tableStack_);
    auto *emptyLayout = new QVBoxLayout(emptyPage);
    emptyLayout->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                    metrics::kSpace8);

    emptyFrame_ = new QFrame(emptyPage);
    emptyFrame_->setProperty("dropWell", true);
    emptyFrame_->setMinimumWidth(380);
    emptyFrame_->setMaximumWidth(460);
    auto *emptyInner = new QVBoxLayout(emptyFrame_);
    emptyInner->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                   metrics::kSpace8);
    emptyInner->setSpacing(metrics::kSpace3);

    emptyIconLabel_ = new QLabel(emptyFrame_);
    emptyIconLabel_->setAlignment(Qt::AlignCenter);
    emptyIconLabel_->setFixedSize(36, 36);

    emptyTitleLabel_ = new QLabel(QStringLiteral("选择或拖放 .sarc 归档"), emptyFrame_);
    emptyTitleLabel_->setAlignment(Qt::AlignCenter);
    emptyTitleLabel_->setProperty("role", QStringLiteral("pageTitle"));

    auto *emptySub = new QLabel(QStringLiteral("支持目录浏览、按需解压与完整性校验"), emptyFrame_);
    emptySub->setAlignment(Qt::AlignCenter);
    emptySub->setProperty("role", QStringLiteral("muted"));
    emptySub->setWordWrap(true);

    emptyOpenButton_ = new QPushButton(QStringLiteral("选择 .sarc 归档…"), emptyFrame_);
    emptyOpenButton_->setProperty("variant", QStringLiteral("primary"));
    emptyOpenButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);
    emptyOpenButton_->setAccessibleName(QStringLiteral("选择要打开的归档文件"));

    emptyInner->addWidget(emptyIconLabel_, 0, Qt::AlignCenter);
    emptyInner->addWidget(emptyTitleLabel_);
    emptyInner->addWidget(emptySub);
    emptyInner->addSpacing(metrics::kSpace1);
    emptyInner->addWidget(emptyOpenButton_, 0, Qt::AlignCenter);

    emptyLayout->addStretch(1);
    emptyLayout->addWidget(emptyFrame_, 0, Qt::AlignCenter);
    emptyLayout->addStretch(1);

    // Index 1: Archive explorer table
    fileTableView_ = new QTableView(tableStack_);
    fileTableView_->setModel(proxyModel_);
    fileTableView_->setSelectionBehavior(QAbstractItemView::SelectRows);
    fileTableView_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    fileTableView_->setSortingEnabled(true);
    fileTableView_->setAlternatingRowColors(true);
    fileTableView_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fileTableView_->setWordWrap(false);
    fileTableView_->setShowGrid(false);
    fileTableView_->setIconSize(QSize(16, 16));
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

    // Index 2: Empty folder / zero search results state
    auto *emptyDirPage = new QWidget(tableStack_);
    auto *emptyDirLayout = new QVBoxLayout(emptyDirPage);
    emptyDirLayout->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                       metrics::kSpace8);

    auto *emptyDirFrame = new QFrame(emptyDirPage);
    emptyDirFrame->setProperty("card", true);
    emptyDirFrame->setMinimumWidth(340);
    emptyDirFrame->setMaximumWidth(440);
    auto *emptyDirInner = new QVBoxLayout(emptyDirFrame);
    emptyDirInner->setContentsMargins(metrics::kSpace6, metrics::kSpace6, metrics::kSpace6,
                                      metrics::kSpace6);
    emptyDirInner->setSpacing(metrics::kSpace3);

    emptyDirIconLabel_ = new QLabel(emptyDirFrame);
    emptyDirIconLabel_->setAlignment(Qt::AlignCenter);
    emptyDirIconLabel_->setFixedSize(32, 32);

    emptyDirTitleLabel_ = new QLabel(QStringLiteral("此文件夹为空"), emptyDirFrame);
    emptyDirTitleLabel_->setAlignment(Qt::AlignCenter);
    emptyDirTitleLabel_->setProperty("role", QStringLiteral("pageTitle"));

    emptyDirSubLabel_ = new QLabel(emptyDirFrame);
    emptyDirSubLabel_->setAlignment(Qt::AlignCenter);
    emptyDirSubLabel_->setProperty("role", QStringLiteral("muted"));
    emptyDirSubLabel_->setWordWrap(true);
    emptyDirSubLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);

    emptyDirUpButton_ = new QPushButton(QStringLiteral("返回上一级"), emptyDirFrame);
    emptyDirUpButton_->setProperty("size", QStringLiteral("sm"));
    emptyDirUpButton_->setIconSize(QSize(14, 14));

    emptyDirInner->addWidget(emptyDirIconLabel_, 0, Qt::AlignCenter);
    emptyDirInner->addWidget(emptyDirTitleLabel_);
    emptyDirInner->addWidget(emptyDirSubLabel_);
    emptyDirInner->addWidget(emptyDirUpButton_, 0, Qt::AlignCenter);

    emptyDirLayout->addStretch(1);
    emptyDirLayout->addWidget(emptyDirFrame, 0, Qt::AlignCenter);
    emptyDirLayout->addStretch(1);

    // Index 3: Loading state
    auto *loadingPage = new QWidget(tableStack_);
    auto *loadingLayout = new QVBoxLayout(loadingPage);
    loadingLayout->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                      metrics::kSpace8);

    auto *loadingFrame = new QFrame(loadingPage);
    loadingFrame->setProperty("card", true);
    loadingFrame->setMinimumWidth(340);
    loadingFrame->setMaximumWidth(440);
    auto *loadingInner = new QVBoxLayout(loadingFrame);
    loadingInner->setContentsMargins(metrics::kSpace6, metrics::kSpace6, metrics::kSpace6,
                                     metrics::kSpace6);
    loadingInner->setSpacing(metrics::kSpace3);

    loadingIconLabel_ = new QLabel(loadingFrame);
    loadingIconLabel_->setAlignment(Qt::AlignCenter);
    loadingIconLabel_->setFixedSize(36, 36);

    auto *loadingTitle = new QLabel(QStringLiteral("正在读取归档…"), loadingFrame);
    loadingTitle->setAlignment(Qt::AlignCenter);
    loadingTitle->setProperty("role", QStringLiteral("pageTitle"));

    loadingSubLabel_ = new QLabel(loadingFrame);
    loadingSubLabel_->setAlignment(Qt::AlignCenter);
    loadingSubLabel_->setProperty("role", QStringLiteral("muted"));
    loadingSubLabel_->setWordWrap(true);
    loadingSubLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    setProseText(loadingSubLabel_, QStringLiteral("正在解析归档头、规范 Seed 与目录索引…"));

    loadingProgressBar_ = new QProgressBar(loadingFrame);
    loadingProgressBar_->setRange(0, 1);
    loadingProgressBar_->setValue(0);
    loadingProgressBar_->setTextVisible(false);
    loadingProgressBar_->setFixedHeight(kRatioBarHeight);
    loadingProgressBar_->setMinimumWidth(220);

    loadingInner->addWidget(loadingIconLabel_, 0, Qt::AlignCenter);
    loadingInner->addWidget(loadingTitle);
    loadingInner->addWidget(loadingSubLabel_);
    loadingInner->addWidget(loadingProgressBar_, 0, Qt::AlignCenter);

    loadingLayout->addStretch(1);
    loadingLayout->addWidget(loadingFrame, 0, Qt::AlignCenter);
    loadingLayout->addStretch(1);

    tableStack_->addWidget(emptyPage);
    tableStack_->addWidget(fileTableView_);
    tableStack_->addWidget(emptyDirPage);
    tableStack_->addWidget(loadingPage);
    tableStack_->setCurrentIndex(kStackEmptyUnloaded);
    layout->addWidget(tableStack_, 1);

    connect(emptyOpenButton_, &QPushButton::clicked, this, &BrowsePage::onBrowseArchiveClicked);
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
        setLoadingState(true, nativePath);
        emit inspectRequested(nativePath);
        if (!running_) {
            setLoadingState(false);
        }
    }
}

void BrowsePage::setArchiveData(const QString &archivePath,
                                const seedarc::experimental::ArchiveDescription &description,
                                const seedarc::experimental::ArchiveListing &listing) {
    filterDebounceTimer_->stop();
    resetCopySeedFeedback();
    loading_ = false;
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
    int ratioBarTarget = 0;
    if (description.expanded_bytes > 0) {
        const double ratio = static_cast<double>(description.archive_bytes) /
                             static_cast<double>(description.expanded_bytes);
        ratioBarTarget =
            std::clamp(static_cast<int>(std::lround(ratio * static_cast<double>(kRatioScale))), 0,
                       kRatioScale);
    }
    ratioBar_->setRange(0, kRatioScale);

    seedBadge_->setText(loadedSeedHex_);
    tierValue_->setText(tierLabelFromRecipe(description.recipe));
    countsValue_->setText(QStringLiteral("%1 文件 · %2 空目录 · %3 别名")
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
    syncArchiveChromeVisibility();
    animateProgressBar(ratioBar_, ratioBarTarget, 240);
    onNavigationChanged();
    emit archiveStateChanged();
}

void BrowsePage::clearArchiveView() {
    filterDebounceTimer_->stop();
    resetCopySeedFeedback();
    loading_ = false;
    archiveLoaded_ = false;
    loadedArchivePath_.clear();
    loadedSeedHex_.clear();
    loadedFileCount_ = 0;

    versionBadge_->setText(QStringLiteral("未加载"));
    ratioBadge_->setText(QStringLiteral("—"));
    sizeRatioValue_->setText(QStringLiteral("—"));
    ratioBar_->setRange(0, kRatioScale);
    animateProgressBar(ratioBar_, 0, 0);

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
    syncArchiveChromeVisibility();
    syncTableStack();
    updateSelectionCountLabel();
    updateActionStates();
    emit archiveStateChanged();
}

void BrowsePage::setRunning(bool running) {
    running_ = running;
    archivePathEdit_->setEnabled(!running);
    browseButton_->setEnabled(!running);
    if (emptyOpenButton_ != nullptr) {
        emptyOpenButton_->setEnabled(!running);
    }
    if (clearRecentButton_ != nullptr) {
        clearRecentButton_->setEnabled(!running);
    }
    if (openSettingsButton_ != nullptr) {
        openSettingsButton_->setEnabled(!running);
    }
    if (recentListContainer_ != nullptr) {
        recentListContainer_->setEnabled(!running);
    }
    if (!running && loading_) {
        loading_ = false;
        syncTableStack();
    }
    updateActionStates();
}

void BrowsePage::setRecentArchives(const QStringList &paths) {
    recentArchivePaths_ = paths;
    rebuildRecentList();
}

void BrowsePage::setRuntimeSummary(const RuntimeConfig &runtime) {
    if (runtimeJobsValue_ != nullptr) {
        runtimeJobsValue_->setText(
            runtime.extractJobs.has_value()
                ? QStringLiteral("%1 线程").arg(static_cast<qulonglong>(*runtime.extractJobs))
                : QStringLiteral("auto"));
    }
    if (runtimeMemValue_ != nullptr) {
        runtimeMemValue_->setText(runtime.memoryBudgetBytes.has_value()
                                      ? formatCompactByteLimit(*runtime.memoryBudgetBytes)
                                      : QStringLiteral("按档位默认"));
    }
    if (runtimeMaxOutValue_ != nullptr) {
        runtimeMaxOutValue_->setText(runtime.maxOutputBytes.has_value()
                                         ? formatCompactByteLimit(*runtime.maxOutputBytes)
                                         : QStringLiteral("不限"));
    }
}

void BrowsePage::setLoadingState(bool loading, const QString &archivePath) {
    loading_ = loading;
    if (loading) {
        updateLoadingVisuals(archivePath);
    }
    syncTableStack();
}

void BrowsePage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    configureLineEditClearIcon(archivePathEdit_, tokens_);
    configureLineEditClearIcon(filterEdit_, tokens_);

    refreshButton_->setIcon(makeIcon(IconKind::Refresh, tokens_.iconMuted, 14));
    copySeedButton_->setIcon(copyFeedbackActive_ ? makeIcon(IconKind::Check, tokens_.ok, 14)
                                                 : makeIcon(IconKind::Copy, tokens_.iconMuted, 14));
    updateUpButtonVisual();

    proxyModel_->setThemeVisuals(makeIcon(IconKind::Folder, tokens_.accentFg, 16),
                                 makeIcon(IconKind::File, tokens_.iconMuted, 16), tokens_.accentFg);

    const qreal dpr = devicePixelRatioF();
    if (emptyIconLabel_ != nullptr) {
        emptyIconLabel_->setPixmap(
            makeIcon(IconKind::Archive, tokens_.iconMuted, 32).pixmap(QSize(32, 32), dpr));
    }
    if (loadingIconLabel_ != nullptr) {
        loadingIconLabel_->setPixmap(
            makeIcon(IconKind::Archive, tokens_.accentFg, 32).pixmap(QSize(32, 32), dpr));
    }
    if (recentListContainer_ != nullptr) {
        const QIcon archiveIcon = makeIcon(IconKind::Archive, tokens_.iconMuted, 14);
        for (auto *btn : recentListContainer_->findChildren<QPushButton *>()) {
            btn->setIcon(archiveIcon);
        }
    }
    updateEmptyDirVisuals();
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
            setDragActive(true);
            return;
        }
    }
    event->ignore();
}

void BrowsePage::dragLeaveEvent(QDragLeaveEvent *event) {
    setDragActive(false);
    QWidget::dragLeaveEvent(event);
}

void BrowsePage::dropEvent(QDropEvent *event) {
    setDragActive(false);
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
        showThemedDialog(this, QMessageBox::Warning, QStringLiteral("未指定归档"),
                         QStringLiteral("请先选择或输入一个 .sarc 归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    setLoadingState(true, path);
    emit inspectRequested(path);
    if (!running_) {
        setLoadingState(false);
    }
}

void BrowsePage::onVerifyClicked() {
    if (running_) {
        return;
    }
    const QString path = archivePathEdit_->text().trimmed();
    if (path.isEmpty()) {
        showThemedDialog(this, QMessageBox::Warning, QStringLiteral("未指定归档"),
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
        showThemedDialog(this, QMessageBox::Warning, QStringLiteral("未指定归档"),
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
        showThemedDialog(this, QMessageBox::Warning, QStringLiteral("未指定归档"),
                         QStringLiteral("请先选择或输入要解压的 .sarc 归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    const QStringList selected = selectedArchivePaths();
    if (selected.isEmpty()) {
        showThemedDialog(this, QMessageBox::Information, QStringLiteral("未选择文件"),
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
    copyFeedbackActive_ = true;
    copySeedButton_->setText(QStringLiteral("已复制"));
    copySeedButton_->setIcon(makeIcon(IconKind::Check, tokens_.ok, 14));
    copySeedButton_->setProperty("copyFeedback", true);
    repolish(copySeedButton_);
    copyFeedbackTimer_->start();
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
    updateUpButtonVisual();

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
        ellipsisBtn->setMinimumWidth(kMinTouchTargetWidth);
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

void BrowsePage::resetCopySeedFeedback() {
    if (copyFeedbackTimer_ != nullptr) {
        copyFeedbackTimer_->stop();
    }
    copyFeedbackActive_ = false;
    if (copySeedButton_ != nullptr) {
        copySeedButton_->setText(QStringLiteral("复制 Seed"));
        copySeedButton_->setIcon(makeIcon(IconKind::Copy, tokens_.iconMuted, 14));
        copySeedButton_->setProperty("copyFeedback", false);
        repolish(copySeedButton_);
    }
}

void BrowsePage::setDragActive(bool active) {
    if (dragActive_ == active) {
        return;
    }
    dragActive_ = active;
    if (emptyFrame_ != nullptr) {
        emptyFrame_->setProperty("dragActive", active);
        repolish(emptyFrame_);
    }
    if (fileTableView_ != nullptr) {
        fileTableView_->setProperty("dragActive", active);
        repolish(fileTableView_);
    }
    if (emptyTitleLabel_ != nullptr) {
        emptyTitleLabel_->setText(active ? QStringLiteral("松开即可打开归档")
                                         : QStringLiteral("选择或拖放 .sarc 归档"));
    }
}

void BrowsePage::rebuildRecentList() {
    if (recentListLayout_ == nullptr || recentListContainer_ == nullptr) {
        return;
    }
    while (QLayoutItem *item = recentListLayout_->takeAt(0)) {
        if (QWidget *w = item->widget(); w != nullptr) {
            w->deleteLater();
        }
        delete item;
    }

    int visibleCount = 0;
    const QIcon archiveIcon = makeIcon(IconKind::Archive, tokens_.iconMuted, 14);
    const QFontMetrics fm(uiFont());
    for (const QString &path : recentArchivePaths_) {
        if (!fsPathExists(path)) {
            continue;
        }
        const QFileInfo fi(path);
        const QString fileName = fi.fileName().isEmpty() ? path : fi.fileName();
        const QString elided = fm.elidedText(fileName, Qt::ElideMiddle, 208);

        auto *btn = new QPushButton(elided, recentListContainer_);
        btn->setProperty("recentItem", true);
        btn->setIcon(archiveIcon);
        btn->setIconSize(QSize(14, 14));
        btn->setCursor(Qt::PointingHandCursor);
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        btn->setMinimumWidth(0);
        const QString sizeStr =
            fi.isFile() ? formatBytes(static_cast<std::uint64_t>(fi.size())) : QString();
        btn->setToolTip(sizeStr.isEmpty() ? path
                                          : QStringLiteral("%1\n大小：%2").arg(path, sizeStr));
        btn->setAccessibleName(QStringLiteral("打开最近归档 %1").arg(fileName));
        connect(btn, &QPushButton::clicked, this, [this, path]() {
            if (!running_) {
                openArchivePath(path, true);
            }
        });
        recentListLayout_->addWidget(btn);
        ++visibleCount;
    }

    const bool hasAny = (visibleCount > 0);
    recentListContainer_->setVisible(hasAny);
    if (recentEmptyLabel_ != nullptr) {
        recentEmptyLabel_->setVisible(!hasAny);
    }
    if (clearRecentButton_ != nullptr) {
        clearRecentButton_->setVisible(hasAny);
    }
}

void BrowsePage::syncArchiveChromeVisibility() {
    if (actionButtonsWidget_ != nullptr) {
        actionButtonsWidget_->setVisible(archiveLoaded_);
    }
    if (ratioCard_ != nullptr) {
        ratioCard_->setVisible(archiveLoaded_);
    }
    if (seedCard_ != nullptr) {
        seedCard_->setVisible(archiveLoaded_);
    }
    if (recentCard_ != nullptr) {
        recentCard_->setVisible(!archiveLoaded_);
    }
    if (filterEdit_ != nullptr) {
        filterEdit_->setVisible(archiveLoaded_);
    }
    if (selectionCountLabel_ != nullptr) {
        selectionCountLabel_->setVisible(archiveLoaded_);
    }
    if (navBar_ != nullptr) {
        navBar_->setVisible(archiveLoaded_);
    }
}

void BrowsePage::updateUpButtonVisual() {
    if (upButton_ == nullptr) {
        return;
    }
    const bool searching = browserModel_->isSearching();
    if (searching) {
        upButton_->setText(QStringLiteral("退出搜索"));
        upButton_->setIcon(makeIcon(IconKind::ArrowLeft, tokens_.iconMuted, 14));
        upButton_->setToolTip(QStringLiteral("退出全归档搜索 (Backspace)"));
    } else {
        upButton_->setText(QStringLiteral("上一级"));
        upButton_->setIcon(makeIcon(IconKind::ArrowUp, tokens_.iconMuted, 14));
        upButton_->setToolTip(QStringLiteral("返回上一级 (Backspace)"));
    }
}

void BrowsePage::updateEmptyDirVisuals() {
    if (emptyDirIconLabel_ == nullptr || emptyDirTitleLabel_ == nullptr ||
        emptyDirSubLabel_ == nullptr || emptyDirUpButton_ == nullptr) {
        return;
    }
    const qreal dpr = devicePixelRatioF();
    if (browserModel_->isSearching()) {
        const QString query =
            filterEdit_ != nullptr ? filterEdit_->text().trimmed() : browserModel_->searchFilter();
        emptyDirIconLabel_->setPixmap(
            makeIcon(IconKind::Info, tokens_.iconMuted, 28).pixmap(QSize(28, 28), dpr));
        emptyDirTitleLabel_->setText(QStringLiteral("未找到匹配的条目"));
        setProseText(emptyDirSubLabel_,
                     QStringLiteral("搜索条件 “%1” 未命中任何文件或文件夹。\n"
                                    "请尝试更换关键词，或清空搜索以返回目录浏览。")
                         .arg(query));
        emptyDirUpButton_->setText(QStringLiteral("清空搜索"));
        emptyDirUpButton_->setIcon(makeIcon(IconKind::Close, tokens_.iconMuted, 14));
        emptyDirUpButton_->setVisible(true);
    } else {
        emptyDirIconLabel_->setPixmap(
            makeIcon(IconKind::Folder, tokens_.iconMuted, 28).pixmap(QSize(28, 28), dpr));
        emptyDirTitleLabel_->setText(QStringLiteral("此文件夹为空"));
        setProseText(emptyDirSubLabel_,
                     browserModel_->canGoUp()
                         ? QStringLiteral("当前归档文件夹内没有包含文件或子目录。")
                         : QStringLiteral("当前归档内没有包含任何文件或子目录。"));
        emptyDirUpButton_->setText(QStringLiteral("返回上一级"));
        emptyDirUpButton_->setIcon(makeIcon(IconKind::ArrowUp, tokens_.iconMuted, 14));
        emptyDirUpButton_->setVisible(browserModel_->canGoUp());
    }
}

void BrowsePage::updateLoadingVisuals(const QString &archivePath) {
    if (loadingSubLabel_ == nullptr) {
        return;
    }
    const QString fileName = QFileInfo(archivePath).fileName();
    if (fileName.isEmpty()) {
        setProseText(loadingSubLabel_, QStringLiteral("正在解析归档头、规范 Seed 与目录索引…"));
    } else {
        setProseText(loadingSubLabel_,
                     QStringLiteral("正在解析 %1 的目录索引与摘要信息…").arg(fileName));
    }
}

void BrowsePage::syncTableStack() {
    if (loadingProgressBar_ != nullptr) {
        if (loading_) {
            loadingProgressBar_->setRange(0, 0);
        } else {
            loadingProgressBar_->setRange(0, 1);
            loadingProgressBar_->setValue(0);
        }
    }
    if (loading_) {
        tableStack_->setCurrentIndex(kStackLoading);
        return;
    }
    if (!archiveLoaded_) {
        tableStack_->setCurrentIndex(kStackEmptyUnloaded);
        return;
    }
    if (browserModel_->folderCount() == 0 && browserModel_->fileCount() == 0) {
        updateEmptyDirVisuals();
        tableStack_->setCurrentIndex(kStackEmptyOrNoMatch);
    } else {
        tableStack_->setCurrentIndex(kStackFileTable);
    }
}

void BrowsePage::updateActionStates() {
    const bool hasPath = !archivePathEdit_->text().trimmed().isEmpty();
    const int selectedCount = selectedRowCount();

    refreshButton_->setEnabled(!running_ && hasPath);
    verifyButton_->setEnabled(!running_ && archiveLoaded_ && hasPath);
    extractAllButton_->setEnabled(!running_ && archiveLoaded_ && hasPath);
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
