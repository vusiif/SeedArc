// SPDX-License-Identifier: GPL-3.0-or-later
#include "pack_page.hpp"

#include "compression_strategy_widget.hpp"
#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QAbstractItemView>
#include <QComboBox>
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
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QScrollArea>
#include <QSize>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStyle>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <array>
#include <filesystem>
#include <system_error>

namespace seedarc::gui {

namespace {

constexpr int kCtrlPaneWidth = 320;
constexpr int kCanvasBarMinHeight = 42;
constexpr int kPrimaryBtnMinHeight = 36;

constexpr int kColKindWidth = 64;
constexpr int kColArchivePathWidth = 200;
constexpr int kColSizeWidth = 136;

void setCardOverridden(QFrame *card, bool overridden) {
    if (card == nullptr) {
        return;
    }
    if (card->property("overridden").toBool() == overridden) {
        return;
    }
    card->setProperty("overridden", overridden);
    repolish(card);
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

} // namespace

PackPage::PackPage(QWidget *parent)
    : QWidget(parent), queueModel_(new PackQueueModel(this)),
      tokens_(themeTokens(PaletteId::Cobalt, true)) {
    setAcceptDrops(true);
    setupUi();
    populateRuntimeCombos();
    initializeDefaults(SettingsStore::factoryDefaults());
    updateQueueVisuals();
    updateActionStates();
}

void PackPage::setupUi() {
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(createLeftControlPane(), 0);
    root->addWidget(createRightCanvasPane(), 1);
}

QWidget *PackPage::createLeftControlPane() {
    auto *pane = new QWidget(this);
    pane->setObjectName(QStringLiteral("CtrlPane"));
    pane->setAttribute(Qt::WA_StyledBackground, true);
    pane->setFixedWidth(kCtrlPaneWidth);

    auto *paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);

    // Fixed top action header (never scrolls away)
    auto *ctrlTop = new QWidget(pane);
    ctrlTop->setObjectName(QStringLiteral("CtrlTop"));
    ctrlTop->setAttribute(Qt::WA_StyledBackground, true);

    auto *topLayout = new QVBoxLayout(ctrlTop);
    topLayout->setContentsMargins(13, 12, 13, 10);
    topLayout->setSpacing(9);

    auto *headingRow = new QHBoxLayout();
    headingRow->setContentsMargins(0, 0, 0, 0);
    headingRow->setSpacing(6);

    auto *titleLabel = new QLabel(QStringLiteral("压缩打包"), ctrlTop);
    titleLabel->setProperty("role", QStringLiteral("title"));
    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);

    overrideBadge_ = new QLabel(QStringLiteral("沿用全局默认"), ctrlTop);
    overrideBadge_->setProperty("badge", QStringLiteral("neutral"));
    headingRow->addWidget(overrideBadge_);

    resetJobButton_ = new QPushButton(QStringLiteral("重置"), ctrlTop);
    resetJobButton_->setProperty("variant", QStringLiteral("ghost"));
    resetJobButton_->setProperty("size", QStringLiteral("sm"));
    resetJobButton_->setVisible(false);
    headingRow->addWidget(resetJobButton_);
    topLayout->addLayout(headingRow);

    auto *headingSep = new QFrame(ctrlTop);
    headingSep->setFrameShape(QFrame::HLine);
    headingSep->setObjectName(QStringLiteral("RailSeparator"));
    topLayout->addWidget(headingSep);

    outputPathEdit_ = new QLineEdit(ctrlTop);
    outputPathEdit_->setFont(monoFont());
    outputPathEdit_->setPlaceholderText(QStringLiteral("选择输出的 .sarc 归档路径…"));
    outputPathEdit_->setClearButtonEnabled(true);
    outputPathEdit_->setAccessibleName(QStringLiteral("输出归档路径"));

    auto *outputGroup = new QVBoxLayout();
    outputGroup->setContentsMargins(0, 0, 0, 0);
    outputGroup->setSpacing(4);
    outputGroup->addWidget(
        makeFieldLabel(QStringLiteral("输出归档 (.sarc)"), ctrlTop, outputPathEdit_));

    auto *outputRow = new QHBoxLayout();
    outputRow->setContentsMargins(0, 0, 0, 0);
    outputRow->setSpacing(6);

    browseOutputButton_ = new QPushButton(QStringLiteral("选择"), ctrlTop);
    browseOutputButton_->setAccessibleName(QStringLiteral("选择输出归档路径"));
    outputRow->addWidget(outputPathEdit_, 1);
    outputRow->addWidget(browseOutputButton_, 0);
    outputGroup->addLayout(outputRow);
    topLayout->addLayout(outputGroup);

    startPackButton_ = new QPushButton(QStringLiteral("开始压缩"), ctrlTop);
    startPackButton_->setProperty("variant", QStringLiteral("primary"));
    startPackButton_->setMinimumHeight(kPrimaryBtnMinHeight);
    startPackButton_->setIconSize(QSize(16, 16));
    topLayout->addWidget(startPackButton_);

    paneLayout->addWidget(ctrlTop, 0);

    // Scrollable options cards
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

    // Card 1: Compression Strategy (affects Seed)
    strategyCard_ = new QFrame(scrollContent);
    strategyCard_->setProperty("card", true);
    strategyCard_->setProperty("overridden", false);

    auto *card1Layout = new QVBoxLayout(strategyCard_);
    card1Layout->setContentsMargins(11, 9, 11, 10);
    card1Layout->setSpacing(7);

    auto *card1Header = new QHBoxLayout();
    card1Header->setContentsMargins(0, 0, 0, 0);
    card1Header->setSpacing(6);

    auto *card1Title = new QLabel(QStringLiteral("本次压缩方式"), strategyCard_);
    QFont boldFont = card1Title->font();
    boldFont.setWeight(QFont::DemiBold);
    card1Title->setFont(boldFont);

    auto *seedBadge = new QLabel(QStringLiteral("决定种子"), strategyCard_);
    seedBadge->setProperty("badge", QStringLiteral("accent"));

    auto *revLabel = new QLabel(QStringLiteral("映射修订 4"), strategyCard_);
    revLabel->setProperty("role", QStringLiteral("muted"));
    revLabel->setFont(monoFont(8.5));

    card1Header->addWidget(card1Title);
    card1Header->addWidget(seedBadge);
    card1Header->addStretch(1);
    card1Header->addWidget(revLabel);
    card1Layout->addLayout(card1Header);

    strategyWidget_ = new CompressionStrategyWidget(true, strategyCard_);
    card1Layout->addWidget(strategyWidget_);
    scrollLayout->addWidget(strategyCard_);

    // Card 2: Runtime options (never affects Seed)
    runtimeCard_ = new QFrame(scrollContent);
    runtimeCard_->setProperty("card", true);
    runtimeCard_->setProperty("overridden", false);

    auto *card2Layout = new QVBoxLayout(runtimeCard_);
    card2Layout->setContentsMargins(11, 9, 11, 10);
    card2Layout->setSpacing(7);

    auto *card2Header = new QHBoxLayout();
    card2Header->setContentsMargins(0, 0, 0, 0);
    card2Header->setSpacing(6);

    runtimeFoldButton_ = new QPushButton(QStringLiteral("本次运行参数"), runtimeCard_);
    runtimeFoldButton_->setProperty("variant", QStringLiteral("ghost"));
    runtimeFoldButton_->setProperty("size", QStringLiteral("sm"));
    runtimeFoldButton_->setIconSize(QSize(12, 12));
    runtimeFoldButton_->setFont(boldFont);
    runtimeFoldButton_->setCursor(Qt::PointingHandCursor);

    auto *runtimeBadge = new QLabel(QStringLiteral("不影响种子"), runtimeCard_);
    runtimeBadge->setProperty("badge", QStringLiteral("ok"));

    runtimeFoldStateLabel_ = new QLabel(runtimeCard_);
    runtimeFoldStateLabel_->setProperty("role", QStringLiteral("muted"));

    card2Header->addWidget(runtimeFoldButton_);
    card2Header->addWidget(runtimeBadge);
    card2Header->addStretch(1);
    card2Header->addWidget(runtimeFoldStateLabel_);
    card2Layout->addLayout(card2Header);

    runtimeCollapsedHint_ = new QLabel(runtimeCard_);
    runtimeCollapsedHint_->setProperty("role", QStringLiteral("muted"));
    runtimeCollapsedHint_->setWordWrap(true);
    runtimeCollapsedHint_->setMinimumWidth(0);
    card2Layout->addWidget(runtimeCollapsedHint_);

    runtimeBody_ = new QWidget(runtimeCard_);
    auto *runtimeBodyLayout = new QVBoxLayout(runtimeBody_);
    runtimeBodyLayout->setContentsMargins(0, 2, 0, 0);
    runtimeBodyLayout->setSpacing(7);

    auto *runtimeGrid = new QGridLayout();
    runtimeGrid->setContentsMargins(0, 0, 0, 0);
    runtimeGrid->setHorizontalSpacing(7);
    runtimeGrid->setVerticalSpacing(4);
    runtimeGrid->setColumnStretch(0, 1);
    runtimeGrid->setColumnStretch(1, 1);

    packJobsCombo_ = makeComboBox(runtimeBody_);
    packJobsCombo_->setAccessibleName(QStringLiteral("本次打包线程数"));
    memBudgetCombo_ = makeComboBox(runtimeBody_);
    memBudgetCombo_->setAccessibleName(QStringLiteral("本次内存预算"));

    auto *packJobsLabel =
        makeFieldLabel(QStringLiteral("打包线程 (--jobs)"), runtimeBody_, packJobsCombo_);
    packJobsLabel->setWordWrap(true);
    packJobsLabel->setMinimumWidth(0);
    auto *memBudgetLabel =
        makeFieldLabel(QStringLiteral("内存预算"), runtimeBody_, memBudgetCombo_);
    memBudgetLabel->setWordWrap(true);
    memBudgetLabel->setMinimumWidth(0);

    runtimeGrid->addWidget(packJobsLabel, 0, 0);
    runtimeGrid->addWidget(memBudgetLabel, 0, 1);
    runtimeGrid->addWidget(packJobsCombo_, 1, 0);
    runtimeGrid->addWidget(memBudgetCombo_, 1, 1);
    runtimeBodyLayout->addLayout(runtimeGrid);

    maxFilesEdit_ = new QLineEdit(runtimeBody_);
    maxFilesEdit_->setFont(monoFont());
    maxFilesEdit_->setPlaceholderText(QString::number(seedarc::experimental::default_max_files));
    maxFilesEdit_->setAccessibleName(QStringLiteral("本次最大文件数"));
    runtimeBodyLayout->addWidget(makeFieldLabel(QStringLiteral("本次最大文件数 (--max-files)"),
                                                runtimeBody_, maxFilesEdit_));
    runtimeBodyLayout->addWidget(maxFilesEdit_);

    maxFilesHintLabel_ = new QLabel(runtimeBody_);
    maxFilesHintLabel_->setProperty("role", QStringLiteral("errorHint"));
    maxFilesHintLabel_->setWordWrap(true);
    maxFilesHintLabel_->setMinimumWidth(0);
    maxFilesHintLabel_->setVisible(false);
    runtimeBodyLayout->addWidget(maxFilesHintLabel_);

    runtimeBody_->setVisible(false);
    card2Layout->addWidget(runtimeBody_);
    scrollLayout->addWidget(runtimeCard_);

    // Card 3: Compact result summary (hidden until pack completes)
    resultCard_ = new QFrame(scrollContent);
    resultCard_->setProperty("card", true);
    resultCard_->setVisible(false);

    auto *resultLayout = new QVBoxLayout(resultCard_);
    resultLayout->setContentsMargins(11, 9, 11, 10);
    resultLayout->setSpacing(6);

    auto *resultHeader = new QHBoxLayout();
    resultHeader->setContentsMargins(0, 0, 0, 0);
    auto *resultTitle = new QLabel(QStringLiteral("最近压缩结果"), resultCard_);
    resultTitle->setProperty("role", QStringLiteral("cardTitle"));
    resultRatioBadge_ = new QLabel(QStringLiteral("—"), resultCard_);
    resultRatioBadge_->setProperty("badge", QStringLiteral("accent"));
    resultRatioBadge_->setFont(monoFont(8.5));
    resultHeader->addWidget(resultTitle);
    resultHeader->addStretch(1);
    resultHeader->addWidget(resultRatioBadge_);
    resultLayout->addLayout(resultHeader);

    resultPathValue_ = makeKvValue(resultCard_, true);
    resultSeedValue_ = makeKvValue(resultCard_, true);
    resultCountsValue_ = makeKvValue(resultCard_, true);
    resultSizeValue_ = makeKvValue(resultCard_, true);
    resultWorkersValue_ = makeKvValue(resultCard_);

    resultLayout->addLayout(makeKvRow(QStringLiteral("归档文件"), resultPathValue_, resultCard_));
    resultLayout->addLayout(makeKvRow(QStringLiteral("规范 Seed"), resultSeedValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("文件 / 目录"), resultCountsValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("原始 → 归档"), resultSizeValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("工作线程"), resultWorkersValue_, resultCard_));

    openPackedButton_ = new QPushButton(QStringLiteral("在浏览页打开"), resultCard_);
    openPackedButton_->setProperty("size", QStringLiteral("sm"));
    resultLayout->addWidget(openPackedButton_);
    scrollLayout->addWidget(resultCard_);

    scrollLayout->addStretch(1);
    scrollArea->setWidget(scrollContent);
    paneLayout->addWidget(scrollArea, 1);

    // Wire left pane signals
    connect(resetJobButton_, &QPushButton::clicked, this, &PackPage::resetJobToDefaults);
    connect(browseOutputButton_, &QPushButton::clicked, this, &PackPage::onBrowseOutputClicked);
    connect(outputPathEdit_, &QLineEdit::textChanged, this, [this]() { updateActionStates(); });
    connect(startPackButton_, &QPushButton::clicked, this, &PackPage::onStartPackClicked);
    connect(openPackedButton_, &QPushButton::clicked, this, [this]() {
        if (!running_ && !lastPackedArchivePath_.isEmpty()) {
            emit openArchiveRequested(lastPackedArchivePath_);
        }
    });

    connect(strategyWidget_, &CompressionStrategyWidget::configChanged, this, [this]() {
        updateOverrideVisuals();
        updateActionStates();
        emit jobStateChanged();
    });

    connect(runtimeFoldButton_, &QPushButton::clicked, this, [this]() {
        runtimeExpanded_ = !runtimeExpanded_;
        runtimeBody_->setVisible(runtimeExpanded_);
        runtimeCollapsedHint_->setVisible(!runtimeExpanded_);
        updateRuntimeToggleVisual();
    });

    auto onRuntimeEdited = [this]() {
        if (updatingUi_) {
            return;
        }
        const bool maxFilesValid = parsedMaxFiles().has_value();
        maxFilesEdit_->setProperty("invalid", !maxFilesValid);
        repolish(maxFilesEdit_);
        if (maxFilesValid) {
            maxFilesHintLabel_->setVisible(false);
        } else {
            maxFilesHintLabel_->setText(
                QStringLiteral("最大文件数无效：请输入 1 至 %1 之间的整数。")
                    .arg(seedarc::experimental::max_archive_files));
            maxFilesHintLabel_->setVisible(true);
        }
        updateOverrideVisuals();
        updateRuntimeToggleVisual();
        updateActionStates();
        emit jobStateChanged();
    };
    connect(packJobsCombo_, &QComboBox::currentIndexChanged, this,
            [onRuntimeEdited](int) { onRuntimeEdited(); });
    connect(memBudgetCombo_, &QComboBox::currentIndexChanged, this,
            [onRuntimeEdited](int) { onRuntimeEdited(); });
    connect(maxFilesEdit_, &QLineEdit::textChanged, this,
            [onRuntimeEdited](const QString &) { onRuntimeEdited(); });

    return pane;
}

QWidget *PackPage::createRightCanvasPane() {
    auto *canvas = new QWidget(this);
    canvas->setObjectName(QStringLiteral("CanvasPane"));
    canvas->setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(canvas);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Top bar
    auto *bar = new QWidget(canvas);
    bar->setObjectName(QStringLiteral("CanvasBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setMinimumHeight(kCanvasBarMinHeight);

    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(14, 6, 14, 6);
    barLayout->setSpacing(8);

    auto *barTitle = new QLabel(QStringLiteral("待压缩清单"), bar);
    QFont titleFont = barTitle->font();
    titleFont.setWeight(QFont::DemiBold);
    barTitle->setFont(titleFont);

    queueCountBadge_ = new QLabel(QStringLiteral("0 项"), bar);
    queueCountBadge_->setProperty("badge", QStringLiteral("neutral"));
    queueCountBadge_->setFont(monoFont(8.5));

    addFilesButton_ = new QPushButton(QStringLiteral("+ 添加文件…"), bar);
    addFilesButton_->setProperty("size", QStringLiteral("sm"));

    addFolderButton_ = new QPushButton(QStringLiteral("+ 添加文件夹…"), bar);
    addFolderButton_->setProperty("size", QStringLiteral("sm"));

    removeSelectedButton_ = new QPushButton(QStringLiteral("移除所选"), bar);
    removeSelectedButton_->setProperty("size", QStringLiteral("sm"));

    clearQueueButton_ = new QPushButton(QStringLiteral("清空"), bar);
    clearQueueButton_->setProperty("variant", QStringLiteral("ghost"));
    clearQueueButton_->setProperty("size", QStringLiteral("sm"));

    barLayout->addWidget(barTitle, 0, Qt::AlignVCenter);
    barLayout->addWidget(queueCountBadge_, 0, Qt::AlignVCenter);
    barLayout->addStretch(1);
    barLayout->addWidget(addFilesButton_);
    barLayout->addWidget(addFolderButton_);
    barLayout->addWidget(removeSelectedButton_);
    barLayout->addWidget(clearQueueButton_);
    layout->addWidget(bar, 0);

    // Stacked empty prompt + queue table
    canvasStack_ = new QStackedWidget(canvas);

    auto *emptyPage = new QWidget(canvasStack_);
    auto *emptyLayout = new QVBoxLayout(emptyPage);
    emptyLayout->setContentsMargins(32, 32, 32, 32);

    auto *dropFrame = new QFrame(emptyPage);
    dropFrame->setProperty("card", true);
    auto *dropInner = new QVBoxLayout(dropFrame);
    dropInner->setContentsMargins(28, 36, 28, 36);
    dropInner->setSpacing(8);

    auto *emptyTitle =
        new QLabel(QStringLiteral("拖放文件或文件夹到此处，或点击右上角添加"), dropFrame);
    emptyTitle->setAlignment(Qt::AlignCenter);
    emptyTitle->setProperty("role", QStringLiteral("title"));

    auto *emptySub = new QLabel(
        QStringLiteral("支持单文件、多文件与文件夹混合打包\n"
                       "单目录按其内部路径存储；单文件或多项输入各自按名称存入归档根目录"),
        dropFrame);
    emptySub->setAlignment(Qt::AlignCenter);
    emptySub->setProperty("role", QStringLiteral("muted"));
    emptySub->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);

    dropInner->addWidget(emptyTitle);
    dropInner->addWidget(emptySub);

    emptyLayout->addStretch(1);
    emptyLayout->addWidget(dropFrame, 0, Qt::AlignCenter);
    emptyLayout->addStretch(1);

    queueTable_ = new QTableView(canvasStack_);
    queueTable_->setModel(queueModel_);
    queueTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    queueTable_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    queueTable_->setAlternatingRowColors(true);
    queueTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    queueTable_->setWordWrap(false);
    queueTable_->setShowGrid(false);
    queueTable_->verticalHeader()->setVisible(false);
    queueTable_->verticalHeader()->setDefaultSectionSize(32);
    queueTable_->setAccessibleName(QStringLiteral("待压缩输入清单"));
    queueTable_->installEventFilter(this);
    installFullRowHover(queueTable_);

    auto *header = queueTable_->horizontalHeader();
    header->setStretchLastSection(false);
    header->setHighlightSections(false);
    header->setSectionResizeMode(PackQueueModel::ColumnKind, QHeaderView::Interactive);
    header->setSectionResizeMode(PackQueueModel::ColumnArchivePath, QHeaderView::Interactive);
    header->setSectionResizeMode(PackQueueModel::ColumnSourcePath, QHeaderView::Stretch);
    header->setSectionResizeMode(PackQueueModel::ColumnSize, QHeaderView::Interactive);

    queueTable_->setColumnWidth(PackQueueModel::ColumnKind, kColKindWidth);
    queueTable_->setColumnWidth(PackQueueModel::ColumnArchivePath, kColArchivePathWidth);
    queueTable_->setColumnWidth(PackQueueModel::ColumnSize, kColSizeWidth);

    canvasStack_->addWidget(emptyPage);
    canvasStack_->addWidget(queueTable_);
    canvasStack_->setCurrentIndex(0);
    layout->addWidget(canvasStack_, 1);

    // Bottom queue summary bar
    auto *summaryBar = new QWidget(canvas);
    summaryBar->setObjectName(QStringLiteral("QueueSummaryBar"));
    summaryBar->setAttribute(Qt::WA_StyledBackground, true);

    auto *summaryLayout = new QHBoxLayout(summaryBar);
    summaryLayout->setContentsMargins(14, 8, 14, 8);
    summaryLayout->setSpacing(10);

    queueRuleLabel_ = new QLabel(
        QStringLiteral("单目录存内部路径；单文件或多输入各自按名称存入根目录"), summaryBar);
    queueRuleLabel_->setProperty("role", QStringLiteral("secondary"));
    queueRuleLabel_->setWordWrap(true);

    queueTotalLabel_ = new QLabel(QStringLiteral("合计 0 B"), summaryBar);
    queueTotalLabel_->setFont(monoFont(8.5));
    queueTotalLabel_->setProperty("role", QStringLiteral("secondary"));

    summaryLayout->addWidget(queueRuleLabel_, 1);
    summaryLayout->addWidget(queueTotalLabel_, 0);
    layout->addWidget(summaryBar, 0);

    // Wire right canvas signals
    connect(addFilesButton_, &QPushButton::clicked, this, &PackPage::onAddFilesClicked);
    connect(addFolderButton_, &QPushButton::clicked, this, &PackPage::onAddFolderClicked);
    connect(removeSelectedButton_, &QPushButton::clicked, this, &PackPage::onRemoveSelectedClicked);
    connect(clearQueueButton_, &QPushButton::clicked, this, &PackPage::onClearQueueClicked);
    connect(queueModel_, &PackQueueModel::queueChanged, this, [this]() {
        updateQueueVisuals();
        updateActionStates();
    });
    connect(queueTable_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this]() { updateActionStates(); });

    return canvas;
}

void PackPage::populateRuntimeCombos() {
    populateJobCombo(packJobsCombo_, QStringLiteral("auto (自动)"));
    populateMemBudgetCombo(memBudgetCombo_);
}

void PackPage::applyRuntimeToWidgets(const RuntimeConfig &runtime) {
    updatingUi_ = true;

    selectJobCombo(packJobsCombo_, runtime.packJobs);
    selectMemBudgetCombo(memBudgetCombo_, runtime.memoryBudgetBytes);

    maxFilesEdit_->setText(QString::number(runtime.maxFiles));
    maxFilesEdit_->setProperty("invalid", false);
    repolish(maxFilesEdit_);
    maxFilesHintLabel_->setVisible(false);

    updatingUi_ = false;
}

void PackPage::initializeDefaults(const AppSettings &defaults) {
    defaultCompression_ = defaults.compression;
    defaultRuntime_ = defaults.runtime;
    strategyWidget_->setConfig(defaultCompression_);
    applyRuntimeToWidgets(defaultRuntime_);
    updateOverrideVisuals();
    updateRuntimeToggleVisual();
    updateActionStates();
}

void PackPage::syncDefaults(const AppSettings &previousDefaults, const AppSettings &newDefaults) {
    const bool compMatchedPrev = (strategyWidget_->config() == previousDefaults.compression);
    const bool runMatchedPrev = parsedMaxFiles().has_value() &&
                                currentRuntimeConfig().packRuntimeEquals(previousDefaults.runtime);

    defaultCompression_ = newDefaults.compression;
    defaultRuntime_ = newDefaults.runtime;

    if (compMatchedPrev) {
        strategyWidget_->setConfig(newDefaults.compression);
    }
    if (runMatchedPrev) {
        applyRuntimeToWidgets(newDefaults.runtime);
    }

    updateOverrideVisuals();
    updateRuntimeToggleVisual();
    updateActionStates();
    emit jobStateChanged();
}

void PackPage::resetJobToDefaults() {
    strategyWidget_->setConfig(defaultCompression_);
    applyRuntimeToWidgets(defaultRuntime_);
    updateOverrideVisuals();
    updateRuntimeToggleVisual();
    updateActionStates();
    emit jobStateChanged();
}

void PackPage::setRunning(bool running) {
    running_ = running;
    outputPathEdit_->setEnabled(!running);
    browseOutputButton_->setEnabled(!running);
    resetJobButton_->setEnabled(!running);
    strategyWidget_->setControlsEnabled(!running);
    packJobsCombo_->setEnabled(!running);
    memBudgetCombo_->setEnabled(!running);
    maxFilesEdit_->setEnabled(!running);
    addFilesButton_->setEnabled(!running);
    addFolderButton_->setEnabled(!running);
    openPackedButton_->setEnabled(!running && !lastPackedArchivePath_.isEmpty());
    updateActionStates();
}

void PackPage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    startPackButton_->setIcon(
        makeIcon(IconKind::Pack,
                 startPackButton_->isEnabled() ? tokens_.accentText : tokens_.textMuted, 16));
    strategyWidget_->applyThemeColors(tokens_);
    updateRuntimeToggleVisual();
}

void PackPage::showPackResult(const QString &outputArchivePath,
                              const seedarc::experimental::PackSummary &summary) {
    lastPackedArchivePath_ = outputArchivePath;
    const QString ratioText = formatRatioPercent(summary.archive_bytes, summary.input_bytes);

    resultRatioBadge_->setText(ratioText);
    const QFileInfo fi(outputArchivePath);
    resultPathValue_->setText(fi.fileName().isEmpty() ? outputArchivePath : fi.fileName());
    resultPathValue_->setToolTip(outputArchivePath);
    resultSeedValue_->setText(formatSeedHex(summary.recipe_seed));
    resultCountsValue_->setText(QStringLiteral("%1 文件 / %2 空目录 / %3 帧")
                                    .arg(summary.files)
                                    .arg(summary.empty_directories)
                                    .arg(summary.frames));
    resultSizeValue_->setText(QStringLiteral("%1 → %2").arg(formatBytes(summary.input_bytes),
                                                            formatBytes(summary.archive_bytes)));

    QString workersText = QStringLiteral("%1 线程").arg(summary.jobs.workers);
    if (summary.jobs.automatic && !summary.jobs.limited_by.empty()) {
        workersText.append(
            QStringLiteral("（自动 · %1）").arg(fromArchivePath(summary.jobs.limited_by)));
    }
    resultWorkersValue_->setText(workersText);

    openPackedButton_->setEnabled(!running_ && !lastPackedArchivePath_.isEmpty());
    resultCard_->setVisible(true);
}

CompressionConfig PackPage::currentCompressionConfig() const { return strategyWidget_->config(); }

RuntimeConfig PackPage::currentRuntimeConfig() const {
    RuntimeConfig rt = defaultRuntime_;
    if (packJobsCombo_->currentIndex() > 0) {
        rt.packJobs = packJobsCombo_->currentData(Qt::UserRole).toUInt();
    } else {
        rt.packJobs = std::nullopt;
    }

    if (memBudgetCombo_->currentIndex() > 0) {
        rt.memoryBudgetBytes =
            static_cast<std::uint64_t>(memBudgetCombo_->currentData(Qt::UserRole).toULongLong());
    } else {
        rt.memoryBudgetBytes = std::nullopt;
    }

    if (const auto parsed = parsedMaxFiles(); parsed.has_value()) {
        rt.maxFiles = *parsed;
    }
    return rt;
}

CompressionResolution PackPage::currentCompressionResolution() const {
    return strategyWidget_->lastResolution();
}

bool PackPage::isCompressionOverridden() const {
    return strategyWidget_->config() != defaultCompression_;
}

bool PackPage::isRuntimeOverridden() const {
    return !parsedMaxFiles().has_value() ||
           !currentRuntimeConfig().packRuntimeEquals(defaultRuntime_);
}

bool PackPage::isAnyOverridden() const {
    return isCompressionOverridden() || isRuntimeOverridden();
}

std::optional<std::uint64_t> PackPage::parsedMaxFiles() const {
    const QString text = maxFilesEdit_->text().trimmed();
    if (text.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const qulonglong val = text.toULongLong(&ok);
    if (!ok || val < 1ULL || val > seedarc::experimental::max_archive_files) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(val);
}

void PackPage::dragEnterEvent(QDragEnterEvent *event) {
    if (event == nullptr) {
        return;
    }
    if (running_ || !event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            event->acceptProposedAction();
            return;
        }
    }
    event->ignore();
}

void PackPage::dropEvent(QDropEvent *event) {
    if (running_ || event == nullptr || !event->mimeData()->hasUrls()) {
        return;
    }
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            const QString local = url.toLocalFile();
            if (!local.isEmpty()) {
                paths.push_back(QDir::toNativeSeparators(local));
            }
        }
    }
    if (!paths.isEmpty()) {
        addInputPaths(paths);
        event->acceptProposedAction();
    }
}

bool PackPage::eventFilter(QObject *watched, QEvent *event) {
    if (watched == queueTable_ && !running_ && event != nullptr &&
        event->type() == QEvent::KeyPress) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Delete || keyEvent->key() == Qt::Key_Backspace) {
            onRemoveSelectedClicked();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void PackPage::addInputPaths(const QStringList &paths) {
    const AddPathsResult res = queueModel_->addPathsDetailed(paths);
    QStringList skippedParts;
    if (res.skippedReparseOrSymlink > 0) {
        skippedParts.push_back(
            QStringLiteral("已忽略 %1 个符号链接或重解析点（SeedArc 拒绝此类输入）")
                .arg(res.skippedReparseOrSymlink));
    }
    if (res.skippedMissingOrUnsupported > 0) {
        skippedParts.push_back(QStringLiteral("已忽略 %1 个不存在或不支持的路径")
                                   .arg(res.skippedMissingOrUnsupported));
    }
    queueNotice_ = skippedParts.join(QStringLiteral("；"));

    if (res.added > 0) {
        maybeSuggestOutputPath();
    } else if (!queueNotice_.isEmpty()) {
        updateQueueVisuals();
    }
}

void PackPage::maybeSuggestOutputPath() {
    if (!outputPathEdit_->text().trimmed().isEmpty() || queueModel_->rowCount() == 0) {
        return;
    }
    const auto &items = queueModel_->items();
    if (items.empty()) {
        return;
    }
    const QFileInfo firstInfo(items[0].sourcePath);
    const QString parentDir = firstInfo.absolutePath();
    if (parentDir.isEmpty()) {
        return;
    }
    const QString suggestedName = queueModel_->suggestedArchiveName();
    const std::filesystem::path candidate = toFsPath(parentDir) / toFsPath(suggestedName);
    const QString candidateStr = QDir::toNativeSeparators(fromFsPath(candidate));
    if (!fsPathExists(candidateStr)) {
        outputPathEdit_->setText(candidateStr);
    }
}

void PackPage::updateOverrideVisuals() {
    const bool compOv = isCompressionOverridden();
    const bool runOv = isRuntimeOverridden();
    const bool anyOv = compOv || runOv;

    setCardOverridden(strategyCard_, compOv);
    setCardOverridden(runtimeCard_, runOv);

    overrideBadge_->setText(anyOv ? QStringLiteral("本次已覆盖默认")
                                  : QStringLiteral("沿用全局默认"));
    overrideBadge_->setProperty("badge",
                                anyOv ? QStringLiteral("warn") : QStringLiteral("neutral"));
    repolish(overrideBadge_);

    resetJobButton_->setVisible(anyOv);
}

void PackPage::updateRuntimeToggleVisual() {
    runtimeFoldButton_->setIcon(
        makeIcon(runtimeExpanded_ ? IconKind::ChevronDown : IconKind::ChevronRight,
                 tokens_.textSecondary, 12));

    const RuntimeConfig rt = currentRuntimeConfig();
    const QString jobsText =
        rt.packJobs.has_value() ? QString::number(*rt.packJobs) : QStringLiteral("auto");
    const QString memText = rt.memoryBudgetBytes.has_value()
                                ? formatCompactByteLimit(*rt.memoryBudgetBytes)
                                : QStringLiteral("按档位默认");

    if (!parsedMaxFiles().has_value()) {
        runtimeFoldStateLabel_->setText(runtimeExpanded_ ? QStringLiteral("收起")
                                                         : QStringLiteral("参数无效"));
        runtimeCollapsedHint_->setProperty("role", QStringLiteral("errorHint"));
        repolish(runtimeCollapsedHint_);
        runtimeCollapsedHint_->setText(
            QStringLiteral("最大文件数无效（需 1–%1），请展开修正后才能开始压缩")
                .arg(seedarc::experimental::max_archive_files));
        return;
    }

    if (runtimeExpanded_) {
        runtimeFoldStateLabel_->setText(QStringLiteral("收起"));
    } else {
        runtimeFoldStateLabel_->setText(QStringLiteral("线程 %1").arg(jobsText));
    }

    runtimeCollapsedHint_->setProperty("role", QStringLiteral("muted"));
    repolish(runtimeCollapsedHint_);
    runtimeCollapsedHint_->setText(
        QStringLiteral("线程 %1 · 内存 %2 · 点上方可仅改本次").arg(jobsText, memText));
}

void PackPage::updateQueueVisuals() {
    const int count = queueModel_->rowCount();
    queueCountBadge_->setText(QStringLiteral("%1 项").arg(count));
    canvasStack_->setCurrentIndex(count == 0 ? 0 : 1);

    const bool scanning = queueModel_->isScanning();
    const QString totalStr = formatBytes(queueModel_->totalSizeBytes());
    if (scanning) {
        queueTotalLabel_->setText(QStringLiteral("合计 %1（统计中…）").arg(totalStr));
    } else {
        queueTotalLabel_->setText(queueModel_->anyScanTruncated()
                                      ? QStringLiteral("合计 %1+").arg(totalStr)
                                      : QStringLiteral("合计 %1").arg(totalStr));
    }

    if (queueModel_->hasCollisions()) {
        queueRuleLabel_->setProperty("role", QStringLiteral("errorHint"));
        repolish(queueRuleLabel_);
        queueRuleLabel_->setText(QStringLiteral(
            "检测到归档内路径冲突（存在同名条目或多项输入包含根目录），请先移除冲突项。"));
    } else if (!queueNotice_.isEmpty()) {
        queueRuleLabel_->setProperty("role", QStringLiteral("errorHint"));
        repolish(queueRuleLabel_);
        queueRuleLabel_->setText(queueNotice_);
    } else {
        queueRuleLabel_->setProperty("role", QStringLiteral("secondary"));
        repolish(queueRuleLabel_);
        queueRuleLabel_->setText(
            QStringLiteral("单目录存内部路径；单文件或多输入各自按名称存入根目录"));
    }

    if (count > 0) {
        const QString suffix =
            scanning ? QStringLiteral("…")
                     : (queueModel_->anyScanTruncated() ? QStringLiteral("+") : QString());
        startPackButton_->setText(
            QStringLiteral("开始压缩 (%1 项 · %2%3)").arg(count).arg(totalStr, suffix));
    } else {
        startPackButton_->setText(QStringLiteral("开始压缩"));
    }
}

void PackPage::updateActionStates() {
    const int count = queueModel_->rowCount();
    const bool hasSelection =
        queueTable_->selectionModel() != nullptr &&
        !queueTable_->selectionModel()->selectedRows(PackQueueModel::ColumnKind).isEmpty();

    removeSelectedButton_->setEnabled(!running_ && hasSelection);
    clearQueueButton_->setEnabled(!running_ && count > 0);

    const bool ready = !running_ && count > 0 && !queueModel_->hasCollisions() &&
                       !outputPathEdit_->text().trimmed().isEmpty() && strategyWidget_->isValid() &&
                       parsedMaxFiles().has_value();
    startPackButton_->setEnabled(ready);
    startPackButton_->setIcon(
        makeIcon(IconKind::Pack, ready ? tokens_.accentText : tokens_.textMuted, 16));
}

void PackPage::onBrowseOutputClicked() {
    QString startPath = outputPathEdit_->text().trimmed();
    if (startPath.isEmpty()) {
        if (!queueModel_->items().empty()) {
            const QFileInfo fi(queueModel_->items()[0].sourcePath);
            const QString parent = fi.absolutePath();
            if (!parent.isEmpty()) {
                startPath = QDir::toNativeSeparators(
                    fromFsPath(toFsPath(parent) / toFsPath(queueModel_->suggestedArchiveName())));
            }
        }
        if (startPath.isEmpty()) {
            startPath = QDir::toNativeSeparators(fromFsPath(
                toFsPath(QDir::homePath()) / toFsPath(queueModel_->suggestedArchiveName())));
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
            QStringLiteral("输出文件已存在：\n%1\n\nSeedArc 不会覆盖已有文件，请选择新的文件名。")
                .arg(normalized));
        return;
    }
    outputPathEdit_->setText(normalized);
}

void PackPage::onAddFilesClicked() {
    const QString startDir = queueModel_->items().empty()
                                 ? QDir::homePath()
                                 : QFileInfo(queueModel_->items().back().sourcePath).absolutePath();
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择要压缩的文件"), startDir, QStringLiteral("所有文件 (*)"));
    if (!files.isEmpty()) {
        addInputPaths(files);
    }
}

void PackPage::onAddFolderClicked() {
    const QString startDir = queueModel_->items().empty()
                                 ? QDir::homePath()
                                 : QFileInfo(queueModel_->items().back().sourcePath).absolutePath();
    const QString dir =
        QFileDialog::getExistingDirectory(this, QStringLiteral("选择要压缩的文件夹"), startDir);
    if (!dir.isEmpty()) {
        addInputPaths({QDir::toNativeSeparators(dir)});
    }
}

void PackPage::onRemoveSelectedClicked() {
    if (queueTable_->selectionModel() == nullptr) {
        return;
    }
    const QModelIndexList selected =
        queueTable_->selectionModel()->selectedRows(PackQueueModel::ColumnKind);
    if (selected.isEmpty()) {
        return;
    }
    QList<int> rows;
    rows.reserve(selected.size());
    for (const QModelIndex &idx : selected) {
        rows.push_back(idx.row());
    }
    queueModel_->removeRowsByIndices(rows);
}

void PackPage::onClearQueueClicked() {
    queueNotice_.clear();
    queueModel_->clear();
}

void PackPage::onStartPackClicked() {
    if (running_) {
        return;
    }
    if (queueModel_->rowCount() == 0) {
        QMessageBox::warning(this, QStringLiteral("待压缩清单为空"),
                             QStringLiteral("请先添加至少一个文件或文件夹。"));
        return;
    }
    if (queueModel_->hasCollisions()) {
        QMessageBox::warning(
            this, QStringLiteral("归档内路径冲突"),
            QStringLiteral(
                "待压缩清单中存在同名条目（不区分大小写）或多项输入包含根目录，请先移除冲突项。"));
        return;
    }
    if (!strategyWidget_->isValid()) {
        QMessageBox::warning(this, QStringLiteral("压缩策略无效"),
                             strategyWidget_->lastResolution().errorMessage);
        return;
    }
    const auto maxFilesOpt = parsedMaxFiles();
    if (!maxFilesOpt.has_value()) {
        QMessageBox::warning(this, QStringLiteral("最大文件数无效"),
                             QStringLiteral("请输入 1 至 %1 之间的整数。")
                                 .arg(seedarc::experimental::max_archive_files));
        maxFilesEdit_->setFocus();
        return;
    }

    const QString rawOutput = outputPathEdit_->text().trimmed();
    if (rawOutput.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("未指定输出路径"),
                             QStringLiteral("请指定输出的 .sarc 归档文件路径。"));
        outputPathEdit_->setFocus();
        return;
    }
    const QString outputArchive = QDir::toNativeSeparators(ensureSarcExtension(rawOutput));
    if (outputArchive != rawOutput) {
        outputPathEdit_->setText(outputArchive);
    }
    if (fsPathExists(outputArchive)) {
        QMessageBox::warning(
            this, QStringLiteral("输出文件已存在"),
            QStringLiteral("输出文件已存在：\n%1\n\nSeedArc 不会覆盖已有文件，请更换输出路径。")
                .arg(outputArchive));
        outputPathEdit_->setFocus();
        return;
    }

    PackRequest request;
    request.inputPaths = queueModel_->sourcePaths();
    request.outputArchive = outputArchive;
    request.compression = currentCompressionConfig();
    request.runtime = currentRuntimeConfig();
    request.runtime.maxFiles = *maxFilesOpt;

    emit packRequested(request);
}

} // namespace seedarc::gui
