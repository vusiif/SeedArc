// SPDX-License-Identifier: GPL-3.0-or-later
#include "splice_page.hpp"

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
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSize>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace seedarc::gui {

namespace {

constexpr int kPreflightDebounceMs = 250;
constexpr int kInputColOrder = 0;
constexpr int kInputColName = 1;
constexpr int kInputColSize = 2;
constexpr int kInputColPath = 3;

constexpr int kInputColOrderWidth = 56;
constexpr int kInputColNameWidth = 190;
constexpr int kInputColSizeWidth = 96;

constexpr int kSourceColGenWidth = 52;

bool hasAnyDroppedSarc(const QMimeData *mimeData) {
    if (mimeData == nullptr || !mimeData->hasUrls()) {
        return false;
    }
    for (const QUrl &url : mimeData->urls()) {
        if (!url.isLocalFile()) {
            continue;
        }
        const QString local = QDir::toNativeSeparators(url.toLocalFile().trimmed());
        if (local.endsWith(QStringLiteral(".sarc"), Qt::CaseInsensitive) &&
            !fsPathIsDirectory(local)) {
            return true;
        }
    }
    return false;
}

QStringList extractDroppedSarcs(const QMimeData *mimeData) {
    QStringList result;
    if (mimeData == nullptr || !mimeData->hasUrls()) {
        return result;
    }
    for (const QUrl &url : mimeData->urls()) {
        if (!url.isLocalFile()) {
            continue;
        }
        const QString local = QDir::toNativeSeparators(url.toLocalFile().trimmed());
        if (local.endsWith(QStringLiteral(".sarc"), Qt::CaseInsensitive) &&
            !fsPathIsDirectory(local)) {
            result.push_back(local);
        }
    }
    return result;
}

QString normalizedInputKey(const QString &path) {
    const QString cleaned = QDir::cleanPath(QFileInfo(path.trimmed()).absoluteFilePath());
#ifdef _WIN32
    return cleaned.toCaseFolded();
#else
    return cleaned;
#endif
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

std::optional<std::uint64_t> queryFileSize(const QString &path) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(toFsPath(path), ec);
    if (ec) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(sz);
}

QString formatPlanIssueLine(const seedarc::experimental::PlanIssue &issue,
                            const QStringList &archives) {
    QString line = QStringLiteral("[%1]").arg(errorTitle(issue.code));
    if (issue.input.has_value()) {
        const std::uint32_t idx = *issue.input;
        if (idx < static_cast<std::size_t>(archives.size())) {
            const QFileInfo fi(archives[static_cast<qsizetype>(idx)]);
            const QString name =
                fi.fileName().isEmpty() ? archives[static_cast<qsizetype>(idx)] : fi.fileName();
            line.append(QStringLiteral(" 输入 #%1 (%2)").arg(idx + 1).arg(name));
        } else {
            line.append(QStringLiteral(" 输入 #%1").arg(idx + 1));
        }
    }
    const QString msg =
        QString::fromUtf8(issue.message.data(), static_cast<qsizetype>(issue.message.size()));
    if (!msg.isEmpty()) {
        line.append(QStringLiteral(" — %1").arg(msg));
    }
    return line;
}

} // namespace

SplicePage::SplicePage(QWidget *parent)
    : QWidget(parent), tokens_(themeTokens(PaletteId::Cobalt, true)),
      preflightDebounceTimer_(new QTimer(this)) {
    setAcceptDrops(true);
    preflightDebounceTimer_->setSingleShot(true);
    preflightDebounceTimer_->setInterval(kPreflightDebounceMs);
    connect(preflightDebounceTimer_, &QTimer::timeout, this,
            [this]() { triggerPreflightCheck(false); });

    setupUi();
    populateRuntimeCombos();
    initializeDefaults(SettingsStore::factoryDefaults());
    applyThemeColors(tokens_);
    rebuildInputTable(-1); // empty-state framing and header visibility
    updatePreflightCard();
    updateActionStates();
}

void SplicePage::setupUi() {
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(createLeftControlPane(), 0);
    root->addWidget(createRightCanvasPane(), 1);
}

QWidget *SplicePage::createLeftControlPane() {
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

    auto *titleLabel = new QLabel(QStringLiteral("拼包（合并归档）"), ctrlTop);
    titleLabel->setProperty("role", QStringLiteral("pageTitle"));
    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);

    auto *modeBadge = new QLabel(QStringLiteral("不重压"), ctrlTop);
    modeBadge->setProperty("badge", QStringLiteral("accent"));
    modeBadge->setToolTip(
        QStringLiteral("按顺序原样拷贝各输入归档的压缩帧，不重新压缩，原归档保持不变"));
    headingRow->addWidget(modeBadge);
    topLayout->addLayout(headingRow);

    // Output archive selector
    outputPathEdit_ = new ElidedPathEdit(ctrlTop);
    outputPathEdit_->setPlaceholderText(QStringLiteral("新输出 .sarc 路径…"));
    configureLineEditClearIcon(outputPathEdit_, tokens_);
    outputPathEdit_->setAccessibleName(QStringLiteral("拼包输出归档路径"));

    auto *outputGroup = new QVBoxLayout();
    outputGroup->setContentsMargins(0, 0, 0, 0);
    outputGroup->setSpacing(metrics::kSpace1);
    outputGroup->addWidget(
        makeFieldLabel(QStringLiteral("新输出归档 (.sarc)"), ctrlTop, outputPathEdit_));

    auto *outputRow = new QHBoxLayout();
    outputRow->setContentsMargins(0, 0, 0, 0);
    outputRow->setSpacing(metrics::kSpace2);

    browseOutputButton_ = new QPushButton(QStringLiteral("浏览…"), ctrlTop);
    browseOutputButton_->setAccessibleName(QStringLiteral("浏览拼包输出归档路径"));
    outputRow->addWidget(outputPathEdit_, 1);
    outputRow->addWidget(browseOutputButton_, 0);
    outputGroup->addLayout(outputRow);
    topLayout->addLayout(outputGroup);

    // The actions sit in a fixed bar at the bottom of the pane (added after the scroll area),
    // after the settings they use, as on the pack page.
    auto *ctrlBottom = new QWidget(pane);
    ctrlBottom->setObjectName(QStringLiteral("CtrlBottom"));
    ctrlBottom->setAttribute(Qt::WA_StyledBackground, true);
    auto *ctaGroup = new QVBoxLayout(ctrlBottom);
    ctaGroup->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                 metrics::kSpace3);
    ctaGroup->setSpacing(metrics::kSpace2);

    startSpliceButton_ = new QPushButton(QStringLiteral("开始拼包"), ctrlBottom);
    startSpliceButton_->setProperty("variant", QStringLiteral("primary"));
    startSpliceButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);
    startSpliceButton_->setIconSize(QSize(16, 16));
    startSpliceButton_->setToolTip(QStringLiteral("预检通过且与当前列表和输出路径一致后可用"));
    ctaGroup->addWidget(startSpliceButton_);

    recheckButton_ = new QPushButton(QStringLiteral("重新预检"), ctrlBottom);
    recheckButton_->setIconSize(QSize(14, 14));
    recheckButton_->setToolTip(QStringLiteral("仅核对各输入归档头部与索引，不写出任何文件"));
    ctaGroup->addWidget(recheckButton_);

    paneLayout->addWidget(ctrlTop, 0);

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

    // Card 1: Splice rules card
    rulesCard_ = new QFrame(scrollContent);
    rulesCard_->setProperty("card", true);
    rulesCard_->setProperty("subtle", true);

    auto *rulesLayout = new QVBoxLayout(rulesCard_);
    rulesLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                    metrics::kSpace3);
    rulesLayout->setSpacing(metrics::kSpace2);

    auto *rulesHeader = new QHBoxLayout();
    rulesHeader->setContentsMargins(0, 0, 0, 0);
    rulesHeader->setSpacing(metrics::kSpace2);

    rulesIconLabel_ = new QLabel(rulesCard_);
    rulesIconLabel_->setFixedSize(16, 16);
    rulesIconLabel_->setAlignment(Qt::AlignCenter);

    auto *rulesTitle = new QLabel(QStringLiteral("拼包规则说明"), rulesCard_);
    rulesTitle->setProperty("role", QStringLiteral("cardTitle"));

    rulesHeader->addWidget(rulesIconLabel_, 0, Qt::AlignVCenter);
    rulesHeader->addWidget(rulesTitle, 0, Qt::AlignVCenter);
    rulesHeader->addStretch(1);
    rulesLayout->addLayout(rulesHeader);

    auto *rulesBody = new QLabel(rulesCard_);
    rulesBody->setProperty("role", QStringLiteral("secondary"));
    rulesBody->setFont(uiFont(8.5));
    rulesBody->setWordWrap(true);
    rulesBody->setMinimumWidth(0);
    setProseText(rulesBody,
                 QStringLiteral("按顺序把多个归档的全部代接成一个新包，帧原样拷贝不重压；"
                                "同名/大小写/文件目录冲突一律拒绝；空目录包只能排第一位。"
                                "原归档保持不变，输出文件不能已存在。"));
    rulesLayout->addWidget(rulesBody);
    scrollLayout->addWidget(rulesCard_);

    // Card 2: Runtime options collapsible card
    runtimeCard_ = new QFrame(scrollContent);
    runtimeCard_->setProperty("card", true);

    auto *runtimeLayout = new QVBoxLayout(runtimeCard_);
    runtimeLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                      metrics::kSpace3);
    runtimeLayout->setSpacing(metrics::kSpace2);

    auto *runtimeHeader = new QHBoxLayout();
    runtimeHeader->setContentsMargins(0, 0, 0, 0);
    runtimeHeader->setSpacing(metrics::kSpace1);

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

    runtimeHeader->addWidget(runtimeFoldButton_, 0, Qt::AlignVCenter);
    runtimeHeader->addWidget(runtimeTitleLabel_, 0, Qt::AlignVCenter);
    runtimeHeader->addStretch(1);
    runtimeLayout->addLayout(runtimeHeader);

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
    runtimeBodyLayout->setSpacing(metrics::kSpace2);

    auto *runtimeGrid = new QGridLayout();
    runtimeGrid->setContentsMargins(0, 0, 0, 0);
    runtimeGrid->setHorizontalSpacing(metrics::kSpace2);
    runtimeGrid->setVerticalSpacing(metrics::kSpace1);
    runtimeGrid->setColumnStretch(0, 1);
    runtimeGrid->setColumnStretch(1, 1);

    extractJobsCombo_ = makeComboBox(runtimeBody_);
    extractJobsCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    extractJobsCombo_->setMinimumWidth(0);
    extractJobsCombo_->setAccessibleName(QStringLiteral("拼包校验解码线程数"));

    memBudgetCombo_ = makeComboBox(runtimeBody_);
    memBudgetCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    memBudgetCombo_->setMinimumWidth(0);
    memBudgetCombo_->setAccessibleName(QStringLiteral("拼包校验内存预算"));

    auto *jobsLabel =
        makeFieldLabel(QStringLiteral("解码线程 (--jobs)"), runtimeBody_, extractJobsCombo_);
    jobsLabel->setWordWrap(true);
    jobsLabel->setMinimumWidth(0);
    jobsLabel->setAlignment(Qt::AlignLeft | Qt::AlignBottom);

    auto *memLabel = makeFieldLabel(QStringLiteral("内存预算"), runtimeBody_, memBudgetCombo_);
    memLabel->setWordWrap(true);
    memLabel->setMinimumWidth(0);
    memLabel->setAlignment(Qt::AlignLeft | Qt::AlignBottom);

    runtimeGrid->addWidget(jobsLabel, 0, 0);
    runtimeGrid->addWidget(memLabel, 0, 1);
    runtimeGrid->addWidget(extractJobsCombo_, 1, 0);
    runtimeGrid->addWidget(memBudgetCombo_, 1, 1);
    runtimeBodyLayout->addLayout(runtimeGrid);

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
    runtimeLayout->addLayout(runtimeStack);
    scrollLayout->addWidget(runtimeCard_);

    // Card 3: Splice completion result card (hidden until completion)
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

    auto *resultTitle = new QLabel(QStringLiteral("拼包完成结果"), resultCard_);
    resultTitle->setProperty("role", QStringLiteral("cardTitle"));

    auto *resultBadge = new QLabel(QStringLiteral("已完成"), resultCard_);
    resultBadge->setProperty("badge", QStringLiteral("ok"));

    resultHeader->addWidget(resultTitle);
    resultHeader->addWidget(resultBadge);
    resultHeader->addStretch(1);
    resultLayout->addLayout(resultHeader);

    resultPathValue_ = makeKvValue(resultCard_, true);
    resultGenFramesValue_ = makeKvValue(resultCard_, false);
    resultCountsValue_ = makeKvValue(resultCard_, false);
    resultSizeValue_ = makeKvValue(resultCard_, false);

    resultLayout->addLayout(makeKvRow(QStringLiteral("新归档"), resultPathValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("代数 / 帧数"), resultGenFramesValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("文件 / 空目录"), resultCountsValue_, resultCard_));
    resultLayout->addLayout(makeKvRow(QStringLiteral("归档体积"), resultSizeValue_, resultCard_));

    openOutputButton_ = new QPushButton(QStringLiteral("在浏览页打开"), resultCard_);
    openOutputButton_->setProperty("size", QStringLiteral("sm"));
    resultLayout->addWidget(openOutputButton_);

    auto *sourcesLabel = new QLabel(QStringLiteral("各代来源映射"), resultCard_);
    sourcesLabel->setProperty("role", QStringLiteral("sectionTitle"));
    sourcesLabel->setFont(uiFont(8.5));
    resultLayout->addWidget(sourcesLabel);

    resultSourcesTable_ = new QTableWidget(0, 2, resultCard_);
    resultSourcesTable_->setHorizontalHeaderLabels(
        {QStringLiteral("新代"), QStringLiteral("来源归档与原代号")});
    resultSourcesTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    resultSourcesTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    resultSourcesTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    resultSourcesTable_->setAlternatingRowColors(true);
    resultSourcesTable_->setShowGrid(false);
    resultSourcesTable_->setWordWrap(false);
    resultSourcesTable_->verticalHeader()->setVisible(false);
    resultSourcesTable_->verticalHeader()->setDefaultSectionSize(26);
    resultSourcesTable_->horizontalHeader()->setHighlightSections(false);
    resultSourcesTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    resultSourcesTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    resultSourcesTable_->setColumnWidth(0, kSourceColGenWidth);
    resultSourcesTable_->setAccessibleName(QStringLiteral("拼包结果各代来源表"));
    installFullRowHover(resultSourcesTable_);
    resultLayout->addWidget(resultSourcesTable_);

    scrollLayout->addWidget(resultCard_);
    scrollLayout->addStretch(1);
    scrollArea->setWidget(scrollContent);
    paneLayout->addWidget(scrollArea, 1);
    paneLayout->addWidget(ctrlBottom, 0);

    // Wire left pane signals
    connect(browseOutputButton_, &QPushButton::clicked, this, &SplicePage::onBrowseOutputClicked);
    connect(outputPathEdit_, &QLineEdit::textChanged, this, [this]() {
        if (updatingUi_) {
            return;
        }
        invalidatePreflightAndMaybeSchedule();
    });
    connect(startSpliceButton_, &QPushButton::clicked, this, &SplicePage::onStartSpliceClicked);
    connect(recheckButton_, &QPushButton::clicked, this, &SplicePage::onRecheckClicked);
    connect(openOutputButton_, &QPushButton::clicked, this, [this]() {
        if (!running_ && !lastOutputArchivePath_.isEmpty()) {
            emit openArchiveRequested(lastOutputArchivePath_);
        }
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
        updateRuntimeToggleVisual();
        emit jobStateChanged();
    };
    connect(extractJobsCombo_, &QComboBox::currentIndexChanged, this,
            [onRuntimeEdited](int) { onRuntimeEdited(); });
    connect(memBudgetCombo_, &QComboBox::currentIndexChanged, this,
            [onRuntimeEdited](int) { onRuntimeEdited(); });

    return pane;
}

QWidget *SplicePage::createRightCanvasPane() {
    auto *canvas = new QWidget(this);
    canvas->setObjectName(QStringLiteral("CanvasPane"));
    canvas->setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(canvas);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Top bar (reserves native caption controls on the right)
    auto *bar = new QWidget(canvas);
    bar->setObjectName(QStringLiteral("CanvasBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(metrics::kTopBarMinHeight);

    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace1,
                                  metrics::kSpace3 + metrics::kCaptionControlsWidth,
                                  metrics::kSpace1);
    barLayout->setSpacing(metrics::kSpace2);

    addArchivesButton_ = new QPushButton(QStringLiteral("添加归档…"), bar);
    addArchivesButton_->setProperty("size", QStringLiteral("sm"));
    addArchivesButton_->setIconSize(QSize(14, 14));
    addArchivesButton_->setAccessibleName(QStringLiteral("添加待拼接的归档文件"));

    moveUpButton_ = new QPushButton(QStringLiteral("上移"), bar);
    moveUpButton_->setProperty("size", QStringLiteral("sm"));
    moveUpButton_->setIconSize(QSize(14, 14));
    moveUpButton_->setAccessibleName(QStringLiteral("将选中的输入归档上移一位"));

    moveDownButton_ = new QPushButton(QStringLiteral("下移"), bar);
    moveDownButton_->setProperty("size", QStringLiteral("sm"));
    moveDownButton_->setIconSize(QSize(14, 14));
    moveDownButton_->setAccessibleName(QStringLiteral("将选中的输入归档下移一位"));

    removeSelectedButton_ = new QPushButton(QStringLiteral("移除所选"), bar);
    removeSelectedButton_->setProperty("size", QStringLiteral("sm"));
    removeSelectedButton_->setAccessibleName(QStringLiteral("移除选中的输入归档"));

    clearListButton_ = new QPushButton(QStringLiteral("清空"), bar);
    clearListButton_->setProperty("variant", QStringLiteral("ghost"));
    clearListButton_->setProperty("size", QStringLiteral("sm"));
    clearListButton_->setAccessibleName(QStringLiteral("清空全部输入归档"));

    inputCountBadge_ = new QLabel(QStringLiteral("0 个输入归档"), bar);
    inputCountBadge_->setProperty("badge", QStringLiteral("neutral"));

    barLayout->addWidget(addArchivesButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(moveUpButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(moveDownButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(removeSelectedButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(clearListButton_, 0, Qt::AlignVCenter);
    barLayout->addStretch(1);
    barLayout->addWidget(inputCountBadge_, 0, Qt::AlignVCenter);
    layout->addWidget(bar, 0);

    // Canvas body
    auto *body = new QWidget(canvas);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace3, metrics::kSpace4,
                                   metrics::kSpace3);
    bodyLayout->setSpacing(metrics::kSpace3);

    // 1. Input archive order card
    auto *listCard = new QFrame(body);
    listCard_ = listCard;
    listCard->setProperty("card", true);
    listCard->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    auto *listCardLayout = new QVBoxLayout(listCard);
    listCardLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                       metrics::kSpace3);
    listCardLayout->setSpacing(metrics::kSpace2);

    listHeaderRow_ = new QWidget(listCard);
    auto *listHeader = new QHBoxLayout(listHeaderRow_);
    listHeader->setContentsMargins(0, 0, 0, 0);
    listHeader->setSpacing(metrics::kSpace2);

    auto *listTitle = new QLabel(QStringLiteral("输入归档列表（按顺序拼接）"), listCard);
    listTitle->setProperty("role", QStringLiteral("cardTitle"));

    auto *listHint = new QLabel(
        QStringLiteral("可拖放 .sarc 文件添加；按 Delete / Backspace 移除选中行"), listCard);
    listHint->setProperty("role", QStringLiteral("muted"));

    listHeader->addWidget(listTitle);
    listHeader->addStretch(1);
    listHeader->addWidget(listHint);
    listCardLayout->addWidget(listHeaderRow_);

    listStack_ = new QStackedWidget(listCard);
    listStack_->setMinimumHeight(170);

    // Page 0: Empty drop well
    auto *emptyPage = new QWidget(listStack_);
    auto *emptyLayout = new QVBoxLayout(emptyPage);
    emptyLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace3, metrics::kSpace4,
                                    metrics::kSpace3);

    dropFrame_ = new QFrame(emptyPage);
    dropFrame_->setProperty("dropWell", true);
    dropFrame_->setProperty("dragActive", false);
    dropFrame_->setMinimumWidth(340);
    dropFrame_->setMaximumWidth(500);

    auto *dropInner = new QVBoxLayout(dropFrame_);
    dropInner->setContentsMargins(metrics::kSpace6, metrics::kSpace4, metrics::kSpace6,
                                  metrics::kSpace4);
    dropInner->setSpacing(metrics::kSpace2);

    emptyDropIconLabel_ = new QLabel(dropFrame_);
    emptyDropIconLabel_->setAlignment(Qt::AlignCenter);
    emptyDropIconLabel_->setFixedSize(36, 36);

    emptyDropTitle_ = new QLabel(QStringLiteral("拖放 2 个及以上 .sarc 归档到此处"), dropFrame_);
    emptyDropTitle_->setAlignment(Qt::AlignCenter);
    emptyDropTitle_->setProperty("role", QStringLiteral("title"));

    auto *emptySub = new QLabel(
        QStringLiteral("各输入归档的代将按列表顺序从 #0 重新编号，帧原样拷贝不重压"), dropFrame_);
    emptySub->setAlignment(Qt::AlignCenter);
    emptySub->setProperty("role", QStringLiteral("muted"));
    emptySub->setWordWrap(true);

    emptyAddButton_ = new QPushButton(QStringLiteral("添加归档…"), dropFrame_);
    emptyAddButton_->setProperty("variant", QStringLiteral("primary"));
    emptyAddButton_->setIconSize(QSize(14, 14));

    dropInner->addWidget(emptyDropIconLabel_, 0, Qt::AlignCenter);
    dropInner->addWidget(emptyDropTitle_);
    dropInner->addWidget(emptySub);
    dropInner->addWidget(emptyAddButton_, 0, Qt::AlignCenter);

    emptyLayout->addStretch(1);
    emptyLayout->addWidget(dropFrame_, 0, Qt::AlignCenter);
    emptyLayout->addStretch(1);

    // Page 1: Input archives table
    inputTable_ = new QTableWidget(0, 4, listStack_);
    inputTable_->setProperty("dragActive", false);
    inputTable_->setHorizontalHeaderLabels({QStringLiteral("顺序"), QStringLiteral("文件名"),
                                            QStringLiteral("大小"), QStringLiteral("完整路径")});
    inputTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    inputTable_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    inputTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    inputTable_->setAlternatingRowColors(true);
    inputTable_->setShowGrid(false);
    inputTable_->setWordWrap(false);
    inputTable_->verticalHeader()->setVisible(false);
    inputTable_->verticalHeader()->setDefaultSectionSize(32);
    inputTable_->setAccessibleName(QStringLiteral("待拼接输入归档列表"));
    inputTable_->installEventFilter(this);
    installFullRowHover(inputTable_);

    auto *inHeader = inputTable_->horizontalHeader();
    inHeader->setHighlightSections(false);
    inHeader->setStretchLastSection(false);
    inHeader->setSectionResizeMode(kInputColOrder, QHeaderView::Fixed);
    inHeader->setSectionResizeMode(kInputColName, QHeaderView::Interactive);
    inHeader->setSectionResizeMode(kInputColSize, QHeaderView::Fixed);
    inHeader->setSectionResizeMode(kInputColPath, QHeaderView::Stretch);
    inputTable_->setColumnWidth(kInputColOrder, kInputColOrderWidth);
    inputTable_->setColumnWidth(kInputColName, kInputColNameWidth);
    inputTable_->setColumnWidth(kInputColSize, kInputColSizeWidth);

    listStack_->addWidget(emptyPage);
    listStack_->addWidget(inputTable_);
    listStack_->setCurrentIndex(0);
    listCardLayout->addWidget(listStack_, 1);

    bodyLayout->addWidget(listCard, 3);

    // 2. Preflight Result Card (visible once inputs added or checked)
    preflightCard_ = new QFrame(body);
    preflightCard_->setProperty("card", true);
    preflightCard_->setVisible(false);
    preflightCard_->setMinimumHeight(180);

    auto *pfLayout = new QVBoxLayout(preflightCard_);
    pfLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                 metrics::kSpace3);
    pfLayout->setSpacing(metrics::kSpace2);

    auto *pfHeader = new QHBoxLayout();
    pfHeader->setContentsMargins(0, 0, 0, 0);
    pfHeader->setSpacing(metrics::kSpace2);

    auto *pfTitle = new QLabel(QStringLiteral("预检结果"), preflightCard_);
    pfTitle->setProperty("role", QStringLiteral("cardTitle"));

    preflightBadge_ = new QLabel(QStringLiteral("待预检"), preflightCard_);
    preflightBadge_->setProperty("badge", QStringLiteral("neutral"));

    pfHeader->addWidget(pfTitle, 0, Qt::AlignVCenter);
    pfHeader->addWidget(preflightBadge_, 0, Qt::AlignVCenter);
    pfHeader->addStretch(1);
    pfLayout->addLayout(pfHeader);

    preflightStack_ = new QStackedWidget(preflightCard_);

    // Preflight Page 0: Idle / checking / cancelled hint
    auto *pfIdlePage = new QWidget(preflightStack_);
    auto *pfIdleLayout = new QVBoxLayout(pfIdlePage);
    pfIdleLayout->setContentsMargins(0, metrics::kSpace1, 0, 0);
    pfIdleLayout->setSpacing(metrics::kSpace2);

    preflightHintLabel_ = new QLabel(pfIdlePage);
    preflightHintLabel_->setTextFormat(Qt::PlainText);
    preflightHintLabel_->setProperty("role", QStringLiteral("secondary"));
    preflightHintLabel_->setFont(uiFont(9.0));
    preflightHintLabel_->setWordWrap(true);
    preflightHintLabel_->setMinimumWidth(0);
    pfIdleLayout->addWidget(preflightHintLabel_);
    pfIdleLayout->addStretch(1);

    // Preflight Page 1: Issues / conflicts
    auto *pfErrorPage = new QWidget(preflightStack_);
    auto *pfErrorLayout = new QVBoxLayout(pfErrorPage);
    pfErrorLayout->setContentsMargins(0, 0, 0, 0);
    pfErrorLayout->setSpacing(metrics::kSpace2);

    conflictBanner_ = new QFrame(pfErrorPage);
    conflictBanner_->setProperty("noticeBanner", QStringLiteral("warn"));
    conflictBanner_->setVisible(false);

    auto *conflictLayout = new QHBoxLayout(conflictBanner_);
    conflictLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace2, metrics::kSpace3,
                                       metrics::kSpace2);
    conflictLayout->setSpacing(metrics::kSpace2);

    conflictIconLabel_ = new QLabel(conflictBanner_);
    conflictIconLabel_->setFixedSize(16, 16);
    conflictIconLabel_->setAlignment(Qt::AlignCenter);

    conflictCountLabel_ = new QLabel(conflictBanner_);
    conflictCountLabel_->setTextFormat(Qt::PlainText);
    QFont conflictFont = uiFont(9.0);
    conflictFont.setWeight(QFont::DemiBold);
    conflictCountLabel_->setFont(conflictFont);
    conflictCountLabel_->setProperty("role", QStringLiteral("warnHint"));
    conflictCountLabel_->setWordWrap(true);
    conflictCountLabel_->setMinimumWidth(0);
    conflictCountLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    conflictLayout->addWidget(conflictIconLabel_, 0, Qt::AlignVCenter);
    conflictLayout->addWidget(conflictCountLabel_, 1, Qt::AlignVCenter);
    pfErrorLayout->addWidget(conflictBanner_, 0);

    issuesTextEdit_ = new QPlainTextEdit(pfErrorPage);
    issuesTextEdit_->setReadOnly(true);
    issuesTextEdit_->setFont(uiFont(8.5));
    issuesTextEdit_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    issuesTextEdit_->setAccessibleName(QStringLiteral("拼包预检问题列表"));
    pfErrorLayout->addWidget(issuesTextEdit_, 1);

    // Preflight Page 2: OK preview + non-decode disclaimer
    auto *pfOkPage = new QWidget(preflightStack_);
    auto *pfOkLayout = new QVBoxLayout(pfOkPage);
    pfOkLayout->setContentsMargins(0, 0, 0, 0);
    pfOkLayout->setSpacing(metrics::kSpace2);

    auto *statsRow = new QHBoxLayout();
    statsRow->setContentsMargins(0, 0, 0, 0);
    statsRow->setSpacing(metrics::kSpace2);
    statsRow->addWidget(makeStatChip(QStringLiteral("总代数"), statGenValue_, pfOkPage, false), 1);
    statsRow->addWidget(makeStatChip(QStringLiteral("文件数"), statFilesValue_, pfOkPage, true), 1);
    statsRow->addWidget(makeStatChip(QStringLiteral("空目录"), statEmptyDirsValue_, pfOkPage, true),
                        1);
    statsRow->addWidget(makeStatChip(QStringLiteral("总帧数"), statFramesValue_, pfOkPage, true),
                        1);
    statsRow->addWidget(makeStatChip(QStringLiteral("预计新包"), statSizeValue_, pfOkPage, false),
                        1);
    pfOkLayout->addLayout(statsRow);

    preflightSizeDetailLabel_ = new QLabel(pfOkPage);
    preflightSizeDetailLabel_->setTextFormat(Qt::PlainText);
    preflightSizeDetailLabel_->setProperty("role", QStringLiteral("secondary"));
    preflightSizeDetailLabel_->setFont(uiFont(8.5));
    preflightSizeDetailLabel_->setWordWrap(true);
    preflightSizeDetailLabel_->setMinimumWidth(0);
    preflightSizeDetailLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pfOkLayout->addWidget(preflightSizeDetailLabel_);

    preflightDisclaimerBanner_ = new QFrame(pfOkPage);
    preflightDisclaimerBanner_->setProperty("noticeBanner", QStringLiteral("warn"));

    auto *disclaimerLayout = new QHBoxLayout(preflightDisclaimerBanner_);
    disclaimerLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace2, metrics::kSpace3,
                                         metrics::kSpace2);
    disclaimerLayout->setSpacing(metrics::kSpace2);

    preflightDisclaimerIcon_ = new QLabel(preflightDisclaimerBanner_);
    preflightDisclaimerIcon_->setFixedSize(16, 16);
    preflightDisclaimerIcon_->setAlignment(Qt::AlignCenter);

    preflightDisclaimerLabel_ = new QLabel(
        QStringLiteral(
            "注意：预检仅核对头部与索引，不解码帧内容；帧内损坏将在正式拼包时校验并报告。"),
        preflightDisclaimerBanner_);
    preflightDisclaimerLabel_->setTextFormat(Qt::PlainText);
    preflightDisclaimerLabel_->setFont(uiFont(8.5));
    preflightDisclaimerLabel_->setWordWrap(true);
    preflightDisclaimerLabel_->setMinimumWidth(0);

    disclaimerLayout->addWidget(preflightDisclaimerIcon_, 0, Qt::AlignVCenter);
    disclaimerLayout->addWidget(preflightDisclaimerLabel_, 1, Qt::AlignVCenter);
    pfOkLayout->addWidget(preflightDisclaimerBanner_);
    pfOkLayout->addStretch(1);

    preflightStack_->addWidget(pfIdlePage);  // 0
    preflightStack_->addWidget(pfErrorPage); // 1
    preflightStack_->addWidget(pfOkPage);    // 2
    preflightStack_->setCurrentIndex(0);
    pfLayout->addWidget(preflightStack_, 1);

    bodyLayout->addWidget(preflightCard_, 2);
    layout->addWidget(body, 1);

    // Wire right canvas signals
    connect(addArchivesButton_, &QPushButton::clicked, this, &SplicePage::onAddArchivesClicked);
    connect(emptyAddButton_, &QPushButton::clicked, this, &SplicePage::onAddArchivesClicked);
    connect(moveUpButton_, &QPushButton::clicked, this, &SplicePage::onMoveUpClicked);
    connect(moveDownButton_, &QPushButton::clicked, this, &SplicePage::onMoveDownClicked);
    connect(removeSelectedButton_, &QPushButton::clicked, this,
            &SplicePage::onRemoveSelectedClicked);
    connect(clearListButton_, &QPushButton::clicked, this, &SplicePage::onClearListClicked);
    connect(inputTable_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this]() { updateActionStates(); });

    return canvas;
}

void SplicePage::populateRuntimeCombos() {
    populateJobCombo(extractJobsCombo_, QStringLiteral("auto（≤8）"));
    populateMemBudgetCombo(memBudgetCombo_);
}

void SplicePage::applyRuntimeToWidgets(const RuntimeConfig &runtime) {
    updatingUi_ = true;

    std::optional<unsigned> jobsOpt;
    if (runtime.extractJobs.has_value()) {
        jobsOpt = static_cast<unsigned>(*runtime.extractJobs);
    }
    selectJobCombo(extractJobsCombo_, jobsOpt);
    selectMemBudgetCombo(memBudgetCombo_, runtime.memoryBudgetBytes);

    updatingUi_ = false;
}

void SplicePage::initializeDefaults(const AppSettings &defaults) {
    defaultRuntime_ = defaults.runtime;
    applyRuntimeToWidgets(defaultRuntime_);
    updateRuntimeToggleVisual();
    updateActionStates();
}

void SplicePage::syncDefaults(const AppSettings &previousDefaults, const AppSettings &newDefaults) {
    const RuntimeConfig current = currentRuntimeConfig();
    const bool matchedPrev =
        (current.extractJobs == previousDefaults.runtime.extractJobs &&
         current.memoryBudgetBytes == previousDefaults.runtime.memoryBudgetBytes);

    defaultRuntime_ = newDefaults.runtime;
    if (matchedPrev) {
        applyRuntimeToWidgets(newDefaults.runtime);
    }

    updateRuntimeToggleVisual();
    emit jobStateChanged();
}

void SplicePage::setRunning(bool running) {
    running_ = running;
    if (running) {
        preflightDebounceTimer_->stop();
        setDragActive(false);
    }
    outputPathEdit_->setEnabled(!running);
    browseOutputButton_->setEnabled(!running);
    extractJobsCombo_->setEnabled(!running);
    memBudgetCombo_->setEnabled(!running);
    addArchivesButton_->setEnabled(!running);
    emptyAddButton_->setEnabled(!running);
    openOutputButton_->setEnabled(!running && !lastOutputArchivePath_.isEmpty());
    updateActionStates();
}

void SplicePage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    configureLineEditClearIcon(outputPathEdit_, tokens_);
    startSpliceButton_->setIcon(makeIcon(IconKind::Splice, tokens_.accentText, 16));
    recheckButton_->setIcon(makeIcon(IconKind::Refresh, tokens_.textSecondary, 14));
    rulesIconLabel_->setPixmap(
        makeIcon(IconKind::Info, tokens_.accentFg, 16).pixmap(QSize(16, 16), devicePixelRatioF()));
    addArchivesButton_->setIcon(makeIcon(IconKind::Plus, tokens_.text, 14));
    moveUpButton_->setIcon(makeIcon(IconKind::ArrowUp, tokens_.text, 14));
    moveDownButton_->setIcon(makeIcon(IconKind::ArrowDown, tokens_.text, 14));
    emptyDropIconLabel_->setPixmap(makeIcon(IconKind::Splice, tokens_.iconMuted, 32)
                                       .pixmap(QSize(32, 32), devicePixelRatioF()));
    emptyAddButton_->setIcon(makeIcon(IconKind::Plus, tokens_.accentText, 14));
    conflictIconLabel_->setPixmap(
        makeIcon(IconKind::Warning, tokens_.warn, 16).pixmap(QSize(16, 16), devicePixelRatioF()));
    preflightDisclaimerIcon_->setPixmap(
        makeIcon(IconKind::Warning, tokens_.warn, 16).pixmap(QSize(16, 16), devicePixelRatioF()));
    updateRuntimeToggleVisual();
}

void SplicePage::setSpliceCheckResult(const QStringList &archivePaths, const QString &outputArchive,
                                      const seedarc::experimental::GenerationsCheck &check) {
    preflightErrorMessage_.clear();

    if (!matchesCurrentSelection(archivePaths, outputArchive)) {
        preflightState_ = PreflightState::Idle;
        lastCheck_ = {};
        checkedArchivePaths_.clear();
        checkedOutputArchive_.clear();
        updatePreflightCard();
        updateActionStates();
        if (!running_ && inputEntries_.size() >= 2U && !outputArchivePath().isEmpty() &&
            !preflightDebounceTimer_->isActive()) {
            preflightDebounceTimer_->start();
        }
        return;
    }

    checkedArchivePaths_ = archivePaths;
    checkedOutputArchive_ = outputArchive;
    lastCheck_ = check;
    preflightState_ = PreflightState::Ready;

    updatePreflightCard();
    updateActionStates();
    emit jobStateChanged();
}

void SplicePage::setSpliceCheckCancelled() {
    preflightDebounceTimer_->stop();
    preflightState_ = PreflightState::Cancelled;
    preflightErrorMessage_.clear();
    lastCheck_ = {};
    checkedArchivePaths_.clear();
    checkedOutputArchive_.clear();

    updatePreflightCard();
    updateActionStates();
    emit jobStateChanged();
}

void SplicePage::setSpliceCheckFailed(const QString &message) {
    preflightDebounceTimer_->stop();
    preflightState_ = PreflightState::Failed;
    preflightErrorMessage_ = message.trimmed();
    lastCheck_ = {};
    checkedArchivePaths_.clear();
    checkedOutputArchive_.clear();

    updatePreflightCard();
    updateActionStates();
    emit jobStateChanged();
}

void SplicePage::cancelPendingPreflight() {
    preflightDebounceTimer_->stop();
    if (preflightState_ == PreflightState::Checking) {
        preflightState_ = PreflightState::Idle;
    }
    updatePreflightCard();
    updateActionStates();
}

void SplicePage::showSpliceResult(const QStringList &inputArchives,
                                  const QString &outputArchivePath,
                                  const seedarc::experimental::SpliceSummary &summary) {
    lastOutputArchivePath_ = outputArchivePath;
    const QFileInfo outFi(outputArchivePath);
    resultPathValue_->setText(outFi.fileName().isEmpty() ? outputArchivePath : outFi.fileName());
    resultPathValue_->setToolTip(plainToolTip(outputArchivePath));

    resultGenFramesValue_->setText(
        QStringLiteral("%1 代 / %2 帧").arg(summary.generations.size()).arg(summary.frames));
    resultCountsValue_->setText(
        QStringLiteral("%1 文件 / %2 空目录").arg(summary.files).arg(summary.empty_directories));
    resultSizeValue_->setText(
        QStringLiteral("%1（输入合计 %2）")
            .arg(formatBytes(summary.archive_bytes), formatBytes(summary.input_archive_bytes)));
    resultSizeValue_->setToolTip(
        plainToolTip(QStringLiteral("新归档：%1\n输入归档合计：%2")
                         .arg(formatBytesDetailed(summary.archive_bytes),
                              formatBytesDetailed(summary.input_archive_bytes))));

    const int genCount = static_cast<int>(summary.generations.size());
    resultSourcesTable_->setRowCount(genCount);
    for (int i = 0; i < genCount; ++i) {
        const auto &src = summary.generations[static_cast<std::size_t>(i)];

        auto *genItem = new QTableWidgetItem(QStringLiteral("#%1").arg(i));
        genItem->setFont(monoFont(8.5));
        genItem->setTextAlignment(Qt::AlignCenter);

        QString srcDisplay;
        QString srcTooltip;
        if (src.input < static_cast<std::size_t>(inputArchives.size())) {
            const QString &srcPath = inputArchives[static_cast<qsizetype>(src.input)];
            const QFileInfo srcFi(srcPath);
            const QString srcName = srcFi.fileName().isEmpty() ? srcPath : srcFi.fileName();
            srcDisplay = QStringLiteral("%1 · 原第 #%2 代").arg(srcName).arg(src.generation);
            srcTooltip = QStringLiteral("输出第 #%1 代\n来源输入 #%2：%3\n原归档代号：#%4")
                             .arg(i)
                             .arg(src.input + 1)
                             .arg(srcPath)
                             .arg(src.generation);
        } else {
            srcDisplay =
                QStringLiteral("输入 #%1 · 原第 #%2 代").arg(src.input + 1).arg(src.generation);
            srcTooltip = srcDisplay;
        }

        const QString escapedTip = plainToolTip(srcTooltip);
        auto *srcItem = new QTableWidgetItem(srcDisplay);
        srcItem->setFont(uiFont(8.5));
        srcItem->setToolTip(escapedTip);
        genItem->setToolTip(escapedTip);

        resultSourcesTable_->setItem(i, 0, genItem);
        resultSourcesTable_->setItem(i, 1, srcItem);
    }

    const int headerH = std::max(28, resultSourcesTable_->horizontalHeader()->sizeHint().height());
    const int visibleRows = std::clamp(genCount, 1, 6);
    resultSourcesTable_->setFixedHeight(headerH + visibleRows * 26 + 4);

    openOutputButton_->setEnabled(!running_ && !lastOutputArchivePath_.isEmpty());
    resultCard_->setVisible(true);

    // The output archive now exists on disk; invalidate the stale preflight result and re-check.
    invalidatePreflightAndMaybeSchedule();
}

QStringList SplicePage::inputArchivePaths() const {
    QStringList paths;
    paths.reserve(static_cast<qsizetype>(inputEntries_.size()));
    for (const SpliceInputEntry &entry : inputEntries_) {
        paths.push_back(entry.path);
    }
    return paths;
}

QString SplicePage::outputArchivePath() const {
    const QString trimmed = outputPathEdit_->text().trimmed();
    return trimmed.isEmpty() ? QString() : QDir::toNativeSeparators(trimmed);
}

RuntimeConfig SplicePage::currentRuntimeConfig() const {
    RuntimeConfig rt = defaultRuntime_;
    if (extractJobsCombo_->currentIndex() > 0) {
        rt.extractJobs =
            static_cast<std::size_t>(extractJobsCombo_->currentData(Qt::UserRole).toUInt());
    } else {
        rt.extractJobs = std::nullopt;
    }

    if (memBudgetCombo_->currentIndex() > 0) {
        rt.memoryBudgetBytes =
            static_cast<std::uint64_t>(memBudgetCombo_->currentData(Qt::UserRole).toULongLong());
    } else {
        rt.memoryBudgetBytes = std::nullopt;
    }
    return rt;
}

void SplicePage::addArchivePaths(const QStringList &paths) {
    if (running_ || paths.isEmpty()) {
        return;
    }
    QSet<QString> existingKeys;
    existingKeys.reserve(static_cast<qsizetype>(inputEntries_.size()) + paths.size());
    for (const SpliceInputEntry &entry : inputEntries_) {
        existingKeys.insert(normalizedInputKey(entry.path));
    }

    bool addedAny = false;
    for (const QString &raw : paths) {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty() || fsPathIsDirectory(trimmed)) {
            continue;
        }
        const QString normalized = QDir::toNativeSeparators(trimmed);
        const QString key = normalizedInputKey(normalized);
        if (!existingKeys.contains(key)) {
            existingKeys.insert(key);
            const QFileInfo fi(normalized);
            SpliceInputEntry entry;
            entry.path = normalized;
            entry.fileName = fi.fileName().isEmpty() ? normalized : fi.fileName();
            entry.fileSize = queryFileSize(normalized);
            inputEntries_.push_back(std::move(entry));
            addedAny = true;
        }
    }
    if (!addedAny) {
        return;
    }
    rebuildInputTable(static_cast<int>(inputEntries_.size()) - 1);
    maybeSuggestOutputPath();
    invalidatePreflightAndMaybeSchedule();
}

void SplicePage::rebuildInputTable(int selectRow) {
    const int count = static_cast<int>(inputEntries_.size());
    inputCountBadge_->setText(QStringLiteral("%1 个输入归档").arg(count));
    inputCountBadge_->setProperty("badge", count >= 2 ? QStringLiteral("accent")
                                                      : QStringLiteral("neutral"));
    repolish(inputCountBadge_);

    inputTable_->setRowCount(count);
    for (int i = 0; i < count; ++i) {
        const SpliceInputEntry &entry = inputEntries_[static_cast<std::size_t>(i)];
        const QString pathTip = plainToolTip(entry.path);

        auto *orderItem = new QTableWidgetItem(QStringLiteral("#%1").arg(i + 1));
        orderItem->setFont(monoFont(9.0));
        orderItem->setTextAlignment(Qt::AlignCenter);

        auto *nameItem = new QTableWidgetItem(entry.fileName);
        nameItem->setFont(uiFont(9.0));
        nameItem->setToolTip(pathTip);

        auto *sizeItem = new QTableWidgetItem(
            entry.fileSize.has_value() ? formatBytes(*entry.fileSize) : QStringLiteral("—"));
        sizeItem->setFont(monoFont(9.0));
        sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        if (entry.fileSize.has_value()) {
            sizeItem->setToolTip(plainToolTip(formatBytesDetailed(*entry.fileSize)));
        }

        auto *pathItem = new QTableWidgetItem(entry.path);
        pathItem->setFont(monoFont(8.5));
        pathItem->setToolTip(pathTip);

        inputTable_->setItem(i, kInputColOrder, orderItem);
        inputTable_->setItem(i, kInputColName, nameItem);
        inputTable_->setItem(i, kInputColSize, sizeItem);
        inputTable_->setItem(i, kInputColPath, pathItem);
    }

    listStack_->setCurrentIndex(count > 0 ? 1 : 0);
    // Empty: the drop well stands on the canvas alone (no card around it, no list header), the
    // same as the pack page's empty state; with inputs the list sits in its card.
    listHeaderRow_->setVisible(count > 0);
    addArchivesButton_->setVisible(count > 0); // the empty state has its own add button
    inputCountBadge_->setVisible(count > 0);
    if (listCard_->property("bare").toBool() != (count == 0)) {
        listCard_->setProperty("bare", count == 0);
        repolish(listCard_);
    }

    if (count > 0 && selectRow >= 0 && selectRow < count) {
        inputTable_->clearSelection();
        inputTable_->selectRow(selectRow);
        inputTable_->setCurrentCell(selectRow, kInputColName);
    }
}

void SplicePage::maybeSuggestOutputPath() {
    if (inputEntries_.empty()) {
        return;
    }
    const QString currentOutput = outputPathEdit_->text().trimmed();
    if (!currentOutput.isEmpty() && currentOutput != lastAutoSuggestedOutput_) {
        return;
    }
    const QString suggested =
        suggestDerivedArchivePath(inputEntries_.front().path, QStringLiteral(".spliced"));
    if (!suggested.isEmpty()) {
        lastAutoSuggestedOutput_ = suggested;
        updatingUi_ = true;
        outputPathEdit_->setText(suggested);
        updatingUi_ = false;
    }
}

void SplicePage::invalidatePreflightAndMaybeSchedule() {
    const bool wasChecking = (preflightState_ == PreflightState::Checking);
    preflightDebounceTimer_->stop();
    preflightState_ = PreflightState::Idle;
    preflightErrorMessage_.clear();
    lastCheck_ = {};
    checkedArchivePaths_.clear();
    checkedOutputArchive_.clear();

    const bool willSchedule =
        !running_ && inputEntries_.size() >= 2U && !outputArchivePath().isEmpty();
    if (willSchedule) {
        preflightDebounceTimer_->start();
    }

    updatePreflightCard();
    updateActionStates();
    emit jobStateChanged();

    if (!willSchedule && wasChecking) {
        emit cancelSpliceCheckRequested();
    }
}

void SplicePage::triggerPreflightCheck(bool allowSingleInput) {
    if (running_) {
        return;
    }
    const QString out = outputArchivePath();
    if (out.isEmpty() || inputEntries_.empty() ||
        (!allowSingleInput && inputEntries_.size() < 2U)) {
        return;
    }

    preflightState_ = PreflightState::Checking;
    preflightErrorMessage_.clear();
    lastCheck_ = {};
    checkedArchivePaths_.clear();
    checkedOutputArchive_.clear();

    updatePreflightCard();
    updateActionStates();

    SpliceCheckRequest request;
    request.archivePaths = inputArchivePaths();
    request.outputArchive = out;
    emit checkSpliceRequested(request);
}

void SplicePage::updatePreflightCard() {
    const bool showCard = !inputEntries_.empty() || preflightState_ != PreflightState::Idle;
    preflightCard_->setVisible(showCard);
    if (!showCard) {
        return;
    }

    if (preflightState_ == PreflightState::Checking) {
        preflightBadge_->setText(QStringLiteral("正在预检…"));
        preflightBadge_->setProperty("badge", QStringLiteral("accent"));
        repolish(preflightBadge_);
        preflightHintLabel_->setText(
            QStringLiteral("正在核对各输入归档的头部、代记录与索引（不解码帧内容）…"));
        preflightStack_->setCurrentIndex(0);
        return;
    }

    if (preflightState_ == PreflightState::Ready) {
        if (lastCheck_.ok()) {
            preflightBadge_->setText(QStringLiteral("预检通过"));
            preflightBadge_->setProperty("badge", QStringLiteral("ok"));
            repolish(preflightBadge_);

            statGenValue_->setText(QStringLiteral("%1 代").arg(lastCheck_.generations.size()));
            statFilesValue_->setText(QString::number(lastCheck_.files));
            statEmptyDirsValue_->setText(QString::number(lastCheck_.empty_directories));
            statFramesValue_->setText(QString::number(lastCheck_.frames));
            statSizeValue_->setText(
                QStringLiteral("≥ %1").arg(formatBytes(lastCheck_.bytes_before_trailer)));
            statSizeValue_->setToolTip(
                plainToolTip(QStringLiteral("≥ %1 + trailer/footer")
                                 .arg(formatBytesDetailed(lastCheck_.bytes_before_trailer))));
            preflightSizeDetailLabel_->setText(
                QStringLiteral("预计新包大小：≥ %1 + trailer/footer")
                    .arg(formatBytesDetailed(lastCheck_.bytes_before_trailer)));
            preflightStack_->setCurrentIndex(2);
            return;
        }

        preflightBadge_->setText(QStringLiteral("预检未通过"));
        preflightBadge_->setProperty("badge", QStringLiteral("err"));
        repolish(preflightBadge_);

        if (lastCheck_.path_conflicts > 0) {
            if (lastCheck_.path_conflicts > seedarc::experimental::max_listed_conflicts) {
                conflictCountLabel_->setText(
                    QStringLiteral("路径冲突总数：%1 处（下方列出前 %2 条）")
                        .arg(lastCheck_.path_conflicts)
                        .arg(seedarc::experimental::max_listed_conflicts));
            } else {
                conflictCountLabel_->setText(
                    QStringLiteral("路径冲突总数：%1 处").arg(lastCheck_.path_conflicts));
            }
            conflictBanner_->setVisible(true);
        } else {
            conflictCountLabel_->clear();
            conflictBanner_->setVisible(false);
        }

        QStringList issueLines;
        issueLines.reserve(static_cast<qsizetype>(lastCheck_.issues.size()));
        for (const seedarc::experimental::PlanIssue &issue : lastCheck_.issues) {
            issueLines.push_back(formatPlanIssueLine(issue, checkedArchivePaths_));
        }
        issuesTextEdit_->setPlainText(issueLines.join(QLatin1Char('\n')));
        preflightStack_->setCurrentIndex(1);
        return;
    }

    if (preflightState_ == PreflightState::Failed) {
        preflightBadge_->setText(QStringLiteral("预检失败"));
        preflightBadge_->setProperty("badge", QStringLiteral("err"));
        repolish(preflightBadge_);
        conflictCountLabel_->clear();
        conflictBanner_->setVisible(false);
        issuesTextEdit_->setPlainText(
            preflightErrorMessage_.isEmpty()
                ? QStringLiteral("预检执行失败，请点击左侧「重新预检」重试。")
                : preflightErrorMessage_);
        preflightStack_->setCurrentIndex(1);
        return;
    }

    if (preflightState_ == PreflightState::Cancelled) {
        preflightBadge_->setText(QStringLiteral("预检已取消"));
        preflightBadge_->setProperty("badge", QStringLiteral("warn"));
        repolish(preflightBadge_);
        preflightHintLabel_->setText(
            QStringLiteral("预检已取消。可点击左侧「重新预检」重新核对。"));
        preflightStack_->setCurrentIndex(0);
        return;
    }

    preflightBadge_->setText(QStringLiteral("待预检"));
    preflightBadge_->setProperty("badge", QStringLiteral("neutral"));
    repolish(preflightBadge_);

    if (inputEntries_.size() < 2U) {
        preflightHintLabel_->setText(
            QStringLiteral("拼包至少需要 2 个输入归档（当前 %1 个），添加后将自动预检；"
                           "也可以点击「重新预检」立即检查。")
                .arg(inputEntries_.size()));
    } else if (outputArchivePath().isEmpty()) {
        preflightHintLabel_->setText(
            QStringLiteral("请在左侧指定新的输出 .sarc 归档路径，指定后将自动预检。"));
    } else if (preflightDebounceTimer_->isActive()) {
        preflightHintLabel_->setText(QStringLiteral("输入顺序或输出路径已更新，正在等待自动预检…"));
    } else {
        preflightHintLabel_->setText(
            QStringLiteral("请点击左侧「重新预检」核对当前输入列表与输出路径。"));
    }
    preflightStack_->setCurrentIndex(0);
}

void SplicePage::updateRuntimeToggleVisual() {
    runtimeFoldButton_->setIcon(
        makeRotatedChevronIcon(runtimeChevronProgress_, tokens_.iconMuted, 12));

    const RuntimeConfig rt = currentRuntimeConfig();
    const QString jobsText =
        rt.extractJobs.has_value() ? QString::number(*rt.extractJobs) : QStringLiteral("auto");
    const QString memText = rt.memoryBudgetBytes.has_value()
                                ? formatCompactByteLimit(*rt.memoryBudgetBytes)
                                : QStringLiteral("按档位默认");
    runtimeCollapsedHint_->setText(QStringLiteral("解码线程 %1 · 内存 %2").arg(jobsText, memText));
}

void SplicePage::updateActionStates() {
    const int count = static_cast<int>(inputEntries_.size());
    const int singleRow = singleSelectedInputRow();
    const bool hasAnySelection = !inputTable_->selectionModel()->selectedRows().isEmpty();
    const bool checking = (preflightState_ == PreflightState::Checking);

    const bool hasItems = count > 0;
    moveUpButton_->setVisible(hasItems);
    moveDownButton_->setVisible(hasItems);
    removeSelectedButton_->setVisible(hasItems);
    clearListButton_->setVisible(hasItems);

    moveUpButton_->setEnabled(!running_ && singleRow > 0);
    moveDownButton_->setEnabled(!running_ && singleRow >= 0 && singleRow + 1 < count);
    removeSelectedButton_->setEnabled(!running_ && hasAnySelection);
    clearListButton_->setEnabled(!running_ && hasItems);

    const QString outPath = outputArchivePath();
    recheckButton_->setEnabled(!running_ && !checking && !outPath.isEmpty() && count >= 1);

    const bool matchesCurrent =
        (preflightState_ == PreflightState::Ready) &&
        matchesCurrentSelection(checkedArchivePaths_, checkedOutputArchive_);
    startSpliceButton_->setEnabled(!running_ && !checking && matchesCurrent && lastCheck_.ok());
}

int SplicePage::singleSelectedInputRow() const {
    const QModelIndexList selectedRows = inputTable_->selectionModel()->selectedRows();
    if (selectedRows.size() != 1) {
        return -1;
    }
    return selectedRows.front().row();
}

bool SplicePage::matchesCurrentSelection(const QStringList &archivePaths,
                                         const QString &outputArchive) const {
    if (archivePaths.size() != static_cast<qsizetype>(inputEntries_.size())) {
        return false;
    }
    if (!normalizedArchivePathsEqual(outputArchive, outputArchivePath())) {
        return false;
    }
    for (std::size_t i = 0; i < inputEntries_.size(); ++i) {
        if (!normalizedArchivePathsEqual(archivePaths[static_cast<qsizetype>(i)],
                                         inputEntries_[i].path)) {
            return false;
        }
    }
    return true;
}

void SplicePage::setDragActive(bool active) {
    if (dragActive_ == active) {
        return;
    }
    dragActive_ = active;
    if (dropFrame_ != nullptr) {
        dropFrame_->setProperty("dragActive", active);
        repolish(dropFrame_);
    }
    if (inputTable_ != nullptr) {
        inputTable_->setProperty("dragActive", active);
        repolish(inputTable_);
    }
    if (emptyDropTitle_ != nullptr) {
        emptyDropTitle_->setText(active ? QStringLiteral("松开以添加 .sarc 归档到拼包列表")
                                        : QStringLiteral("拖放 2 个及以上 .sarc 归档到此处"));
    }
}

void SplicePage::dragEnterEvent(QDragEnterEvent *event) {
    if (event == nullptr) {
        return;
    }
    if (!running_ && hasAnyDroppedSarc(event->mimeData())) {
        setDragActive(true);
        event->acceptProposedAction();
        return;
    }
    setDragActive(false);
    event->ignore();
}

void SplicePage::dragLeaveEvent(QDragLeaveEvent *event) {
    setDragActive(false);
    QWidget::dragLeaveEvent(event);
}

void SplicePage::dropEvent(QDropEvent *event) {
    setDragActive(false);
    if (running_ || event == nullptr) {
        return;
    }
    const QStringList dropped = extractDroppedSarcs(event->mimeData());
    if (!dropped.isEmpty()) {
        addArchivePaths(dropped);
        event->acceptProposedAction();
    }
}

bool SplicePage::eventFilter(QObject *watched, QEvent *event) {
    if (watched == inputTable_ && event != nullptr && event->type() == QEvent::KeyPress) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (!running_ &&
            (keyEvent->key() == Qt::Key_Delete || keyEvent->key() == Qt::Key_Backspace)) {
            onRemoveSelectedClicked();
            return true;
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

void SplicePage::onBrowseOutputClicked() {
    QString startPath = outputPathEdit_->text().trimmed();
    if (startPath.isEmpty()) {
        if (!inputEntries_.empty()) {
            const QString &firstPath = inputEntries_.front().path;
            const QString suggested =
                suggestDerivedArchivePath(firstPath, QStringLiteral(".spliced"));
            if (!suggested.isEmpty()) {
                startPath = suggested;
            } else {
                const QFileInfo fi(firstPath);
                startPath = QDir::toNativeSeparators(fromFsPath(
                    toFsPath(fi.absolutePath()) /
                    toFsPath(
                        QStringLiteral("%1.spliced.sarc").arg(archiveStemFromPath(firstPath)))));
            }
        } else {
            startPath = QDir::toNativeSeparators(
                fromFsPath(toFsPath(QDir::homePath()) / toFsPath(QStringLiteral("spliced.sarc"))));
        }
    }

    const QString selected = QFileDialog::getSaveFileName(
        this, QStringLiteral("选择拼包输出归档路径（新文件）"), startPath,
        QStringLiteral("SeedArc 归档 (*.sarc)"), nullptr, QFileDialog::DontConfirmOverwrite);
    if (selected.isEmpty()) {
        return;
    }
    const QString normalized = QDir::toNativeSeparators(ensureSarcExtension(selected));
    outputPathEdit_->setText(normalized);
}

void SplicePage::onAddArchivesClicked() {
    if (running_) {
        return;
    }
    const QString startDir = inputEntries_.empty()
                                 ? QDir::homePath()
                                 : QFileInfo(inputEntries_.back().path).absolutePath();
    const QStringList selected = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择要拼接的 .sarc 归档（可多选）"), startDir,
        QStringLiteral("SeedArc 归档 (*.sarc);;所有文件 (*)"));
    if (!selected.isEmpty()) {
        addArchivePaths(selected);
    }
}

void SplicePage::onMoveUpClicked() {
    if (running_) {
        return;
    }
    const int row = singleSelectedInputRow();
    if (row <= 0 || static_cast<std::size_t>(row) >= inputEntries_.size()) {
        return;
    }
    std::swap(inputEntries_[static_cast<std::size_t>(row)],
              inputEntries_[static_cast<std::size_t>(row - 1)]);
    rebuildInputTable(row - 1);
    maybeSuggestOutputPath();
    invalidatePreflightAndMaybeSchedule();
}

void SplicePage::onMoveDownClicked() {
    if (running_) {
        return;
    }
    const int row = singleSelectedInputRow();
    if (row < 0 || static_cast<std::size_t>(row) + 1U >= inputEntries_.size()) {
        return;
    }
    std::swap(inputEntries_[static_cast<std::size_t>(row)],
              inputEntries_[static_cast<std::size_t>(row + 1)]);
    rebuildInputTable(row + 1);
    maybeSuggestOutputPath();
    invalidatePreflightAndMaybeSchedule();
}

void SplicePage::onRemoveSelectedClicked() {
    if (running_) {
        return;
    }
    const QModelIndexList selectedRows = inputTable_->selectionModel()->selectedRows();
    if (selectedRows.isEmpty()) {
        return;
    }
    std::vector<int> rows;
    rows.reserve(static_cast<std::size_t>(selectedRows.size()));
    for (const QModelIndex &idx : selectedRows) {
        rows.push_back(idx.row());
    }
    std::ranges::sort(rows, std::greater<int>{});
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

    const int lowestRemoved = rows.back();
    for (const int r : rows) {
        if (r >= 0 && static_cast<std::size_t>(r) < inputEntries_.size()) {
            inputEntries_.erase(inputEntries_.begin() + static_cast<std::ptrdiff_t>(r));
        }
    }

    const int nextSelect =
        inputEntries_.empty() ? -1
                              : std::min(lowestRemoved, static_cast<int>(inputEntries_.size()) - 1);
    rebuildInputTable(nextSelect);
    invalidatePreflightAndMaybeSchedule();
}

void SplicePage::onClearListClicked() {
    if (running_ || inputEntries_.empty()) {
        return;
    }
    inputEntries_.clear();
    rebuildInputTable(-1);
    invalidatePreflightAndMaybeSchedule();
}

void SplicePage::onRecheckClicked() {
    if (running_ || preflightState_ == PreflightState::Checking) {
        return;
    }
    preflightDebounceTimer_->stop();
    triggerPreflightCheck(true);
}

void SplicePage::onStartSpliceClicked() {
    if (running_ || preflightState_ != PreflightState::Ready || !lastCheck_.ok()) {
        return;
    }
    if (!matchesCurrentSelection(checkedArchivePaths_, checkedOutputArchive_)) {
        updateActionStates();
        return;
    }

    SpliceRequest request;
    request.archivePaths = inputArchivePaths();
    request.outputArchive = outputArchivePath();
    request.runtime = currentRuntimeConfig();
    emit spliceRequested(request);
}

} // namespace seedarc::gui
