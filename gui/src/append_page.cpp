// SPDX-License-Identifier: GPL-3.0-or-later
#include "append_page.hpp"

#include "compression_strategy_widget.hpp"
#include "motion.hpp"
#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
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
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QSize>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>

#include <filesystem>

namespace seedarc::gui {

namespace {

constexpr int kColKindWidth = 64;
constexpr int kColArchivePathWidth = 200;
constexpr int kColSizeWidth = 136;

void showWarningDialog(QWidget *parent, const QString &title, const QString &text) {
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::NoButton, parent);
    box.setTextFormat(Qt::PlainText);
    auto *okBtn = box.addButton(QStringLiteral("确定"), QMessageBox::AcceptRole);
    box.setDefaultButton(okBtn);
    styleThemedMessageBox(&box, okBtn);
    box.exec();
}

} // namespace

AppendPage::AppendPage(QWidget *parent)
    : QWidget(parent), queueModel_(new PackQueueModel(this)),
      tokens_(themeTokens(PaletteId::Cobalt, true)) {
    setAcceptDrops(true);
    setupUi();
    populateRuntimeCombos();
    initializeDefaults(SettingsStore::factoryDefaults());
    applyThemeColors(tokens_);
    updateQueueVisuals();
    updateActionStates();
}

void AppendPage::setupUi() {
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(createLeftControlPane(), 0);
    root->addWidget(createRightCanvasPane(), 1);
}

QWidget *AppendPage::createLeftControlPane() {
    auto *pane = new QWidget(this);
    pane->setObjectName(QStringLiteral("CtrlPane"));
    pane->setAttribute(Qt::WA_StyledBackground, true);
    pane->setFixedWidth(metrics::kCtrlPaneWidth);

    auto *paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);

    // Fixed top header (source archive, output archive, primary button)
    ctrlTop_ = new QWidget(pane);
    ctrlTop_->setObjectName(QStringLiteral("CtrlTop"));
    ctrlTop_->setAttribute(Qt::WA_StyledBackground, true);
    ctrlTop_->setAcceptDrops(true);
    ctrlTop_->installEventFilter(this);

    auto *topLayout = new QVBoxLayout(ctrlTop_);
    topLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                  metrics::kSpace3);
    topLayout->setSpacing(metrics::kSpace3);

    auto *headingRow = new QHBoxLayout();
    headingRow->setContentsMargins(0, 0, 0, 0);
    headingRow->setSpacing(metrics::kSpace2);

    auto *titleLabel = new QLabel(QStringLiteral("追加到归档"), ctrlTop_);
    titleLabel->setProperty("role", QStringLiteral("pageTitle"));
    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);

    auto *modeBadge = new QLabel(QStringLiteral("写出新包"), ctrlTop_);
    modeBadge->setProperty("badge", QStringLiteral("neutral"));
    modeBadge->setToolTip(QStringLiteral("核心库不修改原归档，追加结果写出到新的 .sarc 文件"));
    headingRow->addWidget(modeBadge);
    topLayout->addLayout(headingRow);

    // Source archive input
    sourceArchiveEdit_ = new QLineEdit(ctrlTop_);
    sourceArchiveEdit_->setFont(monoFont());
    sourceArchiveEdit_->setPlaceholderText(QStringLiteral("选择或拖入源 .sarc 归档…"));
    configureLineEditClearIcon(sourceArchiveEdit_, tokens_);
    sourceArchiveEdit_->setAccessibleName(QStringLiteral("源归档路径"));
    sourceArchiveEdit_->setAcceptDrops(true);
    sourceArchiveEdit_->installEventFilter(this);

    auto *sourceGroup = new QVBoxLayout();
    sourceGroup->setContentsMargins(0, 0, 0, 0);
    sourceGroup->setSpacing(metrics::kSpace1);
    sourceGroup->addWidget(
        makeFieldLabel(QStringLiteral("源归档 (.sarc)"), ctrlTop_, sourceArchiveEdit_));

    auto *sourceRow = new QHBoxLayout();
    sourceRow->setContentsMargins(0, 0, 0, 0);
    sourceRow->setSpacing(metrics::kSpace2);

    browseSourceButton_ = new QPushButton(QStringLiteral("选择…"), ctrlTop_);
    browseSourceButton_->setAccessibleName(QStringLiteral("选择源归档文件"));
    sourceRow->addWidget(sourceArchiveEdit_, 1);
    sourceRow->addWidget(browseSourceButton_, 0);
    sourceGroup->addLayout(sourceRow);
    topLayout->addLayout(sourceGroup);

    // Output archive input
    outputPathEdit_ = new QLineEdit(ctrlTop_);
    outputPathEdit_->setFont(monoFont());
    outputPathEdit_->setPlaceholderText(QStringLiteral("新输出 .sarc 路径…"));
    configureLineEditClearIcon(outputPathEdit_, tokens_);
    outputPathEdit_->setAccessibleName(QStringLiteral("追加输出归档路径"));

    auto *outputGroup = new QVBoxLayout();
    outputGroup->setContentsMargins(0, 0, 0, 0);
    outputGroup->setSpacing(metrics::kSpace1);
    outputGroup->addWidget(
        makeFieldLabel(QStringLiteral("新输出归档 (.sarc)"), ctrlTop_, outputPathEdit_));

    auto *outputRow = new QHBoxLayout();
    outputRow->setContentsMargins(0, 0, 0, 0);
    outputRow->setSpacing(metrics::kSpace2);

    browseOutputButton_ = new QPushButton(QStringLiteral("浏览…"), ctrlTop_);
    browseOutputButton_->setAccessibleName(QStringLiteral("浏览新输出归档路径"));
    outputRow->addWidget(outputPathEdit_, 1);
    outputRow->addWidget(browseOutputButton_, 0);
    outputGroup->addLayout(outputRow);
    topLayout->addLayout(outputGroup);

    startAppendButton_ = new QPushButton(QStringLiteral("开始追加"), ctrlTop_);
    startAppendButton_->setProperty("variant", QStringLiteral("primary"));
    startAppendButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);
    startAppendButton_->setIconSize(QSize(16, 16));
    topLayout->addWidget(startAppendButton_);

    paneLayout->addWidget(ctrlTop_, 0);

    // Scrollable cards
    auto *scrollArea = new QScrollArea(pane);
    scrollArea->setObjectName(QStringLiteral("CtrlScroll"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    configureStableVerticalScrollBar(scrollArea);

    auto *scrollContent = new QWidget(scrollArea);
    auto *scrollLayout = new QVBoxLayout(scrollContent);
    scrollLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace2,
                                     metrics::kSpace3);
    scrollLayout->setSpacing(metrics::kSpace3);

    // Card 1: Source archive summary card
    sourceSummaryCard_ = new QFrame(scrollContent);
    sourceSummaryCard_->setProperty("card", true);
    sourceSummaryCard_->setProperty("subtle", true);

    auto *summaryLayout = new QVBoxLayout(sourceSummaryCard_);
    summaryLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                      metrics::kSpace3);
    summaryLayout->setSpacing(metrics::kSpace2);

    auto *summaryHeader = new QHBoxLayout();
    summaryHeader->setContentsMargins(0, 0, 0, 0);
    summaryHeader->setSpacing(metrics::kSpace2);
    auto *summaryTitle = new QLabel(QStringLiteral("源归档摘要"), sourceSummaryCard_);
    summaryTitle->setProperty("role", QStringLiteral("cardTitle"));

    sourceStatusBadge_ = new QLabel(QStringLiteral("未选择"), sourceSummaryCard_);
    sourceStatusBadge_->setProperty("badge", QStringLiteral("neutral"));

    summaryHeader->addWidget(summaryTitle);
    summaryHeader->addStretch(1);
    summaryHeader->addWidget(sourceStatusBadge_);
    summaryLayout->addLayout(summaryHeader);

    sourceGenerationsValue_ = makeKvValue(sourceSummaryCard_, false);
    sourceFilesValue_ = makeKvValue(sourceSummaryCard_, false);
    sourceArchiveBytesValue_ = makeKvValue(sourceSummaryCard_, true);
    sourceLastSeedValue_ = makeKvValue(sourceSummaryCard_, true);
    sourceLastRecipeLabel_ = makeRecipeLineLabel(sourceSummaryCard_);

    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("当前代数"), sourceGenerationsValue_, sourceSummaryCard_));
    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("文件总数"), sourceFilesValue_, sourceSummaryCard_));
    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("归档大小"), sourceArchiveBytesValue_, sourceSummaryCard_));
    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("末代 Seed"), sourceLastSeedValue_, sourceSummaryCard_));
    summaryLayout->addWidget(sourceLastRecipeLabel_);

    sourceErrorLabel_ = new QLabel(sourceSummaryCard_);
    sourceErrorLabel_->setTextFormat(Qt::PlainText);
    sourceErrorLabel_->setProperty("role", QStringLiteral("errorHint"));
    sourceErrorLabel_->setWordWrap(true);
    sourceErrorLabel_->setMinimumWidth(0);
    sourceErrorLabel_->setVisible(false);
    summaryLayout->addWidget(sourceErrorLabel_);

    scrollLayout->addWidget(sourceSummaryCard_);

    // Card 2: Compression Strategy card
    strategyCard_ = new QFrame(scrollContent);
    strategyCard_->setProperty("card", true);

    auto *card2Layout = new QVBoxLayout(strategyCard_);
    card2Layout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                    metrics::kSpace3);
    card2Layout->setSpacing(metrics::kSpace3);

    auto *card2Header = new QHBoxLayout();
    card2Header->setContentsMargins(0, 0, 0, 0);
    card2Header->setSpacing(metrics::kSpace1);

    auto *card2Title = new QLabel(QStringLiteral("新代压缩策略"), strategyCard_);
    card2Title->setProperty("role", QStringLiteral("cardTitle"));

    auto *seedBadge = new QLabel(QStringLiteral("决定种子"), strategyCard_);
    seedBadge->setProperty("badge", QStringLiteral("accent"));

    card2Header->addWidget(card2Title);
    card2Header->addWidget(seedBadge);
    card2Header->addStretch(1);
    card2Layout->addLayout(card2Header);

    strategyWidget_ = new CompressionStrategyWidget(true, strategyCard_);
    strategyWidget_->setInheritModeEnabled(true, QStringLiteral("沿用上一代压缩策略"));
    strategyWidget_->setInheritLastGeneration(true);
    strategyWidget_->setExactTimesVisible(true);
    strategyWidget_->setInheritedRecipePreview({}, std::nullopt,
                                               QStringLiteral("请先选择源归档以查看上一代配方"));
    card2Layout->addWidget(strategyWidget_);
    scrollLayout->addWidget(strategyCard_);

    // Card 3: Runtime options collapsible card
    runtimeCard_ = new QFrame(scrollContent);
    runtimeCard_->setProperty("card", true);

    auto *card3Layout = new QVBoxLayout(runtimeCard_);
    card3Layout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                    metrics::kSpace3);
    card3Layout->setSpacing(metrics::kSpace2);

    auto *card3Header = new QHBoxLayout();
    card3Header->setContentsMargins(0, 0, 0, 0);
    card3Header->setSpacing(metrics::kSpace1);

    runtimeFoldButton_ = new QPushButton(runtimeCard_);
    runtimeFoldButton_->setProperty("variant", QStringLiteral("ghost"));
    runtimeFoldButton_->setProperty("size", QStringLiteral("sm"));
    runtimeFoldButton_->setIconSize(QSize(12, 12));
    runtimeFoldButton_->setFixedSize(28, 24);
    runtimeFoldButton_->setCursor(Qt::PointingHandCursor);
    runtimeFoldButton_->setAccessibleName(QStringLiteral("展开或收起运行参数"));
    runtimeFoldButton_->setToolTip(QStringLiteral("展开或收起运行参数"));

    runtimeTitleLabel_ = new QLabel(QStringLiteral("运行参数"), runtimeCard_);
    runtimeTitleLabel_->setProperty("role", QStringLiteral("cardTitle"));
    runtimeTitleLabel_->setCursor(Qt::PointingHandCursor);
    runtimeTitleLabel_->installEventFilter(this);

    auto *runtimeBadge = new QLabel(QStringLiteral("不影响种子"), runtimeCard_);
    runtimeBadge->setProperty("badge", QStringLiteral("ok"));

    card3Header->addWidget(runtimeFoldButton_, 0, Qt::AlignVCenter);
    card3Header->addWidget(runtimeTitleLabel_, 0, Qt::AlignVCenter);
    card3Header->addWidget(runtimeBadge, 0, Qt::AlignVCenter);
    card3Header->addStretch(1);
    card3Layout->addLayout(card3Header);

    auto *runtimeStack = new QVBoxLayout();
    runtimeStack->setContentsMargins(0, 0, 0, 0);
    runtimeStack->setSpacing(0);

    runtimeCollapsedHint_ = new QLabel(runtimeCard_);
    runtimeCollapsedHint_->setTextFormat(Qt::PlainText);
    runtimeCollapsedHint_->setProperty("role", QStringLiteral("muted"));
    runtimeCollapsedHint_->setWordWrap(true);
    runtimeCollapsedHint_->setMinimumWidth(0);
    runtimeStack->addWidget(runtimeCollapsedHint_);

    runtimeBody_ = new QWidget(runtimeCard_);
    auto *runtimeBodyLayout = new QVBoxLayout(runtimeBody_);
    runtimeBodyLayout->setContentsMargins(0, metrics::kSpace1, 0, 0);
    runtimeBodyLayout->setSpacing(metrics::kSpace3);

    auto *runtimeGrid = new QGridLayout();
    runtimeGrid->setContentsMargins(0, 0, 0, 0);
    runtimeGrid->setHorizontalSpacing(metrics::kSpace2);
    runtimeGrid->setVerticalSpacing(metrics::kSpace1);
    runtimeGrid->setColumnStretch(0, 1);
    runtimeGrid->setColumnStretch(1, 1);

    packJobsCombo_ = makeComboBox(runtimeBody_);
    packJobsCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    packJobsCombo_->setMinimumWidth(0);
    packJobsCombo_->setAccessibleName(QStringLiteral("追加编码线程数"));

    memBudgetCombo_ = makeComboBox(runtimeBody_);
    memBudgetCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    memBudgetCombo_->setMinimumWidth(0);
    memBudgetCombo_->setAccessibleName(QStringLiteral("追加内存预算"));

    auto *packJobsLabel =
        makeFieldLabel(QStringLiteral("打包线程 (--jobs)"), runtimeBody_, packJobsCombo_);
    packJobsLabel->setWordWrap(true);
    packJobsLabel->setMinimumWidth(0);
    packJobsLabel->setAlignment(Qt::AlignLeft | Qt::AlignBottom);

    auto *memBudgetLabel =
        makeFieldLabel(QStringLiteral("内存预算"), runtimeBody_, memBudgetCombo_);
    memBudgetLabel->setWordWrap(true);
    memBudgetLabel->setMinimumWidth(0);
    memBudgetLabel->setAlignment(Qt::AlignLeft | Qt::AlignBottom);

    runtimeGrid->addWidget(packJobsLabel, 0, 0);
    runtimeGrid->addWidget(memBudgetLabel, 0, 1);
    runtimeGrid->addWidget(packJobsCombo_, 1, 0);
    runtimeGrid->addWidget(memBudgetCombo_, 1, 1);
    runtimeBodyLayout->addLayout(runtimeGrid);

    maxFilesEdit_ = new QLineEdit(runtimeBody_);
    maxFilesEdit_->setFont(monoFont());
    maxFilesEdit_->setPlaceholderText(QString::number(seedarc::experimental::default_max_files));
    maxFilesEdit_->setAccessibleName(QStringLiteral("最大文件数上限"));

    maxFilesHintLabel_ = new QLabel(runtimeBody_);
    maxFilesHintLabel_->setTextFormat(Qt::PlainText);
    maxFilesHintLabel_->setProperty("role", QStringLiteral("errorHint"));
    maxFilesHintLabel_->setWordWrap(true);
    maxFilesHintLabel_->setMinimumWidth(0);
    maxFilesHintLabel_->setVisible(false);

    auto *maxFilesGroup =
        makeFieldGroup(QStringLiteral("最大文件数 (--max-files)"), maxFilesEdit_, runtimeBody_);
    maxFilesGroup->addWidget(maxFilesHintLabel_);
    runtimeBodyLayout->addLayout(maxFilesGroup);

    runtimeSection_ = new CollapsibleSection(runtimeBody_, runtimeCard_);
    connect(runtimeSection_, &CollapsibleSection::progressChanged, this, [this](qreal progress) {
        runtimeChevronProgress_ = progress;
        if (runtimeFoldButton_ != nullptr) {
            runtimeFoldButton_->setIcon(
                makeRotatedChevronIcon(runtimeChevronProgress_, tokens_.iconMuted, 12));
        }
        if (runtimeCollapsedHint_ != nullptr && !runtimeExpanded_ && progress <= 0.001) {
            runtimeCollapsedHint_->setVisible(true);
        }
    });
    runtimeSection_->setExpandedImmediate(runtimeExpanded_);
    runtimeCollapsedHint_->setVisible(!runtimeExpanded_);
    runtimeStack->addWidget(runtimeSection_);
    card3Layout->addLayout(runtimeStack);
    scrollLayout->addWidget(runtimeCard_);

    // Card 4: Append result card (hidden until append finishes)
    resultCard_ = new QFrame(scrollContent);
    resultCard_->setProperty("card", true);
    resultCard_->setVisible(false);

    auto *resultLayout = new QVBoxLayout(resultCard_);
    resultLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                     metrics::kSpace3);
    resultLayout->setSpacing(metrics::kSpace2);

    auto *resultHeader = new QHBoxLayout();
    resultHeader->setContentsMargins(0, 0, 0, 0);
    resultHeader->setSpacing(metrics::kSpace2);
    auto *resultTitle = new QLabel(QStringLiteral("追加完成结果"), resultCard_);
    resultTitle->setProperty("role", QStringLiteral("cardTitle"));

    resultGenBadge_ = new QLabel(QStringLiteral("—"), resultCard_);
    resultGenBadge_->setProperty("badge", QStringLiteral("ok"));
    resultGenBadge_->setFont(uiFont(8.5));

    resultHeader->addWidget(resultTitle);
    resultHeader->addStretch(1);
    resultHeader->addWidget(resultGenBadge_);
    resultLayout->addLayout(resultHeader);

    resultPathValue_ = makeKvValue(resultCard_, true);
    resultGenValue_ = makeKvValue(resultCard_, false);
    resultCountsValue_ = makeKvValue(resultCard_, false);
    resultSeedValue_ = makeKvValue(resultCard_, true);
    resultRecipeLabel_ = makeRecipeLineLabel(resultCard_);
    resultSizeValue_ = makeKvValue(resultCard_, true);

    resultLayout->addLayout(makeKvRow(QStringLiteral("新归档"), resultPathValue_, resultCard_));
    resultLayout->addLayout(makeKvRow(QStringLiteral("新增代号"), resultGenValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("新增文件 / 帧"), resultCountsValue_, resultCard_));
    resultLayout->addLayout(makeKvRow(QStringLiteral("规范 Seed"), resultSeedValue_, resultCard_));
    resultLayout->addWidget(resultRecipeLabel_);
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("旧包 → 新包"), resultSizeValue_, resultCard_));

    openOutputButton_ = new QPushButton(QStringLiteral("在浏览页打开"), resultCard_);
    openOutputButton_->setProperty("size", QStringLiteral("sm"));
    resultLayout->addWidget(openOutputButton_);
    scrollLayout->addWidget(resultCard_);

    scrollLayout->addStretch(1);
    scrollArea->setWidget(scrollContent);
    paneLayout->addWidget(scrollArea, 1);

    // Wire left pane signals
    connect(browseSourceButton_, &QPushButton::clicked, this, &AppendPage::onBrowseSourceClicked);
    connect(sourceArchiveEdit_, &QLineEdit::returnPressed, this,
            &AppendPage::onSourcePathCommitted);
    connect(sourceArchiveEdit_, &QLineEdit::editingFinished, this,
            &AppendPage::onSourcePathCommitted);
    connect(sourceArchiveEdit_, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (updatingUi_) {
            return;
        }
        const QString trimmed = text.trimmed();
        if (trimmed.isEmpty()) {
            sourceArchivePath_.clear();
            clearSourceArchiveDescription();
        } else if (sourceLoaded_ && !normalizedArchivePathsEqual(trimmed, sourceArchivePath_)) {
            clearSourceArchiveDescription();
        }
        updateActionStates();
    });

    connect(browseOutputButton_, &QPushButton::clicked, this, &AppendPage::onBrowseOutputClicked);
    connect(outputPathEdit_, &QLineEdit::textChanged, this, [this]() { updateActionStates(); });
    connect(startAppendButton_, &QPushButton::clicked, this, &AppendPage::onStartAppendClicked);
    connect(openOutputButton_, &QPushButton::clicked, this, [this]() {
        if (!running_ && !lastOutputArchivePath_.isEmpty()) {
            emit openArchiveRequested(lastOutputArchivePath_);
        }
    });

    connect(strategyWidget_, &CompressionStrategyWidget::configChanged, this, [this]() {
        updateActionStates();
        emit jobStateChanged();
    });
    connect(strategyWidget_, &CompressionStrategyWidget::inheritLastGenerationChanged, this,
            [this](bool) {
                updateActionStates();
                emit jobStateChanged();
            });

    connect(runtimeFoldButton_, &QPushButton::clicked, this, [this]() {
        runtimeExpanded_ = !runtimeExpanded_;
        if (runtimeExpanded_) {
            runtimeCollapsedHint_->setVisible(false);
        }
        if (runtimeSection_ != nullptr) {
            runtimeSection_->setExpanded(runtimeExpanded_);
        } else {
            runtimeCollapsedHint_->setVisible(!runtimeExpanded_);
        }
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

QWidget *AppendPage::createRightCanvasPane() {
    auto *canvas = new QWidget(this);
    canvas->setObjectName(QStringLiteral("CanvasPane"));
    canvas->setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(canvas);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Top action bar
    auto *bar = new QWidget(canvas);
    bar->setObjectName(QStringLiteral("CanvasBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(metrics::kTopBarMinHeight);

    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace1,
                                  metrics::kSpace3 + metrics::kCaptionControlsWidth,
                                  metrics::kSpace1);
    barLayout->setSpacing(metrics::kSpace2);

    addFilesButton_ = new QPushButton(QStringLiteral("添加文件…"), bar);
    addFilesButton_->setProperty("size", QStringLiteral("sm"));
    addFilesButton_->setIconSize(QSize(14, 14));

    addFolderButton_ = new QPushButton(QStringLiteral("添加文件夹…"), bar);
    addFolderButton_->setProperty("size", QStringLiteral("sm"));
    addFolderButton_->setIconSize(QSize(14, 14));

    queueActionSep_ = new QFrame(bar);
    queueActionSep_->setFrameShape(QFrame::VLine);
    queueActionSep_->setObjectName(QStringLiteral("NavSeparator"));
    queueActionSep_->setFixedHeight(18);

    removeSelectedButton_ = new QPushButton(QStringLiteral("移除所选"), bar);
    removeSelectedButton_->setProperty("variant", QStringLiteral("ghost"));
    removeSelectedButton_->setProperty("size", QStringLiteral("sm"));

    clearQueueButton_ = new QPushButton(QStringLiteral("清空"), bar);
    clearQueueButton_->setProperty("variant", QStringLiteral("ghost"));
    clearQueueButton_->setProperty("size", QStringLiteral("sm"));

    queueCountBadge_ = new QLabel(QStringLiteral("0 项"), bar);
    queueCountBadge_->setProperty("badge", QStringLiteral("neutral"));
    queueCountBadge_->setFont(uiFont(8.5));

    barLayout->addWidget(addFilesButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(addFolderButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(queueActionSep_, 0, Qt::AlignVCenter);
    barLayout->addWidget(removeSelectedButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(clearQueueButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(queueCountBadge_, 0, Qt::AlignVCenter);
    barLayout->addStretch(1);
    layout->addWidget(bar, 0);

    // Stacked empty prompt + queue table
    canvasStack_ = new QStackedWidget(canvas);

    auto *emptyPage = new QWidget(canvasStack_);
    auto *emptyLayout = new QVBoxLayout(emptyPage);
    emptyLayout->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                    metrics::kSpace8);

    dropFrame_ = new QFrame(emptyPage);
    dropFrame_->setProperty("dropWell", true);
    dropFrame_->setProperty("dragActive", false);
    dropFrame_->setMinimumWidth(360);
    dropFrame_->setMaximumWidth(460);
    auto *dropInner = new QVBoxLayout(dropFrame_);
    dropInner->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                  metrics::kSpace8);
    dropInner->setSpacing(metrics::kSpace3);

    emptyDropIconLabel_ = new QLabel(dropFrame_);
    emptyDropIconLabel_->setAlignment(Qt::AlignCenter);
    emptyDropIconLabel_->setFixedSize(36, 36);

    emptyDropTitle_ = new QLabel(QStringLiteral("拖放要追加的文件或文件夹到此处"), dropFrame_);
    emptyDropTitle_->setAlignment(Qt::AlignCenter);
    emptyDropTitle_->setProperty("role", QStringLiteral("title"));

    auto *emptySub = new QLabel(
        QStringLiteral(
            "支持单文件、多文件与文件夹混合追加；与已有归档条目的冲突将在追加时由核心库校验"),
        dropFrame_);
    emptySub->setAlignment(Qt::AlignCenter);
    emptySub->setProperty("role", QStringLiteral("muted"));
    emptySub->setWordWrap(true);

    auto *ctaRow = new QHBoxLayout();
    ctaRow->setContentsMargins(0, metrics::kSpace1, 0, 0);
    ctaRow->setSpacing(metrics::kSpace2);

    emptyAddFilesButton_ = new QPushButton(QStringLiteral("添加文件…"), dropFrame_);
    emptyAddFilesButton_->setProperty("variant", QStringLiteral("primary"));
    emptyAddFilesButton_->setIconSize(QSize(14, 14));

    emptyAddFolderButton_ = new QPushButton(QStringLiteral("添加文件夹…"), dropFrame_);
    emptyAddFolderButton_->setIconSize(QSize(14, 14));

    ctaRow->addStretch(1);
    ctaRow->addWidget(emptyAddFilesButton_);
    ctaRow->addWidget(emptyAddFolderButton_);
    ctaRow->addStretch(1);

    dropInner->addWidget(emptyDropIconLabel_, 0, Qt::AlignCenter);
    dropInner->addWidget(emptyDropTitle_);
    dropInner->addWidget(emptySub);
    dropInner->addLayout(ctaRow);

    emptyLayout->addStretch(1);
    emptyLayout->addWidget(dropFrame_, 0, Qt::AlignCenter);
    emptyLayout->addStretch(1);

    queueTable_ = new QTableView(canvasStack_);
    queueTable_->setProperty("dragActive", false);
    queueTable_->setModel(queueModel_);
    queueTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    queueTable_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    queueTable_->setAlternatingRowColors(true);
    queueTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    queueTable_->setWordWrap(false);
    queueTable_->setShowGrid(false);
    queueTable_->verticalHeader()->setVisible(false);
    queueTable_->verticalHeader()->setDefaultSectionSize(32);
    queueTable_->setAccessibleName(QStringLiteral("待追加输入清单"));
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
    queueSummaryBar_ = new QWidget(canvas);
    queueSummaryBar_->setObjectName(QStringLiteral("QueueSummaryBar"));
    queueSummaryBar_->setAttribute(Qt::WA_StyledBackground, true);

    auto *summaryLayout = new QHBoxLayout(queueSummaryBar_);
    summaryLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace2, metrics::kSpace4,
                                      metrics::kSpace2);
    summaryLayout->setSpacing(metrics::kSpace3);

    queueRuleLabel_ = new QLabel(queueSummaryBar_);
    queueRuleLabel_->setTextFormat(Qt::PlainText);
    queueRuleLabel_->setProperty("role", QStringLiteral("muted"));
    queueRuleLabel_->setWordWrap(true);

    queueTotalLabel_ = new QLabel(QStringLiteral("合计 0 B"), queueSummaryBar_);
    queueTotalLabel_->setTextFormat(Qt::PlainText);
    queueTotalLabel_->setFont(uiFont(8.5));
    queueTotalLabel_->setProperty("role", QStringLiteral("secondary"));

    summaryLayout->addWidget(queueRuleLabel_, 1);
    summaryLayout->addWidget(queueTotalLabel_, 0);
    layout->addWidget(queueSummaryBar_, 0);

    // Wire right canvas signals
    connect(addFilesButton_, &QPushButton::clicked, this, &AppendPage::onAddFilesClicked);
    connect(addFolderButton_, &QPushButton::clicked, this, &AppendPage::onAddFolderClicked);
    connect(emptyAddFilesButton_, &QPushButton::clicked, this, &AppendPage::onAddFilesClicked);
    connect(emptyAddFolderButton_, &QPushButton::clicked, this, &AppendPage::onAddFolderClicked);
    connect(removeSelectedButton_, &QPushButton::clicked, this,
            &AppendPage::onRemoveSelectedClicked);
    connect(clearQueueButton_, &QPushButton::clicked, this, &AppendPage::onClearQueueClicked);
    connect(queueModel_, &PackQueueModel::queueChanged, this, [this]() {
        updateQueueVisuals();
        updateActionStates();
    });
    connect(queueModel_, &PackQueueModel::scanningChanged, this, [this](bool) {
        updateQueueVisuals();
        updateActionStates();
    });
    connect(queueTable_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this]() { updateActionStates(); });

    return canvas;
}

void AppendPage::populateRuntimeCombos() {
    populateJobCombo(packJobsCombo_, QStringLiteral("auto (自动)"));
    populateMemBudgetCombo(memBudgetCombo_);
}

void AppendPage::applyRuntimeToWidgets(const RuntimeConfig &runtime) {
    updatingUi_ = true;

    selectJobCombo(packJobsCombo_, runtime.packJobs);
    selectMemBudgetCombo(memBudgetCombo_, runtime.memoryBudgetBytes);

    maxFilesEdit_->setText(QString::number(runtime.maxFiles));
    maxFilesEdit_->setProperty("invalid", false);
    repolish(maxFilesEdit_);
    maxFilesHintLabel_->setVisible(false);

    updatingUi_ = false;
}

void AppendPage::initializeDefaults(const AppSettings &defaults) {
    defaultRuntime_ = defaults.runtime;
    strategyWidget_->setConfig(defaults.compression);
    strategyWidget_->setInheritLastGeneration(true);
    applyRuntimeToWidgets(defaultRuntime_);
    updateRuntimeToggleVisual();
    updateActionStates();
}

void AppendPage::syncDefaults(const AppSettings &previousDefaults, const AppSettings &newDefaults) {
    const bool compMatchedPrev = (strategyWidget_->config() == previousDefaults.compression);
    const bool runMatchedPrev = parsedMaxFiles().has_value() &&
                                currentRuntimeConfig().packRuntimeEquals(previousDefaults.runtime);

    defaultRuntime_ = newDefaults.runtime;

    if (compMatchedPrev) {
        strategyWidget_->setConfig(newDefaults.compression);
    }
    if (runMatchedPrev) {
        applyRuntimeToWidgets(newDefaults.runtime);
    }

    updateRuntimeToggleVisual();
    updateActionStates();
    emit jobStateChanged();
}

void AppendPage::setSourceArchivePath(const QString &archivePath, bool triggerDescribe) {
    if (running_) {
        return;
    }
    const QString normalized = archivePath.trimmed().isEmpty()
                                   ? QString()
                                   : QDir::toNativeSeparators(archivePath.trimmed());
    sourceArchivePath_ = normalized;

    updatingUi_ = true;
    sourceArchiveEdit_->setText(normalized);
    updatingUi_ = false;

    clearSourceArchiveDescription();
    if (!normalized.isEmpty()) {
        maybeSuggestOutputPath();
        if (triggerDescribe) {
            sourceStatusBadge_->setText(QStringLiteral("读取中"));
            sourceStatusBadge_->setProperty("badge", QStringLiteral("accent"));
            repolish(sourceStatusBadge_);
            emit describeArchiveRequested(normalized);
        }
    }
    updateActionStates();
    emit jobStateChanged();
}

void AppendPage::setSourceArchiveDescription(
    const QString &archivePath, const seedarc::experimental::ArchiveDescription &description) {
    const QString normalized = QDir::toNativeSeparators(archivePath.trimmed());
    if (!normalized.isEmpty() && normalized != sourceArchivePath_) {
        sourceArchivePath_ = normalized;
        updatingUi_ = true;
        sourceArchiveEdit_->setText(normalized);
        updatingUi_ = false;
    }

    sourceLoaded_ = true;
    sourceStatusBadge_->setText(QStringLiteral("已加载"));
    sourceStatusBadge_->setProperty("badge", QStringLiteral("ok"));
    repolish(sourceStatusBadge_);

    sourceGenerationsValue_->setText(QStringLiteral("%1 代").arg(description.generations.size()));
    sourceFilesValue_->setText(QStringLiteral("%1 文件 / %2 空目录")
                                   .arg(description.files)
                                   .arg(description.empty_directories));
    sourceArchiveBytesValue_->setText(formatBytes(description.archive_bytes));
    sourceArchiveBytesValue_->setToolTip(
        plainToolTip(formatBytesDetailed(description.archive_bytes)));
    sourceLastSeedValue_->setText(formatSeedHex(description.recipe_seed));

    const QString recipeText = fromArchivePath(description.recipe);
    sourceLastRecipeLabel_->setText(recipeText.isEmpty() ? QStringLiteral("—") : recipeText);
    sourceErrorLabel_->clear();
    sourceErrorLabel_->setVisible(false);

    strategyWidget_->setInheritedRecipePreview(recipeText, description.recipe_seed,
                                               QStringLiteral("请先选择源归档以查看上一代配方"));

    maybeSuggestOutputPath();
    updateActionStates();
    emit jobStateChanged();
}

void AppendPage::clearSourceArchiveDescription(const QString &errorHint) {
    sourceLoaded_ = false;
    sourceGenerationsValue_->setText(QStringLiteral("—"));
    sourceFilesValue_->setText(QStringLiteral("—"));
    sourceArchiveBytesValue_->setText(QStringLiteral("—"));
    sourceArchiveBytesValue_->setToolTip(QString());
    sourceLastSeedValue_->setText(QStringLiteral("—"));
    sourceLastRecipeLabel_->setText(QStringLiteral("—"));

    const QString trimmedErr = errorHint.trimmed();
    if (!trimmedErr.isEmpty()) {
        sourceStatusBadge_->setText(QStringLiteral("读取失败"));
        sourceStatusBadge_->setProperty("badge", QStringLiteral("err"));
        sourceErrorLabel_->setText(trimmedErr);
        sourceErrorLabel_->setVisible(true);
    } else if (!sourceArchivePath_.isEmpty()) {
        sourceStatusBadge_->setText(QStringLiteral("待读取"));
        sourceStatusBadge_->setProperty("badge", QStringLiteral("neutral"));
        sourceErrorLabel_->clear();
        sourceErrorLabel_->setVisible(false);
    } else {
        sourceStatusBadge_->setText(QStringLiteral("未选择"));
        sourceStatusBadge_->setProperty("badge", QStringLiteral("neutral"));
        sourceErrorLabel_->clear();
        sourceErrorLabel_->setVisible(false);
    }
    repolish(sourceStatusBadge_);

    strategyWidget_->setInheritedRecipePreview({}, std::nullopt,
                                               QStringLiteral("请先选择源归档以查看上一代配方"));

    updateActionStates();
    emit jobStateChanged();
}

void AppendPage::setRunning(bool running) {
    running_ = running;
    if (running) {
        setQueueDragActive(false);
        setSourceDragActive(false);
    }
    sourceArchiveEdit_->setEnabled(!running);
    browseSourceButton_->setEnabled(!running);
    outputPathEdit_->setEnabled(!running);
    browseOutputButton_->setEnabled(!running);
    strategyWidget_->setControlsEnabled(!running);
    packJobsCombo_->setEnabled(!running);
    memBudgetCombo_->setEnabled(!running);
    maxFilesEdit_->setEnabled(!running);
    addFilesButton_->setEnabled(!running);
    addFolderButton_->setEnabled(!running);
    emptyAddFilesButton_->setEnabled(!running);
    emptyAddFolderButton_->setEnabled(!running);
    openOutputButton_->setEnabled(!running && !lastOutputArchivePath_.isEmpty());
    updateActionStates();
}

void AppendPage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    configureLineEditClearIcon(sourceArchiveEdit_, tokens_);
    configureLineEditClearIcon(outputPathEdit_, tokens_);
    startAppendButton_->setIcon(makeIcon(IconKind::Append, tokens_.accentText, 16));
    addFilesButton_->setIcon(makeIcon(IconKind::Plus, tokens_.iconMuted, 14));
    addFolderButton_->setIcon(makeIcon(IconKind::Plus, tokens_.iconMuted, 14));
    emptyDropIconLabel_->setPixmap(makeIcon(IconKind::Append, tokens_.iconMuted, 32)
                                       .pixmap(QSize(32, 32), devicePixelRatioF()));
    emptyAddFilesButton_->setIcon(makeIcon(IconKind::Plus, tokens_.accentText, 14));
    emptyAddFolderButton_->setIcon(makeIcon(IconKind::Folder, tokens_.iconMuted, 14));
    strategyWidget_->applyThemeColors(tokens_);
    updateRuntimeToggleVisual();
}

void AppendPage::showAppendResult(const QString &outputArchivePath,
                                  const seedarc::experimental::AppendSummary &summary) {
    lastOutputArchivePath_ = outputArchivePath;
    const QFileInfo fi(outputArchivePath);
    const QString genBadge = QStringLiteral("第 #%1 代").arg(summary.generation);

    resultGenBadge_->setText(genBadge);
    resultPathValue_->setText(fi.fileName().isEmpty() ? outputArchivePath : fi.fileName());
    resultPathValue_->setToolTip(plainToolTip(outputArchivePath));
    resultGenValue_->setText(summary.recipe_from_last
                                 ? QStringLiteral("%1（沿用上一代）").arg(genBadge)
                                 : QStringLiteral("%1（指定配方）").arg(genBadge));
    resultCountsValue_->setText(
        QStringLiteral("%1 文件 / %2 帧").arg(summary.added.files).arg(summary.added.frames));
    resultSeedValue_->setText(formatSeedHex(summary.added.recipe_seed));

    const QString recipeText = fromArchivePath(summary.added.recipe);
    resultRecipeLabel_->setText(recipeText.isEmpty() ? QStringLiteral("—") : recipeText);

    resultSizeValue_->setText(QStringLiteral("%1 → %2").arg(
        formatBytes(summary.old_archive_bytes), formatBytes(summary.added.archive_bytes)));
    resultSizeValue_->setToolTip(plainToolTip(
        QStringLiteral("%1 → %2").arg(formatBytesDetailed(summary.old_archive_bytes),
                                      formatBytesDetailed(summary.added.archive_bytes))));

    openOutputButton_->setEnabled(!running_ && !lastOutputArchivePath_.isEmpty());
    resultCard_->setVisible(true);
}

QString AppendPage::sourceArchivePath() const { return sourceArchivePath_; }

RuntimeConfig AppendPage::currentRuntimeConfig() const {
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

CompressionResolution AppendPage::currentCompressionResolution() const {
    return strategyWidget_->lastResolution();
}

bool AppendPage::isInheritingLastGeneration() const noexcept {
    return strategyWidget_ != nullptr && strategyWidget_->isInheritingLastGeneration();
}

std::optional<std::uint64_t> AppendPage::parsedMaxFiles() const {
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

void AppendPage::setQueueDragActive(bool active) {
    if (queueDragActive_ == active) {
        return;
    }
    queueDragActive_ = active;
    if (dropFrame_ != nullptr) {
        dropFrame_->setProperty("dragActive", active);
        repolish(dropFrame_);
    }
    if (queueTable_ != nullptr) {
        queueTable_->setProperty("dragActive", active);
        repolish(queueTable_);
    }
    if (emptyDropTitle_ != nullptr) {
        emptyDropTitle_->setText(active ? QStringLiteral("松开即可添加到待追加清单")
                                        : QStringLiteral("拖放要追加的文件或文件夹到此处"));
    }
}

void AppendPage::setSourceDragActive(bool active) {
    if (sourceDragActive_ == active) {
        return;
    }
    sourceDragActive_ = active;
    if (sourceArchiveEdit_ != nullptr) {
        sourceArchiveEdit_->setProperty("dragActive", active);
        repolish(sourceArchiveEdit_);
    }
}

void AppendPage::dragEnterEvent(QDragEnterEvent *event) {
    if (event == nullptr) {
        return;
    }
    if (running_ || !event->mimeData()->hasUrls()) {
        setQueueDragActive(false);
        event->ignore();
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            event->acceptProposedAction();
            setQueueDragActive(true);
            return;
        }
    }
    setQueueDragActive(false);
    event->ignore();
}

void AppendPage::dragLeaveEvent(QDragLeaveEvent *event) {
    setQueueDragActive(false);
    QWidget::dragLeaveEvent(event);
}

void AppendPage::dropEvent(QDropEvent *event) {
    setQueueDragActive(false);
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

bool AppendPage::eventFilter(QObject *watched, QEvent *event) {
    if ((watched == ctrlTop_ || watched == sourceArchiveEdit_) && event != nullptr) {
        if (event->type() == QEvent::DragEnter) {
            auto *dragEv = static_cast<QDragEnterEvent *>(event);
            if (!running_ && extractSingleDroppedSarc(dragEv->mimeData()).has_value()) {
                setSourceDragActive(true);
                dragEv->acceptProposedAction();
                return true;
            }
            if (watched == sourceArchiveEdit_ && dragEv->mimeData()->hasUrls()) {
                dragEv->ignore();
                return true;
            }
        } else if (event->type() == QEvent::DragLeave) {
            setSourceDragActive(false);
        } else if (event->type() == QEvent::Drop) {
            setSourceDragActive(false);
            auto *dropEv = static_cast<QDropEvent *>(event);
            if (!running_) {
                if (const auto sarc = extractSingleDroppedSarc(dropEv->mimeData());
                    sarc.has_value()) {
                    setSourceArchivePath(*sarc, true);
                    dropEv->acceptProposedAction();
                    return true;
                }
            }
            if (watched == sourceArchiveEdit_ && dropEv->mimeData()->hasUrls()) {
                dropEv->ignore();
                return true;
            }
        }
    }

    if (watched == runtimeTitleLabel_ && event != nullptr &&
        event->type() == QEvent::MouseButtonRelease) {
        const auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() == Qt::LeftButton && runtimeFoldButton_ != nullptr) {
            runtimeFoldButton_->click();
            return true;
        }
    }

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

void AppendPage::addInputPaths(const QStringList &paths) {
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

    if (res.added > 0 || !queueNotice_.isEmpty()) {
        updateQueueVisuals();
        updateActionStates();
    }
}

void AppendPage::maybeSuggestOutputPath() {
    if (sourceArchivePath_.isEmpty()) {
        return;
    }
    const QString currentOutput = outputPathEdit_->text().trimmed();
    if (!currentOutput.isEmpty() && currentOutput != lastAutoSuggestedOutput_) {
        return;
    }
    const QString suggested =
        suggestDerivedArchivePath(sourceArchivePath_, QStringLiteral(".appended"));
    if (!suggested.isEmpty()) {
        lastAutoSuggestedOutput_ = suggested;
        outputPathEdit_->setText(suggested);
    }
}

void AppendPage::updateRuntimeToggleVisual() {
    runtimeFoldButton_->setIcon(
        makeRotatedChevronIcon(runtimeChevronProgress_, tokens_.iconMuted, 12));

    const RuntimeConfig rt = currentRuntimeConfig();
    const QString jobsText =
        rt.packJobs.has_value() ? QString::number(*rt.packJobs) : QStringLiteral("auto");
    const QString memText = rt.memoryBudgetBytes.has_value()
                                ? formatCompactByteLimit(*rt.memoryBudgetBytes)
                                : QStringLiteral("按档位默认");

    if (!parsedMaxFiles().has_value()) {
        runtimeCollapsedHint_->setProperty("role", QStringLiteral("errorHint"));
        repolish(runtimeCollapsedHint_);
        runtimeCollapsedHint_->setText(
            QStringLiteral("最大文件数无效（需 1–%1），请展开修正后才能开始追加")
                .arg(seedarc::experimental::max_archive_files));
        return;
    }

    runtimeCollapsedHint_->setProperty("role", QStringLiteral("muted"));
    repolish(runtimeCollapsedHint_);
    runtimeCollapsedHint_->setText(QStringLiteral("线程 %1 · 内存 %2").arg(jobsText, memText));
}

void AppendPage::updateQueueVisuals() {
    const int count = queueModel_->rowCount();
    const bool hasItems = (count > 0);
    queueCountBadge_->setText(QStringLiteral("%1 项").arg(count));
    queueCountBadge_->setVisible(hasItems);
    queueActionSep_->setVisible(hasItems);
    removeSelectedButton_->setVisible(hasItems);
    clearQueueButton_->setVisible(hasItems);
    queueSummaryBar_->setVisible(true);
    queueTotalLabel_->setVisible(hasItems);
    canvasStack_->setCurrentIndex(hasItems ? 1 : 0);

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
            "待追加清单内存在同名冲突（不区分大小写）或多项输入包含根目录，请先移除冲突项。"));
    } else if (!queueNotice_.isEmpty()) {
        queueRuleLabel_->setProperty("role", QStringLiteral("errorHint"));
        repolish(queueRuleLabel_);
        queueRuleLabel_->setText(queueNotice_);
    } else {
        queueRuleLabel_->setProperty("role", QStringLiteral("muted"));
        repolish(queueRuleLabel_);
        queueRuleLabel_->setText(QStringLiteral(
            "与源归档已有路径的冲突（含仅大小写不同）将在追加时由核心库检查并拒绝。"));
    }

    if (hasItems) {
        const QString suffix =
            scanning ? QStringLiteral("…")
                     : (queueModel_->anyScanTruncated() ? QStringLiteral("+") : QString());
        startAppendButton_->setText(
            QStringLiteral("开始追加 (%1 项 · %2%3)").arg(count).arg(totalStr, suffix));
    } else {
        startAppendButton_->setText(QStringLiteral("开始追加"));
    }
}

void AppendPage::updateActionStates() {
    const int count = queueModel_->rowCount();
    const bool hasSelection =
        queueTable_->selectionModel() != nullptr &&
        !queueTable_->selectionModel()->selectedRows(PackQueueModel::ColumnKind).isEmpty();

    removeSelectedButton_->setEnabled(!running_ && hasSelection);
    clearQueueButton_->setEnabled(!running_ && count > 0);

    const bool ready = !running_ && !sourceArchiveEdit_->text().trimmed().isEmpty() && count > 0 &&
                       !queueModel_->isScanning() && !queueModel_->hasCollisions() &&
                       !outputPathEdit_->text().trimmed().isEmpty() && strategyWidget_->isValid() &&
                       parsedMaxFiles().has_value();
    startAppendButton_->setEnabled(ready);
}

void AppendPage::onBrowseSourceClicked() {
    const QString current = sourceArchiveEdit_->text().trimmed();
    const QString startDir =
        current.isEmpty() ? QDir::homePath() : QFileInfo(current).absolutePath();
    const QString selected =
        QFileDialog::getOpenFileName(this, QStringLiteral("选择源归档 (.sarc)"), startDir,
                                     QStringLiteral("SeedArc 归档 (*.sarc);;所有文件 (*)"));
    if (!selected.isEmpty()) {
        setSourceArchivePath(selected, true);
    }
}

void AppendPage::onSourcePathCommitted() {
    if (updatingUi_ || running_) {
        return;
    }
    const QString entered = sourceArchiveEdit_->text().trimmed();
    const QString normalized = entered.isEmpty() ? QString() : QDir::toNativeSeparators(entered);
    if (normalized.isEmpty()) {
        if (sourceArchivePath_.isEmpty() && !sourceLoaded_) {
            return;
        }
        setSourceArchivePath({}, false);
        return;
    }
    if (sourceLoaded_ && normalizedArchivePathsEqual(normalized, sourceArchivePath_)) {
        return;
    }
    setSourceArchivePath(normalized, true);
}

void AppendPage::onBrowseOutputClicked() {
    QString startPath = outputPathEdit_->text().trimmed();
    if (startPath.isEmpty()) {
        if (!sourceArchivePath_.isEmpty()) {
            const QString suggested =
                suggestDerivedArchivePath(sourceArchivePath_, QStringLiteral(".appended"));
            if (!suggested.isEmpty()) {
                startPath = suggested;
            } else {
                const QFileInfo fi(sourceArchivePath_);
                startPath = QDir::toNativeSeparators(
                    fromFsPath(toFsPath(fi.absolutePath()) /
                               toFsPath(QStringLiteral("%1.appended.sarc")
                                            .arg(archiveStemFromPath(sourceArchivePath_)))));
            }
        } else {
            startPath = QDir::toNativeSeparators(
                fromFsPath(toFsPath(QDir::homePath()) / toFsPath(QStringLiteral("appended.sarc"))));
        }
    }

    const QString selected = QFileDialog::getSaveFileName(
        this, QStringLiteral("选择追加输出归档路径（新文件）"), startPath,
        QStringLiteral("SeedArc 归档 (*.sarc)"), nullptr, QFileDialog::DontConfirmOverwrite);
    if (selected.isEmpty()) {
        return;
    }

    const QString normalized = QDir::toNativeSeparators(ensureSarcExtension(selected));
    if (pathsReferToSameFile(normalized, sourceArchiveEdit_->text())) {
        showWarningDialog(this, QStringLiteral("输出路径与源归档相同"),
                          QStringLiteral("输出路径不能与源归档相同：\n%1\n\n"
                                         "SeedArc 不会修改原归档，请指定新的 .sarc 文件路径。")
                              .arg(normalized));
        return;
    }
    if (fsPathExists(normalized)) {
        showWarningDialog(
            this, QStringLiteral("输出文件已存在"),
            QStringLiteral("输出文件已存在：\n%1\n\nSeedArc 不会覆盖已有文件，请选择新的文件名。")
                .arg(normalized));
        return;
    }
    outputPathEdit_->setText(normalized);
}

void AppendPage::onAddFilesClicked() {
    const QString startDir =
        queueModel_->items().empty()
            ? (sourceArchivePath_.isEmpty() ? QDir::homePath()
                                            : QFileInfo(sourceArchivePath_).absolutePath())
            : QFileInfo(queueModel_->items().back().sourcePath).absolutePath();
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择要追加的文件"), startDir, QStringLiteral("所有文件 (*)"));
    if (!files.isEmpty()) {
        addInputPaths(files);
    }
}

void AppendPage::onAddFolderClicked() {
    const QString startDir =
        queueModel_->items().empty()
            ? (sourceArchivePath_.isEmpty() ? QDir::homePath()
                                            : QFileInfo(sourceArchivePath_).absolutePath())
            : QFileInfo(queueModel_->items().back().sourcePath).absolutePath();
    const QString dir =
        QFileDialog::getExistingDirectory(this, QStringLiteral("选择要追加的文件夹"), startDir);
    if (!dir.isEmpty()) {
        addInputPaths({QDir::toNativeSeparators(dir)});
    }
}

void AppendPage::onRemoveSelectedClicked() {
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

void AppendPage::onClearQueueClicked() {
    queueNotice_.clear();
    queueModel_->clear();
}

void AppendPage::onStartAppendClicked() {
    if (running_) {
        return;
    }

    const QString rawSource = sourceArchiveEdit_->text().trimmed();
    if (rawSource.isEmpty()) {
        showWarningDialog(this, QStringLiteral("未选择源归档"),
                          QStringLiteral("请先选择要追加的源 .sarc 归档文件。"));
        sourceArchiveEdit_->setFocus();
        return;
    }
    const QString sourcePath = QDir::toNativeSeparators(rawSource);
    if (!fsPathExists(sourcePath) || fsPathIsDirectory(sourcePath)) {
        showWarningDialog(this, QStringLiteral("源归档不存在"),
                          QStringLiteral("找不到指定的源归档文件：\n%1").arg(sourcePath));
        sourceArchiveEdit_->setFocus();
        return;
    }

    if (queueModel_->rowCount() == 0) {
        showWarningDialog(this, QStringLiteral("待追加清单为空"),
                          QStringLiteral("请先添加至少一个要追加的文件或文件夹。"));
        return;
    }
    if (queueModel_->isScanning()) {
        showWarningDialog(this, QStringLiteral("正在统计目录大小"),
                          QStringLiteral("请稍候，待追加清单的目录扫描完成后再开始追加。"));
        return;
    }
    if (queueModel_->hasCollisions()) {
        showWarningDialog(
            this, QStringLiteral("待追加清单内路径冲突"),
            QStringLiteral(
                "待追加清单中存在同名条目（不区分大小写）或多项输入包含根目录，请先移除冲突项。"));
        return;
    }
    if (!strategyWidget_->isValid()) {
        showWarningDialog(this, QStringLiteral("压缩策略无效"),
                          strategyWidget_->lastResolution().errorMessage);
        return;
    }
    const auto maxFilesOpt = parsedMaxFiles();
    if (!maxFilesOpt.has_value()) {
        showWarningDialog(this, QStringLiteral("最大文件数无效"),
                          QStringLiteral("请输入 1 至 %1 之间的整数。")
                              .arg(seedarc::experimental::max_archive_files));
        maxFilesEdit_->setFocus();
        return;
    }

    const QString rawOutput = outputPathEdit_->text().trimmed();
    if (rawOutput.isEmpty()) {
        showWarningDialog(this, QStringLiteral("未指定输出路径"),
                          QStringLiteral("请指定新的输出 .sarc 归档文件路径。"));
        outputPathEdit_->setFocus();
        return;
    }
    const QString outputArchive = QDir::toNativeSeparators(ensureSarcExtension(rawOutput));
    if (outputArchive != rawOutput) {
        outputPathEdit_->setText(outputArchive);
    }
    if (pathsReferToSameFile(outputArchive, sourcePath)) {
        showWarningDialog(this, QStringLiteral("输出路径与源归档相同"),
                          QStringLiteral("输出路径不能与源归档相同：\n%1\n\n"
                                         "SeedArc 不会修改原归档，请更换新的输出路径。")
                              .arg(outputArchive));
        outputPathEdit_->setFocus();
        return;
    }
    if (fsPathExists(outputArchive)) {
        showWarningDialog(
            this, QStringLiteral("输出文件已存在"),
            QStringLiteral("输出文件已存在：\n%1\n\nSeedArc 不会覆盖已有文件，请更换输出路径。")
                .arg(outputArchive));
        outputPathEdit_->setFocus();
        return;
    }

    AppendRequest request;
    request.archivePath = sourcePath;
    request.inputPaths = queueModel_->sourcePaths();
    request.outputArchive = outputArchive;
    request.inheritLastRecipe = strategyWidget_->isInheritingLastGeneration();
    request.compression = strategyWidget_->config();
    request.runtime = currentRuntimeConfig();
    request.runtime.maxFiles = *maxFilesOpt;

    emit appendRequested(request);
}

} // namespace seedarc::gui
