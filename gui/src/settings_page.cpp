// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings_page.hpp"

#include "compression_strategy_widget.hpp"
#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QBoxLayout>
#include <QButtonGroup>
#include <QComboBox>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRectF>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSize>
#include <QStringList>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace seedarc::gui {

namespace {

constexpr int kCtrlPaneWidth = 300;
constexpr int kCanvasBarMinHeight = 42;
constexpr int kTwoColumnThresholdPx = 680;

QIcon makeSwatchIcon(const QColor &color) {
    constexpr int kLogical = 12;
    constexpr qreal kDpr = 2.0;
    QPixmap pm(static_cast<int>(kLogical * kDpr), static_cast<int>(kLogical * kDpr));
    pm.setDevicePixelRatio(kDpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QColor(255, 255, 255, 55));
    p.setBrush(color);
    p.drawRoundedRect(QRectF(1.0, 1.0, 10.0, 10.0), 3.0, 3.0);
    p.end();
    return QIcon(pm);
}

QString paletteDisplayName(const QString &key) {
    const PaletteId id = paletteFromKey(key);
    for (const PaletteMeta &meta : allPalettes()) {
        if (meta.id == id) {
            return meta.displayName;
        }
    }
    return key;
}

} // namespace

SettingsPage::SettingsPage(QWidget *parent)
    : QWidget(parent), tokens_(themeTokens(PaletteId::Cobalt, true)),
      currentSettings_(SettingsStore::factoryDefaults()) {
    setupUi();
    populateRuntimeCombos();
    applySettingsToWidgets(currentSettings_);
    updateSummaryCard();
}

void SettingsPage::setupUi() {
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(createLeftControlPane(), 0);
    root->addWidget(createRightCanvasPane(), 1);
}

QWidget *SettingsPage::createLeftControlPane() {
    auto *pane = new QWidget(this);
    pane->setObjectName(QStringLiteral("CtrlPane"));
    pane->setAttribute(Qt::WA_StyledBackground, true);
    pane->setFixedWidth(kCtrlPaneWidth);

    auto *paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);

    // Fixed top
    auto *ctrlTop = new QWidget(pane);
    ctrlTop->setObjectName(QStringLiteral("CtrlTop"));
    ctrlTop->setAttribute(Qt::WA_StyledBackground, true);

    auto *topLayout = new QVBoxLayout(ctrlTop);
    topLayout->setContentsMargins(13, 12, 13, 10);
    topLayout->setSpacing(9);

    auto *headingRow = new QHBoxLayout();
    headingRow->setContentsMargins(0, 0, 0, 0);
    auto *titleLabel = new QLabel(QStringLiteral("全局默认设置"), ctrlTop);
    titleLabel->setProperty("role", QStringLiteral("title"));

    auto *persistBadge = new QLabel(QStringLiteral("持久化"), ctrlTop);
    persistBadge->setProperty("badge", QStringLiteral("neutral"));

    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);
    headingRow->addWidget(persistBadge);
    topLayout->addLayout(headingRow);

    auto *headingSep = new QFrame(ctrlTop);
    headingSep->setFrameShape(QFrame::HLine);
    headingSep->setObjectName(QStringLiteral("RailSeparator"));
    topLayout->addWidget(headingSep);

    backToPackButton_ = new QPushButton(QStringLiteral("← 返回「压缩打包」"), ctrlTop);
    topLayout->addWidget(backToPackButton_);
    paneLayout->addWidget(ctrlTop, 0);

    // Scrollable explanation + live summary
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

    // Card 1: Principle explanation
    auto *principleCard = new QFrame(scrollContent);
    principleCard->setProperty("card", true);
    auto *principleLayout = new QVBoxLayout(principleCard);
    principleLayout->setContentsMargins(11, 9, 11, 10);
    principleLayout->setSpacing(6);

    auto *principleTitle = new QLabel(QStringLiteral("全局默认与覆盖原则"), principleCard);
    principleTitle->setProperty("role", QStringLiteral("cardTitle"));
    principleLayout->addWidget(principleTitle);

    auto *principleBody = new QLabel(
        QStringLiteral("1. 决定种子 vs 不影响种子：左侧「默认压缩方式」决定归档 Seed "
                       "与精确字节输出；右侧「运行方式与限额」仅影响并发速度、内存与安全上限。\n\n"
                       "2. 全局默认 vs 单次覆盖：此处修改会立即持久化保存；打包页内尚未手动覆盖"
                       "的项目会自动同步，已覆盖的本次参数保持独立，不污染全局默认。"),
        principleCard);
    principleBody->setProperty("role", QStringLiteral("secondary"));
    principleBody->setWordWrap(true);
    principleLayout->addWidget(principleBody);
    scrollLayout->addWidget(principleCard);

    // Card 2: Current default summary
    auto *summaryCard = new QFrame(scrollContent);
    summaryCard->setProperty("card", true);
    auto *summaryLayout = new QVBoxLayout(summaryCard);
    summaryLayout->setContentsMargins(11, 9, 11, 10);
    summaryLayout->setSpacing(6);

    auto *summaryTitle = new QLabel(QStringLiteral("当前默认摘要"), summaryCard);
    summaryTitle->setProperty("role", QStringLiteral("cardTitle"));
    summaryLayout->addWidget(summaryTitle);

    summaryTierValue_ = makeKvValue(summaryCard);
    summaryExactTimesValue_ = makeKvValue(summaryCard);
    summaryThreadsValue_ = makeKvValue(summaryCard, true);
    summaryMemBudgetValue_ = makeKvValue(summaryCard, true);
    summaryAppearanceValue_ = makeKvValue(summaryCard);

    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("默认档位 / 策略"), summaryTierValue_, summaryCard));
    summaryLayout->addLayout(makeKvRow(QStringLiteral("纳秒时间 (--exact-times)"),
                                       summaryExactTimesValue_, summaryCard));
    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("打包 / 解压线程"), summaryThreadsValue_, summaryCard));
    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("内存预算"), summaryMemBudgetValue_, summaryCard));
    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("外观配色"), summaryAppearanceValue_, summaryCard));
    scrollLayout->addWidget(summaryCard);

    scrollLayout->addStretch(1);
    scrollArea->setWidget(scrollContent);
    paneLayout->addWidget(scrollArea, 1);

    connect(backToPackButton_, &QPushButton::clicked, this, &SettingsPage::backToPackRequested);

    return pane;
}

QWidget *SettingsPage::createRightCanvasPane() {
    auto *canvas = new QWidget(this);
    rightCanvas_ = canvas;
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

    auto *barTitle = new QLabel(QStringLiteral("全局默认配置"), bar);
    QFont titleFont = barTitle->font();
    titleFont.setWeight(QFont::DemiBold);
    barTitle->setFont(titleFont);

    auto *partitionBadge = new QLabel(QStringLiteral("决定种子 vs 不影响种子"), bar);
    partitionBadge->setProperty("badge", QStringLiteral("neutral"));

    resetFactoryButton_ = new QPushButton(QStringLiteral("恢复出厂默认"), bar);
    resetFactoryButton_->setProperty("size", QStringLiteral("sm"));
    resetFactoryButton_->setAccessibleName(QStringLiteral("恢复全部全局默认设置为出厂值"));

    barLayout->addWidget(barTitle, 0, Qt::AlignVCenter);
    barLayout->addWidget(partitionBadge, 0, Qt::AlignVCenter);
    barLayout->addStretch(1);
    barLayout->addWidget(resetFactoryButton_);
    layout->addWidget(bar, 0);

    // Scrollable responsive 2-column / 1-column settings grid
    auto *scrollArea = new QScrollArea(canvas);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    configureStableVerticalScrollBar(scrollArea);

    auto *scrollContent = new QWidget(scrollArea);
    auto *outerLayout = new QVBoxLayout(scrollContent);
    outerLayout->setContentsMargins(18, 14, 8, 18);
    outerLayout->setSpacing(14);

    columnsLayout_ = new QBoxLayout(QBoxLayout::LeftToRight);
    columnsLayout_->setContentsMargins(0, 0, 0, 0);
    columnsLayout_->setSpacing(14);

    // Left setting card: Default compression strategy (affects Seed)
    leftSettingCard_ = new QFrame(scrollContent);
    auto *leftCard = leftSettingCard_;
    leftCard->setProperty("settingCard", true);
    auto *leftLayout = new QVBoxLayout(leftCard);
    leftLayout->setContentsMargins(15, 14, 15, 14);
    leftLayout->setSpacing(10);

    auto *leftHeader = new QHBoxLayout();
    leftHeader->setContentsMargins(0, 0, 0, 0);
    auto *leftTitle = new QLabel(QStringLiteral("默认压缩方式"), leftCard);
    leftTitle->setProperty("role", QStringLiteral("title"));
    auto *seedBadge = new QLabel(QStringLiteral("决定种子"), leftCard);
    seedBadge->setProperty("badge", QStringLiteral("accent"));
    leftHeader->addWidget(leftTitle);
    leftHeader->addStretch(1);
    leftHeader->addWidget(seedBadge);
    leftLayout->addLayout(leftHeader);

    auto *leftHelp =
        new QLabel(QStringLiteral("新压缩任务自动继承这套默认策略、约束与时间精度。"), leftCard);
    leftHelp->setProperty("role", QStringLiteral("muted"));
    leftHelp->setWordWrap(true);
    leftLayout->addWidget(leftHelp);

    strategyWidget_ = new CompressionStrategyWidget(false, leftCard);
    leftLayout->addWidget(strategyWidget_);

    // Right setting card: Default runtime & appearance (never affects Seed)
    rightSettingCard_ = new QFrame(scrollContent);
    auto *rightCard = rightSettingCard_;
    rightCard->setProperty("settingCard", true);
    auto *rightLayout = new QVBoxLayout(rightCard);
    rightLayout->setContentsMargins(15, 14, 15, 14);
    rightLayout->setSpacing(10);

    auto *rightHeader = new QHBoxLayout();
    rightHeader->setContentsMargins(0, 0, 0, 0);
    auto *rightTitle = new QLabel(QStringLiteral("默认运行方式与限额"), rightCard);
    rightTitle->setProperty("role", QStringLiteral("title"));
    auto *runtimeBadge = new QLabel(QStringLiteral("不影响种子"), rightCard);
    runtimeBadge->setProperty("badge", QStringLiteral("ok"));
    rightHeader->addWidget(rightTitle);
    rightHeader->addStretch(1);
    rightHeader->addWidget(runtimeBadge);
    rightLayout->addLayout(rightHeader);

    auto *rightHelp =
        new QLabel(QStringLiteral("仅影响速度、内存占用与安全上限；绝不改变归档字节。"), rightCard);
    rightHelp->setProperty("role", QStringLiteral("muted"));
    rightHelp->setWordWrap(true);
    rightLayout->addWidget(rightHelp);

    auto *threadsGrid = new QGridLayout();
    threadsGrid->setContentsMargins(0, 0, 0, 0);
    threadsGrid->setHorizontalSpacing(8);
    threadsGrid->setVerticalSpacing(4);
    threadsGrid->setColumnStretch(0, 1);
    threadsGrid->setColumnStretch(1, 1);

    packJobsCombo_ = makeComboBox(rightCard);
    packJobsCombo_->setAccessibleName(QStringLiteral("默认打包线程"));
    extractJobsCombo_ = makeComboBox(rightCard);
    extractJobsCombo_->setAccessibleName(QStringLiteral("默认解压校验线程"));

    threadsGrid->addWidget(
        makeFieldLabel(QStringLiteral("默认打包线程"), rightCard, packJobsCombo_), 0, 0);
    threadsGrid->addWidget(
        makeFieldLabel(QStringLiteral("默认解压/校验线程"), rightCard, extractJobsCombo_), 0, 1);
    threadsGrid->addWidget(packJobsCombo_, 1, 0);
    threadsGrid->addWidget(extractJobsCombo_, 1, 1);
    rightLayout->addLayout(threadsGrid);

    memBudgetCombo_ = makeComboBox(rightCard);
    memBudgetCombo_->setAccessibleName(QStringLiteral("默认内存预算"));
    rightLayout->addWidget(makeFieldLabel(QStringLiteral("默认内存预算 (--memory-budget)"),
                                          rightCard, memBudgetCombo_));
    rightLayout->addWidget(memBudgetCombo_);

    auto *limitsGrid = new QGridLayout();
    limitsGrid->setContentsMargins(0, 0, 0, 0);
    limitsGrid->setHorizontalSpacing(8);
    limitsGrid->setVerticalSpacing(4);
    limitsGrid->setColumnStretch(0, 1);
    limitsGrid->setColumnStretch(1, 1);

    maxFilesEdit_ = new QLineEdit(rightCard);
    maxFilesEdit_->setFont(monoFont());
    maxFilesEdit_->setPlaceholderText(QString::number(seedarc::experimental::default_max_files));
    maxFilesEdit_->setAccessibleName(QStringLiteral("默认最大文件数"));

    maxOutputEdit_ = new QLineEdit(rightCard);
    maxOutputEdit_->setFont(monoFont());
    maxOutputEdit_->setPlaceholderText(QStringLiteral("留空不设限（如 4 GiB）"));
    maxOutputEdit_->setAccessibleName(QStringLiteral("默认解压输出上限"));

    limitsGrid->addWidget(
        makeFieldLabel(QStringLiteral("默认最大文件数"), rightCard, maxFilesEdit_), 0, 0);
    limitsGrid->addWidget(
        makeFieldLabel(QStringLiteral("默认解压输出上限"), rightCard, maxOutputEdit_), 0, 1);
    limitsGrid->addWidget(maxFilesEdit_, 1, 0);
    limitsGrid->addWidget(maxOutputEdit_, 1, 1);
    rightLayout->addLayout(limitsGrid);

    runtimeValidationHint_ = new QLabel(rightCard);
    runtimeValidationHint_->setProperty("role", QStringLiteral("errorHint"));
    runtimeValidationHint_->setWordWrap(true);
    runtimeValidationHint_->setVisible(false);
    rightLayout->addWidget(runtimeValidationHint_);

    // Separator + Appearance & Palette section
    auto *sep = new QFrame(rightCard);
    sep->setFrameShape(QFrame::HLine);
    sep->setObjectName(QStringLiteral("RailSeparator"));
    rightLayout->addWidget(sep);

    auto *appearanceTitle = new QLabel(QStringLiteral("外观与配色"), rightCard);
    QFont subTitleFont = appearanceTitle->font();
    subTitleFont.setWeight(QFont::DemiBold);
    appearanceTitle->setFont(subTitleFont);
    rightLayout->addWidget(appearanceTitle);

    rightLayout->addWidget(makeFieldLabel(QStringLiteral("配色方案（5 套）"), rightCard));

    auto *paletteBox = new QFrame(rightCard);
    paletteBox->setProperty("segContainer", true);
    auto *paletteGrid = new QGridLayout(paletteBox);
    paletteGrid->setContentsMargins(3, 3, 3, 3);
    paletteGrid->setHorizontalSpacing(3);
    paletteGrid->setVerticalSpacing(3);
    paletteGrid->setColumnStretch(0, 1);
    paletteGrid->setColumnStretch(1, 1);

    paletteGroup_ = new QButtonGroup(this);
    paletteGroup_->setExclusive(true);

    const auto &palettes = allPalettes();
    paletteButtons_.clear();
    paletteButtons_.reserve(palettes.size());
    for (std::size_t i = 0; i < palettes.size(); ++i) {
        const PaletteMeta &meta = palettes[i];
        auto *btn = new QPushButton(meta.displayName, paletteBox);
        btn->setProperty("segButton", true);
        btn->setCheckable(true);
        btn->setIcon(makeSwatchIcon(meta.swatchColor));
        btn->setIconSize(QSize(12, 12));
        btn->setToolTip(meta.description);
        btn->setProperty("paletteKey", meta.key);

        paletteGroup_->addButton(btn, static_cast<int>(i));
        paletteButtons_.push_back(btn);

        const int row = static_cast<int>(i / 2);
        const int col = static_cast<int>(i % 2);
        if (i + 1 == palettes.size() && col == 0) {
            paletteGrid->addWidget(btn, row, 0, 1, 2);
        } else {
            paletteGrid->addWidget(btn, row, col);
        }
    }
    rightLayout->addWidget(paletteBox);

    rightLayout->addWidget(makeFieldLabel(QStringLiteral("界面深浅主题"), rightCard));

    auto *modeBox = new QFrame(rightCard);
    modeBox->setProperty("segContainer", true);
    auto *modeLayout = new QHBoxLayout(modeBox);
    modeLayout->setContentsMargins(3, 3, 3, 3);
    modeLayout->setSpacing(3);

    modeGroup_ = new QButtonGroup(this);
    modeGroup_->setExclusive(true);

    darkModeButton_ = new QPushButton(QStringLiteral("深色 (Dark)"), modeBox);
    darkModeButton_->setProperty("segButton", true);
    darkModeButton_->setCheckable(true);

    lightModeButton_ = new QPushButton(QStringLiteral("浅色 (Light)"), modeBox);
    lightModeButton_->setProperty("segButton", true);
    lightModeButton_->setCheckable(true);

    modeGroup_->addButton(darkModeButton_, 1);
    modeGroup_->addButton(lightModeButton_, 0);
    modeLayout->addWidget(darkModeButton_, 1);
    modeLayout->addWidget(lightModeButton_, 1);
    rightLayout->addWidget(modeBox);

    columnsLayout_->addWidget(leftSettingCard_, 11, Qt::AlignTop);
    columnsLayout_->addWidget(rightSettingCard_, 10, Qt::AlignTop);
    outerLayout->addLayout(columnsLayout_);
    outerLayout->addStretch(1);

    scrollArea->setWidget(scrollContent);
    layout->addWidget(scrollArea, 1);
    updateResponsiveColumns();

    // Wire signals
    connect(resetFactoryButton_, &QPushButton::clicked, this,
            &SettingsPage::resetToFactoryRequested);

    connect(strategyWidget_, &CompressionStrategyWidget::configChanged, this, [this]() {
        if (!updatingUi_) {
            onUserEdited(false);
        }
    });

    connect(packJobsCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_) {
            onUserEdited(false);
        }
    });
    connect(extractJobsCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_) {
            onUserEdited(false);
        }
    });
    connect(memBudgetCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_) {
            onUserEdited(false);
        }
    });
    connect(maxFilesEdit_, &QLineEdit::textChanged, this, [this](const QString &) {
        if (!updatingUi_) {
            onUserEdited(false);
        }
    });
    connect(maxOutputEdit_, &QLineEdit::textChanged, this, [this](const QString &) {
        if (!updatingUi_) {
            onUserEdited(false);
        }
    });

    connect(paletteGroup_, &QButtonGroup::idClicked, this, [this](int) {
        if (!updatingUi_) {
            onUserEdited(true);
        }
    });
    connect(modeGroup_, &QButtonGroup::idClicked, this, [this](int) {
        if (!updatingUi_) {
            onUserEdited(true);
        }
    });

    return canvas;
}

void SettingsPage::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    updateResponsiveColumns();
}

void SettingsPage::updateResponsiveColumns() {
    if (columnsLayout_ == nullptr || leftSettingCard_ == nullptr || rightSettingCard_ == nullptr) {
        return;
    }
    const int canvasWidth =
        rightCanvas_ != nullptr ? rightCanvas_->width() : (width() - kCtrlPaneWidth);
    const bool sideBySide = (canvasWidth >= kTwoColumnThresholdPx);
    const auto targetDir = sideBySide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
    if (columnsLayout_->direction() == targetDir) {
        return;
    }
    columnsLayout_->setDirection(targetDir);
    if (sideBySide) {
        columnsLayout_->setAlignment(leftSettingCard_, Qt::AlignTop);
        columnsLayout_->setAlignment(rightSettingCard_, Qt::AlignTop);
        columnsLayout_->setStretch(0, 11);
        columnsLayout_->setStretch(1, 10);
    } else {
        columnsLayout_->setAlignment(leftSettingCard_, Qt::Alignment{});
        columnsLayout_->setAlignment(rightSettingCard_, Qt::Alignment{});
        columnsLayout_->setStretch(0, 0);
        columnsLayout_->setStretch(1, 0);
    }
}

void SettingsPage::populateRuntimeCombos() {
    populateJobCombo(packJobsCombo_, QStringLiteral("auto (推荐)"));
    populateJobCombo(extractJobsCombo_, QStringLiteral("auto (≤8)"));
    populateMemBudgetCombo(memBudgetCombo_);
}

void SettingsPage::setSettings(const AppSettings &settings) {
    currentSettings_ = settings;
    displayedAppearance_ = settings.appearance;
    updatingUi_ = true;
    applySettingsToWidgets(settings);
    updatingUi_ = false;
    updateSummaryCard();
}

void SettingsPage::setAppearanceDisplay(const AppearanceConfig &displayed,
                                        const std::optional<AppearanceConfig> &persisted) {
    displayedAppearance_ = displayed;
    if (persisted.has_value()) {
        currentSettings_.appearance = *persisted;
    }
    updatingUi_ = true;
    applyAppearanceToWidgets(displayedAppearance_);
    updatingUi_ = false;
    updateSummaryCard();
}

void SettingsPage::applyAppearanceToWidgets(const AppearanceConfig &appearance) {
    const QString targetPaletteKey = paletteKey(paletteFromKey(appearance.paletteId));
    for (QPushButton *btn : paletteButtons_) {
        if (btn->property("paletteKey").toString() == targetPaletteKey) {
            btn->setChecked(true);
            break;
        }
    }

    if (appearance.darkMode) {
        darkModeButton_->setChecked(true);
    } else {
        lightModeButton_->setChecked(true);
    }
}

void SettingsPage::applySettingsToWidgets(const AppSettings &s) {
    strategyWidget_->setConfig(s.compression);

    selectJobCombo(packJobsCombo_, s.runtime.packJobs);
    std::optional<unsigned> extractU;
    if (s.runtime.extractJobs.has_value()) {
        extractU = static_cast<unsigned>(*s.runtime.extractJobs);
    }
    selectJobCombo(extractJobsCombo_, extractU);
    selectMemBudgetCombo(memBudgetCombo_, s.runtime.memoryBudgetBytes);

    maxFilesEdit_->setText(QString::number(s.runtime.maxFiles));
    maxFilesEdit_->setProperty("invalid", false);
    repolish(maxFilesEdit_);

    if (s.runtime.maxOutputBytes.has_value()) {
        maxOutputEdit_->setText(formatCompactByteLimit(*s.runtime.maxOutputBytes));
    } else {
        maxOutputEdit_->clear();
    }
    maxOutputEdit_->setProperty("invalid", false);
    repolish(maxOutputEdit_);
    runtimeValidationHint_->setVisible(false);

    applyAppearanceToWidgets(s.appearance);
}

AppSettings SettingsPage::settings() const { return currentSettings_; }

void SettingsPage::setControlsEnabled(bool enabled) {
    resetFactoryButton_->setEnabled(enabled);
    strategyWidget_->setControlsEnabled(enabled);
    packJobsCombo_->setEnabled(enabled);
    extractJobsCombo_->setEnabled(enabled);
    memBudgetCombo_->setEnabled(enabled);
    maxFilesEdit_->setEnabled(enabled);
    maxOutputEdit_->setEnabled(enabled);
    for (QPushButton *btn : paletteButtons_) {
        btn->setEnabled(enabled);
    }
    darkModeButton_->setEnabled(enabled);
    lightModeButton_->setEnabled(enabled);
}

void SettingsPage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    strategyWidget_->applyThemeColors(tokens_);
}

void SettingsPage::onUserEdited(bool fromAppearance) {
    AppSettings next = currentSettings_;

    if (fromAppearance) {
        if (auto *checkedPalette = paletteGroup_->checkedButton(); checkedPalette != nullptr) {
            displayedAppearance_.paletteId = checkedPalette->property("paletteKey").toString();
        }
        displayedAppearance_.darkMode = darkModeButton_->isChecked();
        next.appearance = displayedAppearance_;
    } else {
        if (strategyWidget_->isValid()) {
            next.compression = strategyWidget_->config();
        }

        if (packJobsCombo_->currentIndex() > 0) {
            next.runtime.packJobs = packJobsCombo_->currentData(Qt::UserRole).toUInt();
        } else {
            next.runtime.packJobs = std::nullopt;
        }

        if (extractJobsCombo_->currentIndex() > 0) {
            next.runtime.extractJobs =
                static_cast<std::size_t>(extractJobsCombo_->currentData(Qt::UserRole).toUInt());
        } else {
            next.runtime.extractJobs = std::nullopt;
        }

        if (memBudgetCombo_->currentIndex() > 0) {
            next.runtime.memoryBudgetBytes = static_cast<std::uint64_t>(
                memBudgetCombo_->currentData(Qt::UserRole).toULongLong());
        } else {
            next.runtime.memoryBudgetBytes = std::nullopt;
        }

        QStringList validationErrors;

        // Validate maxFiles
        const QString maxFilesRaw = maxFilesEdit_->text().trimmed();
        bool maxFilesOk = false;
        const qulonglong maxFilesVal = maxFilesRaw.toULongLong(&maxFilesOk);
        if (maxFilesOk && maxFilesVal >= 1ULL &&
            maxFilesVal <= seedarc::experimental::max_archive_files) {
            next.runtime.maxFiles = static_cast<std::uint64_t>(maxFilesVal);
            maxFilesEdit_->setProperty("invalid", false);
        } else {
            maxFilesEdit_->setProperty("invalid", true);
            validationErrors.push_back(QStringLiteral("最大文件数需为 1 至 %1 的整数（未保存）")
                                           .arg(seedarc::experimental::max_archive_files));
        }
        repolish(maxFilesEdit_);

        // Validate maxOutputBytes
        const QString maxOutRaw = maxOutputEdit_->text().trimmed();
        if (maxOutRaw.isEmpty()) {
            next.runtime.maxOutputBytes = std::nullopt;
            maxOutputEdit_->setProperty("invalid", false);
        } else if (const auto parsed = parseByteSize(maxOutRaw);
                   parsed.has_value() && *parsed > 0) {
            next.runtime.maxOutputBytes = *parsed;
            maxOutputEdit_->setProperty("invalid", false);
        } else {
            maxOutputEdit_->setProperty("invalid", true);
            validationErrors.push_back(
                QStringLiteral("解压输出上限格式无效（例如：512 MiB、4 GiB；未保存）"));
        }
        repolish(maxOutputEdit_);

        if (validationErrors.isEmpty()) {
            runtimeValidationHint_->setVisible(false);
        } else {
            runtimeValidationHint_->setText(validationErrors.join(QStringLiteral("；")));
            runtimeValidationHint_->setVisible(true);
        }
    }

    const bool changed = (next != currentSettings_);
    if (changed) {
        currentSettings_ = next;
    }
    updateSummaryCard();
    if (changed) {
        emit settingsChanged(currentSettings_);
    }
}

void SettingsPage::updateSummaryCard() {
    const CompressionResolution res = resolveCompressionConfig(currentSettings_.compression);
    if (!currentSettings_.compression.customRecipeOrSeed.trimmed().isEmpty()) {
        summaryTierValue_->setText(res.valid
                                       ? QStringLiteral("自定义 (%1)").arg(res.effectiveRecipe)
                                       : QStringLiteral("自定义（无效）"));
    } else {
        const QString tierName =
            tierDisplayName(currentSettings_.compression.tierName.toUtf8().toStdString());
        summaryTierValue_->setText(currentSettings_.compression.hasConstraints()
                                       ? QStringLiteral("%1 + 约束").arg(tierName)
                                       : tierName);
    }

    summaryExactTimesValue_->setText(currentSettings_.compression.exactTimes
                                         ? QStringLiteral("开启 (1 ns)")
                                         : QStringLiteral("关闭 (100 ns)"));

    const QString packJ = currentSettings_.runtime.packJobs.has_value()
                              ? QString::number(*currentSettings_.runtime.packJobs)
                              : QStringLiteral("auto");
    const QString extJ = currentSettings_.runtime.extractJobs.has_value()
                             ? QString::number(*currentSettings_.runtime.extractJobs)
                             : QStringLiteral("auto");
    summaryThreadsValue_->setText(QStringLiteral("%1 / %2").arg(packJ, extJ));

    summaryMemBudgetValue_->setText(
        currentSettings_.runtime.memoryBudgetBytes.has_value()
            ? formatCompactByteLimit(*currentSettings_.runtime.memoryBudgetBytes)
            : QStringLiteral("按档位默认"));

    summaryAppearanceValue_->setText(QStringLiteral("%1 · %2").arg(
        paletteDisplayName(displayedAppearance_.paletteId),
        displayedAppearance_.darkMode ? QStringLiteral("深色") : QStringLiteral("浅色")));
}

} // namespace seedarc::gui
