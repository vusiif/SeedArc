// SPDX-License-Identifier: GPL-3.0-or-later
#include "consolidate_page.hpp"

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
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIdentityProxyModel>
#include <QLabel>
#include <QLineEdit>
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

#include <cmath>
#include <filesystem>

namespace seedarc::gui {

namespace {

constexpr int kGenColIndexWidth = 58;
constexpr int kGenColFilesWidth = 76;
constexpr int kGenColFramesWidth = 72;
constexpr int kGenColRawBytesWidth = 104;
constexpr int kGenColSeedWidth = 108;

void showWarningDialog(QWidget *parent, const QString &title, const QString &text) {
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::NoButton, parent);
    box.setTextFormat(Qt::PlainText);
    auto *okBtn = box.addButton(QStringLiteral("确定"), QMessageBox::AcceptRole);
    box.setDefaultButton(okBtn);
    styleThemedMessageBox(&box, okBtn);
    box.exec();
}

// Formats generation indices as "#0", "#1", ... and applies monospace font to Seed/recipe columns
// to stay visually consistent with BrowsePage's generation history table.
class ConsolidateGenProxyModel final : public QIdentityProxyModel {
  public:
    explicit ConsolidateGenProxyModel(QObject *parent = nullptr) : QIdentityProxyModel(parent) {}

    [[nodiscard]] QVariant data(const QModelIndex &index,
                                int role = Qt::DisplayRole) const override {
        if (!index.isValid()) {
            return {};
        }
        if (role == Qt::DisplayRole && index.column() == ArchiveGenerationsModel::ColumnIndex) {
            const QVariant raw =
                QIdentityProxyModel::data(index, ArchiveGenerationsModel::RoleGenerationIndex);
            if (raw.isValid()) {
                return QStringLiteral("#%1").arg(raw.toUInt());
            }
        }
        if (role == Qt::FontRole && (index.column() == ArchiveGenerationsModel::ColumnSeed ||
                                     index.column() == ArchiveGenerationsModel::ColumnRecipe)) {
            return monoFont(8.5);
        }
        return QIdentityProxyModel::data(index, role);
    }
};

QString formatSignedDeltaPercent(std::uint64_t beforeBytes, std::uint64_t afterBytes) {
    if (beforeBytes == 0) {
        return QStringLiteral("—");
    }
    const double delta = (static_cast<double>(afterBytes) - static_cast<double>(beforeBytes)) /
                         static_cast<double>(beforeBytes) * 100.0;
    const QString sign = (delta > 0.005) ? QStringLiteral("+") : QString();
    const double clampedZero = (std::abs(delta) < 0.05) ? 0.0 : delta;
    return QStringLiteral("%1%2%").arg(sign, QString::number(clampedZero, 'f', 1));
}

QWidget *makeStatChip(const QString &caption, QLabel *&valueOut, QWidget *parent,
                      bool mono = true) {
    auto *chip = new QFrame(parent);
    chip->setProperty("card", true);
    chip->setProperty("subtle", true);

    auto *lay = new QVBoxLayout(chip);
    lay->setContentsMargins(metrics::kSpace2, metrics::kSpace1, metrics::kSpace2, metrics::kSpace1);
    lay->setSpacing(2);

    auto *cap = new QLabel(caption, chip);
    cap->setProperty("role", QStringLiteral("muted"));
    cap->setFont(uiFont(8.0));

    valueOut = new QLabel(QStringLiteral("—"), chip);
    valueOut->setTextFormat(Qt::PlainText);
    valueOut->setFont(mono ? monoFont(9.0) : uiFont(9.0));
    valueOut->setTextInteractionFlags(Qt::TextSelectableByMouse);

    lay->addWidget(cap);
    lay->addWidget(valueOut);
    return chip;
}

} // namespace

ConsolidatePage::ConsolidatePage(QWidget *parent)
    : QWidget(parent), generationsModel_(new ArchiveGenerationsModel(this)),
      tokens_(themeTokens(PaletteId::Cobalt, true)) {
    setAcceptDrops(true);
    setupUi();
    populateRuntimeCombos();
    initializeDefaults(SettingsStore::factoryDefaults());
    applyThemeColors(tokens_);
    updateActionStates();
}

void ConsolidatePage::setupUi() {
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(createLeftControlPane(), 0);
    root->addWidget(createRightCanvasPane(), 1);
}

QWidget *ConsolidatePage::createLeftControlPane() {
    auto *pane = new QWidget(this);
    pane->setObjectName(QStringLiteral("CtrlPane"));
    pane->setAttribute(Qt::WA_StyledBackground, true);
    pane->setFixedWidth(metrics::kCtrlPaneWidth);

    auto *paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);

    // Fixed top header
    auto *ctrlTop = new QWidget(pane);
    ctrlTop->setObjectName(QStringLiteral("CtrlTop"));
    ctrlTop->setAttribute(Qt::WA_StyledBackground, true);

    auto *topLayout = new QVBoxLayout(ctrlTop);
    topLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                  metrics::kSpace3);
    topLayout->setSpacing(metrics::kSpace3);

    auto *headingRow = new QHBoxLayout();
    headingRow->setContentsMargins(0, 0, 0, 0);
    headingRow->setSpacing(metrics::kSpace2);

    auto *titleLabel = new QLabel(QStringLiteral("整理归档"), ctrlTop);
    titleLabel->setProperty("role", QStringLiteral("pageTitle"));
    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);

    auto *modeBadge = new QLabel(QStringLiteral("重压为 1 代"), ctrlTop);
    modeBadge->setProperty("badge", QStringLiteral("neutral"));
    modeBadge->setToolTip(QStringLiteral("提取所有代并重压为单一世代的新归档，原归档保持不变"));
    headingRow->addWidget(modeBadge);
    topLayout->addLayout(headingRow);

    // Source archive selector
    sourceArchiveEdit_ = new QLineEdit(ctrlTop);
    sourceArchiveEdit_->setFont(monoFont());
    sourceArchiveEdit_->setPlaceholderText(QStringLiteral("选择或拖入源 .sarc 归档…"));
    configureLineEditClearIcon(sourceArchiveEdit_, tokens_);
    sourceArchiveEdit_->setAccessibleName(QStringLiteral("待整理源归档路径"));
    sourceArchiveEdit_->setAcceptDrops(true);
    sourceArchiveEdit_->installEventFilter(this);

    auto *sourceGroup = new QVBoxLayout();
    sourceGroup->setContentsMargins(0, 0, 0, 0);
    sourceGroup->setSpacing(metrics::kSpace1);
    sourceGroup->addWidget(
        makeFieldLabel(QStringLiteral("源归档 (.sarc)"), ctrlTop, sourceArchiveEdit_));

    auto *sourceRow = new QHBoxLayout();
    sourceRow->setContentsMargins(0, 0, 0, 0);
    sourceRow->setSpacing(metrics::kSpace2);

    browseSourceButton_ = new QPushButton(QStringLiteral("选择…"), ctrlTop);
    browseSourceButton_->setAccessibleName(QStringLiteral("选择待整理的源归档"));
    sourceRow->addWidget(sourceArchiveEdit_, 1);
    sourceRow->addWidget(browseSourceButton_, 0);
    sourceGroup->addLayout(sourceRow);
    topLayout->addLayout(sourceGroup);

    // Output archive selector
    outputPathEdit_ = new QLineEdit(ctrlTop);
    outputPathEdit_->setFont(monoFont());
    outputPathEdit_->setPlaceholderText(QStringLiteral("新输出 .sarc 路径…"));
    configureLineEditClearIcon(outputPathEdit_, tokens_);
    outputPathEdit_->setAccessibleName(QStringLiteral("整理输出归档路径"));

    auto *outputGroup = new QVBoxLayout();
    outputGroup->setContentsMargins(0, 0, 0, 0);
    outputGroup->setSpacing(metrics::kSpace1);
    outputGroup->addWidget(
        makeFieldLabel(QStringLiteral("新输出归档 (.sarc)"), ctrlTop, outputPathEdit_));

    auto *outputRow = new QHBoxLayout();
    outputRow->setContentsMargins(0, 0, 0, 0);
    outputRow->setSpacing(metrics::kSpace2);

    browseOutputButton_ = new QPushButton(QStringLiteral("浏览…"), ctrlTop);
    browseOutputButton_->setAccessibleName(QStringLiteral("浏览整理输出归档路径"));
    outputRow->addWidget(outputPathEdit_, 1);
    outputRow->addWidget(browseOutputButton_, 0);
    outputGroup->addLayout(outputRow);
    topLayout->addLayout(outputGroup);

    startConsolidateButton_ = new QPushButton(QStringLiteral("开始整理"), ctrlTop);
    startConsolidateButton_->setProperty("variant", QStringLiteral("primary"));
    startConsolidateButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);
    startConsolidateButton_->setIconSize(QSize(16, 16));
    topLayout->addWidget(startConsolidateButton_);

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
    scrollLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace2,
                                     metrics::kSpace3);
    scrollLayout->setSpacing(metrics::kSpace3);

    // Card 1: Compression Strategy card (exact-times hidden)
    strategyCard_ = new QFrame(scrollContent);
    strategyCard_->setProperty("card", true);

    auto *card1Layout = new QVBoxLayout(strategyCard_);
    card1Layout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                    metrics::kSpace3);
    card1Layout->setSpacing(metrics::kSpace2);

    auto *card1Header = new QHBoxLayout();
    card1Header->setContentsMargins(0, 0, 0, 0);
    card1Header->setSpacing(metrics::kSpace1);

    auto *card1Title = new QLabel(QStringLiteral("重压压缩策略"), strategyCard_);
    card1Title->setProperty("role", QStringLiteral("cardTitle"));

    auto *seedBadge = new QLabel(QStringLiteral("决定种子"), strategyCard_);
    seedBadge->setProperty("badge", QStringLiteral("accent"));

    card1Header->addWidget(card1Title);
    card1Header->addWidget(seedBadge);
    card1Header->addStretch(1);
    card1Layout->addLayout(card1Header);

    strategyWidget_ = new CompressionStrategyWidget(true, strategyCard_);
    strategyWidget_->setInheritModeEnabled(true, QStringLiteral("沿用最后一代压缩策略"));
    strategyWidget_->setInheritLastGeneration(true);
    strategyWidget_->setExactTimesVisible(false);
    strategyWidget_->setInheritedRecipePreview({}, std::nullopt,
                                               QStringLiteral("请先选择源归档以查看最后一代配方"));
    card1Layout->addWidget(strategyWidget_);

    auto *mtimeNote = new QLabel(QStringLiteral("整理始终保留归档原记录的修改时间"), strategyCard_);
    mtimeNote->setProperty("role", QStringLiteral("muted"));
    mtimeNote->setWordWrap(true);
    mtimeNote->setMinimumWidth(0);
    card1Layout->addWidget(mtimeNote);

    scrollLayout->addWidget(strategyCard_);

    // Card 2: Runtime options collapsible card
    runtimeCard_ = new QFrame(scrollContent);
    runtimeCard_->setProperty("card", true);

    auto *card2Layout = new QVBoxLayout(runtimeCard_);
    card2Layout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                    metrics::kSpace3);
    card2Layout->setSpacing(metrics::kSpace2);

    auto *card2Header = new QHBoxLayout();
    card2Header->setContentsMargins(0, 0, 0, 0);
    card2Header->setSpacing(metrics::kSpace1);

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

    card2Header->addWidget(runtimeFoldButton_, 0, Qt::AlignVCenter);
    card2Header->addWidget(runtimeTitleLabel_, 0, Qt::AlignVCenter);
    card2Header->addWidget(runtimeBadge, 0, Qt::AlignVCenter);
    card2Header->addStretch(1);
    card2Layout->addLayout(card2Header);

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
    packJobsCombo_->setAccessibleName(QStringLiteral("重压打包线程数"));

    memBudgetCombo_ = makeComboBox(runtimeBody_);
    memBudgetCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    memBudgetCombo_->setMinimumWidth(0);
    memBudgetCombo_->setAccessibleName(QStringLiteral("重压内存预算"));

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
    card2Layout->addLayout(runtimeStack);
    scrollLayout->addWidget(runtimeCard_);

    scrollLayout->addStretch(1);
    scrollArea->setWidget(scrollContent);
    paneLayout->addWidget(scrollArea, 1);

    // Wire left pane signals
    connect(browseSourceButton_, &QPushButton::clicked, this,
            &ConsolidatePage::onBrowseSourceClicked);
    connect(sourceArchiveEdit_, &QLineEdit::returnPressed, this,
            &ConsolidatePage::onSourcePathCommitted);
    connect(sourceArchiveEdit_, &QLineEdit::editingFinished, this,
            &ConsolidatePage::onSourcePathCommitted);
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

    connect(browseOutputButton_, &QPushButton::clicked, this,
            &ConsolidatePage::onBrowseOutputClicked);
    connect(outputPathEdit_, &QLineEdit::textChanged, this, [this]() { updateActionStates(); });
    connect(startConsolidateButton_, &QPushButton::clicked, this,
            &ConsolidatePage::onStartConsolidateClicked);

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

QWidget *ConsolidatePage::createRightCanvasPane() {
    auto *canvas = new QWidget(this);
    canvas->setObjectName(QStringLiteral("CanvasPane"));
    canvas->setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(canvas);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Top bar (reserves caption controls width on right)
    auto *bar = new QWidget(canvas);
    bar->setObjectName(QStringLiteral("CanvasBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(metrics::kTopBarMinHeight);

    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace1,
                                  metrics::kSpace3 + metrics::kCaptionControlsWidth,
                                  metrics::kSpace1);
    barLayout->setSpacing(metrics::kSpace2);

    canvasArchiveLabel_ = new QLabel(QStringLiteral("整理预览与代构成"), bar);
    canvasArchiveLabel_->setTextFormat(Qt::PlainText);
    canvasArchiveLabel_->setProperty("role", QStringLiteral("cardTitle"));

    canvasGenCountBadge_ = new QLabel(QStringLiteral("未选择归档"), bar);
    canvasGenCountBadge_->setProperty("badge", QStringLiteral("neutral"));

    barLayout->addWidget(canvasArchiveLabel_, 0, Qt::AlignVCenter);
    barLayout->addWidget(canvasGenCountBadge_, 0, Qt::AlignVCenter);
    barLayout->addStretch(1);
    layout->addWidget(bar, 0);

    // Scrollable canvas area so nothing clips at minimum window height
    auto *scrollArea = new QScrollArea(canvas);
    scrollArea->setObjectName(QStringLiteral("CanvasScroll"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    configureStableVerticalScrollBar(scrollArea);

    auto *scrollContent = new QWidget(scrollArea);
    auto *scrollLayout = new QVBoxLayout(scrollContent);
    scrollLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                                     metrics::kSpace4);
    scrollLayout->setSpacing(metrics::kSpace3);

    // 1. Pre-flight space & recompression warning card (ALWAYS visible)
    preflightCard_ = new QFrame(scrollContent);
    preflightCard_->setProperty("noticeBanner", QStringLiteral("warn"));

    auto *preflightLayout = new QVBoxLayout(preflightCard_);
    preflightLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                        metrics::kSpace3);
    preflightLayout->setSpacing(metrics::kSpace2);

    auto *preflightHeader = new QHBoxLayout();
    preflightHeader->setContentsMargins(0, 0, 0, 0);
    preflightHeader->setSpacing(metrics::kSpace2);

    preflightIconLabel_ = new QLabel(preflightCard_);
    preflightIconLabel_->setFixedSize(16, 16);
    preflightIconLabel_->setAlignment(Qt::AlignCenter);

    auto *preflightTitle = new QLabel(QStringLiteral("开始整理前请注意"), preflightCard_);
    preflightTitle->setProperty("role", QStringLiteral("cardTitle"));

    auto *preflightBadge = new QLabel(QStringLiteral("空间与耗时提示"), preflightCard_);
    preflightBadge->setProperty("badge", QStringLiteral("warn"));

    preflightHeader->addWidget(preflightIconLabel_, 0, Qt::AlignVCenter);
    preflightHeader->addWidget(preflightTitle, 0, Qt::AlignVCenter);
    preflightHeader->addWidget(preflightBadge, 0, Qt::AlignVCenter);
    preflightHeader->addStretch(1);
    preflightLayout->addLayout(preflightHeader);

    stagingSpaceLabel_ = new QLabel(preflightCard_);
    stagingSpaceLabel_->setWordWrap(true);
    stagingSpaceLabel_->setMinimumWidth(0);
    setProseText(stagingSpaceLabel_,
                 QStringLiteral("1. 暂存磁盘空间：整理会先在输出路径旁创建私有暂存目录并解压整个"
                                "归档树，需要至少能容纳完整解压树的可用空间（选择源归档后将显示"
                                "具体估算大小）。"));

    recompressCostLabel_ = new QLabel(preflightCard_);
    recompressCostLabel_->setWordWrap(true);
    recompressCostLabel_->setMinimumWidth(0);
    setProseText(recompressCostLabel_,
                 QStringLiteral("2. 全部重压耗时：整理会将所有代解压并重新压缩为 1 代，耗时接近"
                                "从头重新打包；初始解压阶段不上报百分比进度（底部状态栏显示忙碌"
                                "进度与已用时间），进入重压阶段后切换为百分比进度。"));

    preflightLayout->addWidget(stagingSpaceLabel_);
    preflightLayout->addWidget(recompressCostLabel_);
    scrollLayout->addWidget(preflightCard_, 0);

    // 2. Source archive generations table card
    generationsCard_ = new QFrame(scrollContent);
    generationsCard_->setProperty("card", true);
    generationsCard_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    auto *genLayout = new QVBoxLayout(generationsCard_);
    genLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                  metrics::kSpace3);
    genLayout->setSpacing(metrics::kSpace3);

    auto *genHeader = new QHBoxLayout();
    genHeader->setContentsMargins(0, 0, 0, 0);
    genHeader->setSpacing(metrics::kSpace2);

    auto *genTitle = new QLabel(QStringLiteral("源归档代构成"), generationsCard_);
    genTitle->setProperty("role", QStringLiteral("cardTitle"));

    singleGenBadge_ =
        new QLabel(QStringLiteral("当前仅 1 代（仍可更换配方重压）"), generationsCard_);
    singleGenBadge_->setProperty("badge", QStringLiteral("neutral"));
    singleGenBadge_->setVisible(false);

    genHeader->addWidget(genTitle);
    genHeader->addWidget(singleGenBadge_);
    genHeader->addStretch(1);
    genLayout->addLayout(genHeader);

    // Summary stat chips (shown once an archive is loaded)
    statsRowWidget_ = new QWidget(generationsCard_);
    statsRowWidget_->setVisible(false);
    auto *statsRow = new QHBoxLayout(statsRowWidget_);
    statsRow->setContentsMargins(0, 0, 0, 0);
    statsRow->setSpacing(metrics::kSpace2);
    statsRow->addWidget(
        makeStatChip(QStringLiteral("当前代数"), statGenerationsValue_, statsRowWidget_, false), 1);
    statsRow->addWidget(
        makeStatChip(QStringLiteral("文件总数"), statFilesValue_, statsRowWidget_, false), 1);
    statsRow->addWidget(
        makeStatChip(QStringLiteral("帧原始大小"), statRawBytesValue_, statsRowWidget_), 1);
    statsRow->addWidget(
        makeStatChip(QStringLiteral("解压展开大小"), statExpandedBytesValue_, statsRowWidget_), 1);
    statsRow->addWidget(
        makeStatChip(QStringLiteral("当前归档大小"), statArchiveBytesValue_, statsRowWidget_), 1);
    genLayout->addWidget(statsRowWidget_);

    generationsStack_ = new QStackedWidget(generationsCard_);
    generationsStack_->setMinimumHeight(200);

    // Page 0: Empty / drop state
    auto *emptyPage = new QWidget(generationsStack_);
    auto *emptyLayout = new QVBoxLayout(emptyPage);
    emptyLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                                    metrics::kSpace4);

    dropFrame_ = new QFrame(emptyPage);
    dropFrame_->setProperty("dropWell", true);
    dropFrame_->setProperty("dragActive", false);
    dropFrame_->setMinimumWidth(340);
    dropFrame_->setMaximumWidth(480);

    auto *dropInner = new QVBoxLayout(dropFrame_);
    dropInner->setContentsMargins(metrics::kSpace6, metrics::kSpace6, metrics::kSpace6,
                                  metrics::kSpace6);
    dropInner->setSpacing(metrics::kSpace3);

    emptyDropIconLabel_ = new QLabel(dropFrame_);
    emptyDropIconLabel_->setAlignment(Qt::AlignCenter);
    emptyDropIconLabel_->setFixedSize(36, 36);

    emptyDropTitle_ = new QLabel(QStringLiteral("拖放 .sarc 归档到此处，或在左侧选择"), dropFrame_);
    emptyDropTitle_->setAlignment(Qt::AlignCenter);
    emptyDropTitle_->setProperty("role", QStringLiteral("title"));

    auto *emptySub =
        new QLabel(QStringLiteral("加载后将展示每一代的代号、文件数、帧数、原始大小、Seed 与配方"),
                   dropFrame_);
    emptySub->setAlignment(Qt::AlignCenter);
    emptySub->setProperty("role", QStringLiteral("muted"));
    emptySub->setWordWrap(true);

    emptySelectButton_ = new QPushButton(QStringLiteral("选择源归档…"), dropFrame_);
    emptySelectButton_->setProperty("variant", QStringLiteral("primary"));
    emptySelectButton_->setIconSize(QSize(14, 14));

    sourceErrorLabel_ = new QLabel(dropFrame_);
    sourceErrorLabel_->setTextFormat(Qt::PlainText);
    sourceErrorLabel_->setProperty("role", QStringLiteral("errorHint"));
    sourceErrorLabel_->setAlignment(Qt::AlignCenter);
    sourceErrorLabel_->setWordWrap(true);
    sourceErrorLabel_->setVisible(false);

    dropInner->addWidget(emptyDropIconLabel_, 0, Qt::AlignCenter);
    dropInner->addWidget(emptyDropTitle_);
    dropInner->addWidget(emptySub);
    dropInner->addWidget(emptySelectButton_, 0, Qt::AlignCenter);
    dropInner->addWidget(sourceErrorLabel_);

    emptyLayout->addStretch(1);
    emptyLayout->addWidget(dropFrame_, 0, Qt::AlignCenter);
    emptyLayout->addStretch(1);

    // Page 1: Generations table
    auto *genProxy = new ConsolidateGenProxyModel(this);
    genProxy->setSourceModel(generationsModel_);
    generationsTable_ = new QTableView(generationsStack_);
    generationsTable_->setProperty("dragActive", false);
    generationsTable_->setModel(genProxy);
    generationsTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    generationsTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    generationsTable_->setAlternatingRowColors(true);
    generationsTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    generationsTable_->setWordWrap(false);
    generationsTable_->setShowGrid(false);
    generationsTable_->verticalHeader()->setVisible(false);
    generationsTable_->verticalHeader()->setDefaultSectionSize(32);
    generationsTable_->setAccessibleName(QStringLiteral("源归档代构成表"));
    installFullRowHover(generationsTable_);

    auto *header = generationsTable_->horizontalHeader();
    header->setStretchLastSection(false);
    header->setHighlightSections(false);
    header->setSectionResizeMode(ArchiveGenerationsModel::ColumnIndex, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveGenerationsModel::ColumnFiles, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveGenerationsModel::ColumnFrames, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveGenerationsModel::ColumnRawBytes, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveGenerationsModel::ColumnSeed, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveGenerationsModel::ColumnRecipe, QHeaderView::Stretch);

    generationsTable_->setColumnWidth(ArchiveGenerationsModel::ColumnIndex, kGenColIndexWidth);
    generationsTable_->setColumnWidth(ArchiveGenerationsModel::ColumnFiles, kGenColFilesWidth);
    generationsTable_->setColumnWidth(ArchiveGenerationsModel::ColumnFrames, kGenColFramesWidth);
    generationsTable_->setColumnWidth(ArchiveGenerationsModel::ColumnRawBytes,
                                      kGenColRawBytesWidth);
    generationsTable_->setColumnWidth(ArchiveGenerationsModel::ColumnSeed, kGenColSeedWidth);

    generationsStack_->addWidget(emptyPage);
    generationsStack_->addWidget(generationsTable_);
    generationsStack_->setCurrentIndex(0);
    genLayout->addWidget(generationsStack_, 1);

    scrollLayout->addWidget(generationsCard_, 1);

    // 3. Consolidation result card (hidden until completion)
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

    auto *resultTitle = new QLabel(QStringLiteral("整理完成结果"), resultCard_);
    resultTitle->setProperty("role", QStringLiteral("cardTitle"));

    resultStatusBadge_ = new QLabel(QStringLiteral("已整理为 1 代"), resultCard_);
    resultStatusBadge_->setProperty("badge", QStringLiteral("ok"));

    openOutputButton_ = new QPushButton(QStringLiteral("在浏览页打开"), resultCard_);
    openOutputButton_->setProperty("size", QStringLiteral("sm"));

    resultHeader->addWidget(resultTitle);
    resultHeader->addWidget(resultStatusBadge_);
    resultHeader->addStretch(1);
    resultHeader->addWidget(openOutputButton_);
    resultLayout->addLayout(resultHeader);

    resultPathValue_ = makeKvValue(resultCard_, true);
    resultGenDeltaValue_ = makeKvValue(resultCard_, false);
    resultSizeDeltaValue_ = makeKvValue(resultCard_, true);
    resultCountsValue_ = makeKvValue(resultCard_, false);
    resultSeedValue_ = makeKvValue(resultCard_, true);
    resultRecipeLabel_ = makeRecipeLineLabel(resultCard_);

    resultLayout->addLayout(makeKvRow(QStringLiteral("新归档"), resultPathValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("代数变化"), resultGenDeltaValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("归档体积"), resultSizeDeltaValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("文件 / 帧数"), resultCountsValue_, resultCard_));
    resultLayout->addLayout(makeKvRow(QStringLiteral("规范 Seed"), resultSeedValue_, resultCard_));
    resultLayout->addWidget(resultRecipeLabel_);

    // Prominent leftover warning banner (shown only when !summary.leftover.empty())
    leftoverBanner_ = new QFrame(resultCard_);
    leftoverBanner_->setProperty("noticeBanner", QStringLiteral("warn"));
    leftoverBanner_->setVisible(false);

    auto *leftoverLayout = new QVBoxLayout(leftoverBanner_);
    leftoverLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace2, metrics::kSpace3,
                                       metrics::kSpace2);
    leftoverLayout->setSpacing(metrics::kSpace1);

    auto *leftoverHeader = new QHBoxLayout();
    leftoverHeader->setContentsMargins(0, 0, 0, 0);
    leftoverHeader->setSpacing(metrics::kSpace2);

    leftoverIconLabel_ = new QLabel(leftoverBanner_);
    leftoverIconLabel_->setFixedSize(16, 16);
    leftoverIconLabel_->setAlignment(Qt::AlignCenter);

    auto *leftoverTitle =
        new QLabel(QStringLiteral("新归档已完整写出，但暂存目录未完全删除"), leftoverBanner_);
    QFont leftoverTitleFont = uiFont(9.0);
    leftoverTitleFont.setWeight(QFont::DemiBold);
    leftoverTitle->setFont(leftoverTitleFont);
    leftoverTitle->setProperty("role", QStringLiteral("warnHint"));
    leftoverTitle->setWordWrap(true);

    leftoverHeader->addWidget(leftoverIconLabel_, 0, Qt::AlignVCenter);
    leftoverHeader->addWidget(leftoverTitle, 1, Qt::AlignVCenter);
    leftoverLayout->addLayout(leftoverHeader);

    leftoverTextLabel_ = new QLabel(leftoverBanner_);
    leftoverTextLabel_->setTextFormat(Qt::PlainText);
    leftoverTextLabel_->setFont(monoFont(8.5));
    leftoverTextLabel_->setWordWrap(true);
    leftoverTextLabel_->setMinimumWidth(0);
    leftoverTextLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    leftoverLayout->addWidget(leftoverTextLabel_);

    resultLayout->addWidget(leftoverBanner_);
    scrollLayout->addWidget(resultCard_, 0);

    scrollArea->setWidget(scrollContent);
    layout->addWidget(scrollArea, 1);

    // Wire right canvas buttons
    connect(emptySelectButton_, &QPushButton::clicked, this,
            &ConsolidatePage::onBrowseSourceClicked);
    connect(openOutputButton_, &QPushButton::clicked, this, [this]() {
        if (!running_ && !lastOutputArchivePath_.isEmpty()) {
            emit openArchiveRequested(lastOutputArchivePath_);
        }
    });

    return canvas;
}

void ConsolidatePage::populateRuntimeCombos() {
    populateJobCombo(packJobsCombo_, QStringLiteral("auto (自动)"));
    populateMemBudgetCombo(memBudgetCombo_);
}

void ConsolidatePage::applyRuntimeToWidgets(const RuntimeConfig &runtime) {
    updatingUi_ = true;

    selectJobCombo(packJobsCombo_, runtime.packJobs);
    selectMemBudgetCombo(memBudgetCombo_, runtime.memoryBudgetBytes);

    maxFilesEdit_->setText(QString::number(runtime.maxFiles));
    maxFilesEdit_->setProperty("invalid", false);
    repolish(maxFilesEdit_);
    maxFilesHintLabel_->setVisible(false);

    updatingUi_ = false;
}

void ConsolidatePage::initializeDefaults(const AppSettings &defaults) {
    defaultRuntime_ = defaults.runtime;
    strategyWidget_->setConfig(defaults.compression);
    strategyWidget_->setInheritLastGeneration(true);
    applyRuntimeToWidgets(defaultRuntime_);
    updateRuntimeToggleVisual();
    updateActionStates();
}

void ConsolidatePage::syncDefaults(const AppSettings &previousDefaults,
                                   const AppSettings &newDefaults) {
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

void ConsolidatePage::setSourceArchivePath(const QString &archivePath, bool triggerDescribe) {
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
            canvasGenCountBadge_->setText(QStringLiteral("读取中…"));
            canvasGenCountBadge_->setProperty("badge", QStringLiteral("accent"));
            repolish(canvasGenCountBadge_);
            emit describeArchiveRequested(normalized);
        }
    }
    updateActionStates();
    emit jobStateChanged();
}

void ConsolidatePage::setSourceArchiveDescription(
    const QString &archivePath, const seedarc::experimental::ArchiveDescription &description) {
    const QString normalized = QDir::toNativeSeparators(archivePath.trimmed());
    if (!normalized.isEmpty() && normalized != sourceArchivePath_) {
        sourceArchivePath_ = normalized;
        updatingUi_ = true;
        sourceArchiveEdit_->setText(normalized);
        updatingUi_ = false;
    }

    sourceLoaded_ = true;
    const QFileInfo fi(sourceArchivePath_);
    canvasArchiveLabel_->setText(fi.fileName().isEmpty() ? QStringLiteral("整理预览与代构成")
                                                         : fi.fileName());
    canvasArchiveLabel_->setToolTip(plainToolTip(sourceArchivePath_));

    const auto genCount = description.generations.size();
    canvasGenCountBadge_->setText(QStringLiteral("%1 代").arg(genCount));
    canvasGenCountBadge_->setProperty("badge", genCount > 1 ? QStringLiteral("accent")
                                                            : QStringLiteral("neutral"));
    repolish(canvasGenCountBadge_);

    singleGenBadge_->setVisible(genCount == 1);

    setProseText(
        stagingSpaceLabel_,
        QStringLiteral("1. 暂存磁盘空间：需在输出路径旁预留至少 %1 的可用空间以存放完整解压树"
                       "（整理完成后自动删除暂存目录）。")
            .arg(formatBytesDetailed(description.expanded_bytes)));

    statGenerationsValue_->setText(QStringLiteral("%1 代").arg(genCount));
    statFilesValue_->setText(description.empty_directories > 0
                                 ? QStringLiteral("%1 文件 / %2 空目录")
                                       .arg(description.files)
                                       .arg(description.empty_directories)
                                 : QStringLiteral("%1 文件").arg(description.files));
    statRawBytesValue_->setText(formatBytes(description.raw_bytes));
    statRawBytesValue_->setToolTip(plainToolTip(formatBytesDetailed(description.raw_bytes)));
    statExpandedBytesValue_->setText(formatBytes(description.expanded_bytes));
    statExpandedBytesValue_->setToolTip(
        plainToolTip(formatBytesDetailed(description.expanded_bytes)));
    statArchiveBytesValue_->setText(formatBytes(description.archive_bytes));
    statArchiveBytesValue_->setToolTip(
        plainToolTip(formatBytesDetailed(description.archive_bytes)));
    statsRowWidget_->setVisible(true);

    generationsModel_->setGenerations(description.generations);
    generationsStack_->setCurrentIndex(1);
    sourceErrorLabel_->clear();
    sourceErrorLabel_->setVisible(false);

    strategyWidget_->setInheritedRecipePreview(fromArchivePath(description.recipe),
                                               description.recipe_seed,
                                               QStringLiteral("请先选择源归档以查看最后一代配方"));

    maybeSuggestOutputPath();
    updateActionStates();
    emit jobStateChanged();
}

void ConsolidatePage::clearSourceArchiveDescription(const QString &errorHint) {
    sourceLoaded_ = false;
    generationsModel_->clear();
    generationsStack_->setCurrentIndex(0);
    statsRowWidget_->setVisible(false);
    singleGenBadge_->setVisible(false);

    canvasArchiveLabel_->setText(QStringLiteral("整理预览与代构成"));
    canvasArchiveLabel_->setToolTip(QString());

    setProseText(stagingSpaceLabel_,
                 QStringLiteral("1. 暂存磁盘空间：整理会先在输出路径旁创建私有暂存目录并解压整个"
                                "归档树，需要至少能容纳完整解压树的可用空间（选择源归档后将显示"
                                "具体估算大小）。"));

    const QString trimmedErr = errorHint.trimmed();
    if (!trimmedErr.isEmpty()) {
        canvasGenCountBadge_->setText(QStringLiteral("读取失败"));
        canvasGenCountBadge_->setProperty("badge", QStringLiteral("err"));
        sourceErrorLabel_->setText(trimmedErr);
        sourceErrorLabel_->setVisible(true);
    } else if (!sourceArchivePath_.isEmpty()) {
        canvasGenCountBadge_->setText(QStringLiteral("待读取"));
        canvasGenCountBadge_->setProperty("badge", QStringLiteral("neutral"));
        sourceErrorLabel_->clear();
        sourceErrorLabel_->setVisible(false);
    } else {
        canvasGenCountBadge_->setText(QStringLiteral("未选择归档"));
        canvasGenCountBadge_->setProperty("badge", QStringLiteral("neutral"));
        sourceErrorLabel_->clear();
        sourceErrorLabel_->setVisible(false);
    }
    repolish(canvasGenCountBadge_);

    strategyWidget_->setInheritedRecipePreview({}, std::nullopt,
                                               QStringLiteral("请先选择源归档以查看最后一代配方"));

    updateActionStates();
    emit jobStateChanged();
}

void ConsolidatePage::setRunning(bool running) {
    running_ = running;
    if (running) {
        setDragActive(false);
    }
    sourceArchiveEdit_->setEnabled(!running);
    browseSourceButton_->setEnabled(!running);
    outputPathEdit_->setEnabled(!running);
    browseOutputButton_->setEnabled(!running);
    strategyWidget_->setControlsEnabled(!running);
    packJobsCombo_->setEnabled(!running);
    memBudgetCombo_->setEnabled(!running);
    maxFilesEdit_->setEnabled(!running);
    emptySelectButton_->setEnabled(!running);
    openOutputButton_->setEnabled(!running && !lastOutputArchivePath_.isEmpty());
    updateActionStates();
}

void ConsolidatePage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    configureLineEditClearIcon(sourceArchiveEdit_, tokens_);
    configureLineEditClearIcon(outputPathEdit_, tokens_);
    startConsolidateButton_->setIcon(makeIcon(IconKind::Consolidate, tokens_.accentText, 16));
    preflightIconLabel_->setPixmap(
        makeIcon(IconKind::Warning, tokens_.warn, 16).pixmap(QSize(16, 16), devicePixelRatioF()));
    leftoverIconLabel_->setPixmap(
        makeIcon(IconKind::Warning, tokens_.warn, 16).pixmap(QSize(16, 16), devicePixelRatioF()));
    emptyDropIconLabel_->setPixmap(makeIcon(IconKind::Consolidate, tokens_.iconMuted, 32)
                                       .pixmap(QSize(32, 32), devicePixelRatioF()));
    emptySelectButton_->setIcon(makeIcon(IconKind::Archive, tokens_.accentText, 14));
    strategyWidget_->applyThemeColors(tokens_);
    updateRuntimeToggleVisual();
}

void ConsolidatePage::showConsolidateResult(
    const QString &outputArchivePath, const seedarc::experimental::ConsolidateSummary &summary) {
    lastOutputArchivePath_ = outputArchivePath;
    const QFileInfo fi(outputArchivePath);
    const bool hasLeftover = !summary.leftover.empty();

    resultStatusBadge_->setText(hasLeftover ? QStringLiteral("归档已写出 · 暂存有残留")
                                            : QStringLiteral("已整理为 1 代"));
    resultStatusBadge_->setProperty("badge",
                                    hasLeftover ? QStringLiteral("warn") : QStringLiteral("ok"));
    repolish(resultStatusBadge_);

    resultPathValue_->setText(fi.fileName().isEmpty() ? outputArchivePath : fi.fileName());
    resultPathValue_->setToolTip(plainToolTip(outputArchivePath));
    resultGenDeltaValue_->setText(QStringLiteral("%1 代 → 1 代").arg(summary.generations_before));

    const QString deltaPct =
        formatSignedDeltaPercent(summary.archive_bytes_before, summary.packed.archive_bytes);
    resultSizeDeltaValue_->setText(QStringLiteral("%1 → %2（%3）")
                                       .arg(formatBytes(summary.archive_bytes_before),
                                            formatBytes(summary.packed.archive_bytes), deltaPct));
    resultSizeDeltaValue_->setToolTip(plainToolTip(
        QStringLiteral("%1 → %2").arg(formatBytesDetailed(summary.archive_bytes_before),
                                      formatBytesDetailed(summary.packed.archive_bytes))));

    resultCountsValue_->setText(QStringLiteral("%1 文件 / %2 空目录 / %3 帧")
                                    .arg(summary.packed.files)
                                    .arg(summary.packed.empty_directories)
                                    .arg(summary.packed.frames));

    const QString seedHex = formatSeedHex(summary.packed.recipe_seed);
    resultSeedValue_->setText(summary.recipe_from_last
                                  ? QStringLiteral("%1（沿用最后一代）").arg(seedHex)
                                  : QStringLiteral("%1（指定配方）").arg(seedHex));

    const QString recipeText = fromArchivePath(summary.packed.recipe);
    resultRecipeLabel_->setText(recipeText.isEmpty() ? QStringLiteral("—") : recipeText);

    if (hasLeftover) {
        leftoverTextLabel_->setText(QString::fromUtf8(
            summary.leftover.data(), static_cast<qsizetype>(summary.leftover.size())));
        leftoverBanner_->setVisible(true);
    } else {
        leftoverTextLabel_->clear();
        leftoverBanner_->setVisible(false);
    }

    openOutputButton_->setEnabled(!running_ && !lastOutputArchivePath_.isEmpty());
    resultCard_->setVisible(true);
}

QString ConsolidatePage::sourceArchivePath() const { return sourceArchivePath_; }

RuntimeConfig ConsolidatePage::currentRuntimeConfig() const {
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

CompressionResolution ConsolidatePage::currentCompressionResolution() const {
    return strategyWidget_->lastResolution();
}

bool ConsolidatePage::isInheritingLastGeneration() const noexcept {
    return strategyWidget_ != nullptr && strategyWidget_->isInheritingLastGeneration();
}

std::optional<std::uint64_t> ConsolidatePage::parsedMaxFiles() const {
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

void ConsolidatePage::setDragActive(bool active) {
    if (dragActive_ == active) {
        return;
    }
    dragActive_ = active;
    if (dropFrame_ != nullptr) {
        dropFrame_->setProperty("dragActive", active);
        repolish(dropFrame_);
    }
    if (generationsTable_ != nullptr) {
        generationsTable_->setProperty("dragActive", active);
        repolish(generationsTable_);
    }
    if (emptyDropTitle_ != nullptr) {
        emptyDropTitle_->setText(active ? QStringLiteral("松开以载入待整理的 .sarc 归档")
                                        : QStringLiteral("拖放 .sarc 归档到此处，或在左侧选择"));
    }
}

void ConsolidatePage::dragEnterEvent(QDragEnterEvent *event) {
    if (event == nullptr) {
        return;
    }
    if (!running_ && extractSingleDroppedSarc(event->mimeData()).has_value()) {
        setDragActive(true);
        event->acceptProposedAction();
        return;
    }
    setDragActive(false);
    event->ignore();
}

void ConsolidatePage::dragLeaveEvent(QDragLeaveEvent *event) {
    setDragActive(false);
    QWidget::dragLeaveEvent(event);
}

void ConsolidatePage::dropEvent(QDropEvent *event) {
    setDragActive(false);
    if (running_ || event == nullptr) {
        return;
    }
    if (const auto sarc = extractSingleDroppedSarc(event->mimeData()); sarc.has_value()) {
        setSourceArchivePath(*sarc, true);
        event->acceptProposedAction();
    }
}

bool ConsolidatePage::eventFilter(QObject *watched, QEvent *event) {
    if (watched == sourceArchiveEdit_ && event != nullptr) {
        if (event->type() == QEvent::DragEnter) {
            auto *dragEv = static_cast<QDragEnterEvent *>(event);
            if (!running_ && extractSingleDroppedSarc(dragEv->mimeData()).has_value()) {
                setDragActive(true);
                dragEv->acceptProposedAction();
                return true;
            }
            if (dragEv->mimeData()->hasUrls()) {
                dragEv->ignore();
                return true;
            }
        } else if (event->type() == QEvent::DragLeave) {
            setDragActive(false);
        } else if (event->type() == QEvent::Drop) {
            setDragActive(false);
            auto *dropEv = static_cast<QDropEvent *>(event);
            if (!running_) {
                if (const auto sarc = extractSingleDroppedSarc(dropEv->mimeData());
                    sarc.has_value()) {
                    setSourceArchivePath(*sarc, true);
                    dropEv->acceptProposedAction();
                    return true;
                }
            }
            if (dropEv->mimeData()->hasUrls()) {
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
    return QWidget::eventFilter(watched, event);
}

void ConsolidatePage::maybeSuggestOutputPath() {
    if (sourceArchivePath_.isEmpty()) {
        return;
    }
    const QString currentOutput = outputPathEdit_->text().trimmed();
    if (!currentOutput.isEmpty() && currentOutput != lastAutoSuggestedOutput_) {
        return;
    }
    const QString suggested =
        suggestDerivedArchivePath(sourceArchivePath_, QStringLiteral(".consolidated"));
    if (!suggested.isEmpty()) {
        lastAutoSuggestedOutput_ = suggested;
        outputPathEdit_->setText(suggested);
    }
}

void ConsolidatePage::updateRuntimeToggleVisual() {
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
            QStringLiteral("最大文件数无效（需 1–%1），请展开修正后才能开始整理")
                .arg(seedarc::experimental::max_archive_files));
        return;
    }

    runtimeCollapsedHint_->setProperty("role", QStringLiteral("muted"));
    repolish(runtimeCollapsedHint_);
    runtimeCollapsedHint_->setText(QStringLiteral("线程 %1 · 内存 %2").arg(jobsText, memText));
}

void ConsolidatePage::updateActionStates() {
    const bool ready = !running_ && !sourceArchiveEdit_->text().trimmed().isEmpty() &&
                       !outputPathEdit_->text().trimmed().isEmpty() && strategyWidget_->isValid() &&
                       parsedMaxFiles().has_value();
    startConsolidateButton_->setEnabled(ready);
}

void ConsolidatePage::onBrowseSourceClicked() {
    const QString current = sourceArchiveEdit_->text().trimmed();
    const QString startDir =
        current.isEmpty() ? QDir::homePath() : QFileInfo(current).absolutePath();
    const QString selected =
        QFileDialog::getOpenFileName(this, QStringLiteral("选择待整理的源归档 (.sarc)"), startDir,
                                     QStringLiteral("SeedArc 归档 (*.sarc);;所有文件 (*)"));
    if (!selected.isEmpty()) {
        setSourceArchivePath(selected, true);
    }
}

void ConsolidatePage::onSourcePathCommitted() {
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

void ConsolidatePage::onBrowseOutputClicked() {
    QString startPath = outputPathEdit_->text().trimmed();
    if (startPath.isEmpty()) {
        if (!sourceArchivePath_.isEmpty()) {
            const QString suggested =
                suggestDerivedArchivePath(sourceArchivePath_, QStringLiteral(".consolidated"));
            if (!suggested.isEmpty()) {
                startPath = suggested;
            } else {
                const QFileInfo fi(sourceArchivePath_);
                startPath = QDir::toNativeSeparators(
                    fromFsPath(toFsPath(fi.absolutePath()) /
                               toFsPath(QStringLiteral("%1.consolidated.sarc")
                                            .arg(archiveStemFromPath(sourceArchivePath_)))));
            }
        } else {
            startPath = QDir::toNativeSeparators(fromFsPath(
                toFsPath(QDir::homePath()) / toFsPath(QStringLiteral("consolidated.sarc"))));
        }
    }

    const QString selected = QFileDialog::getSaveFileName(
        this, QStringLiteral("选择整理输出归档路径（新文件）"), startPath,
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

void ConsolidatePage::onStartConsolidateClicked() {
    if (running_) {
        return;
    }

    const QString rawSource = sourceArchiveEdit_->text().trimmed();
    if (rawSource.isEmpty()) {
        showWarningDialog(this, QStringLiteral("未选择源归档"),
                          QStringLiteral("请先选择要整理的源 .sarc 归档文件。"));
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

    ConsolidateRequest request;
    request.archivePath = sourcePath;
    request.outputArchive = outputArchive;
    request.inheritLastRecipe = strategyWidget_->isInheritingLastGeneration();
    request.compression = strategyWidget_->config();
    request.runtime = currentRuntimeConfig();
    request.runtime.maxFiles = *maxFilesOpt;

    emit consolidateRequested(request);
}

} // namespace seedarc::gui
