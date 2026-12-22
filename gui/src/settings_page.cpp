// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings_page.hpp"

#include "compression_strategy_widget.hpp"
#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPushButton>
#include <QRectF>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSize>
#include <QSizePolicy>
#include <QStringList>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace seedarc::gui {

namespace {

constexpr int kTwoColumnThresholdPx = 780;
constexpr int kTwoColumnMaxWidth = 980;
constexpr int kOneColumnMaxWidth = 640;
constexpr int kProseMaxWidth = 460;

QIcon makePalettePreviewIcon(const PaletteMeta &meta, bool darkMode) {
    constexpr int kLogicalW = 20;
    constexpr int kLogicalH = 16;
    constexpr qreal kDpr = 2.0;
    QPixmap pm(static_cast<int>(kLogicalW * kDpr), static_cast<int>(kLogicalH * kDpr));
    pm.setDevicePixelRatio(kDpr);
    pm.fill(Qt::transparent);

    const QColor bgColor = darkMode ? meta.previewBgDark : meta.previewBgLight;
    const QColor accentColor = darkMode ? meta.swatchColorDark : meta.swatchColorLight;
    const QColor borderColor = darkMode ? QColor(255, 255, 255, 50) : QColor(0, 0, 0, 42);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF tile(0.5, 0.5, kLogicalW - 1.0, kLogicalH - 1.0);
    p.setPen(Qt::NoPen);
    p.setBrush(bgColor);
    p.drawRoundedRect(tile, 3.5, 3.5);

    p.save();
    QPainterPath clip;
    clip.addRoundedRect(tile, 3.5, 3.5);
    p.setClipPath(clip);
    p.setBrush(accentColor);
    p.drawRect(QRectF(0.5, 0.5, 6.5, kLogicalH - 1.0));
    p.restore();

    p.setPen(QPen(borderColor, 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(tile, 3.5, 3.5);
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
    applyThemeColors(tokens_);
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
    pane->setFixedWidth(metrics::kCtrlPaneWidth);

    auto *paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);

    // Fixed top
    auto *ctrlTop = new QWidget(pane);
    ctrlTop->setObjectName(QStringLiteral("CtrlTop"));
    ctrlTop->setAttribute(Qt::WA_StyledBackground, true);

    auto *topLayout = new QVBoxLayout(ctrlTop);
    topLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace3, metrics::kSpace4,
                                  metrics::kSpace3);
    topLayout->setSpacing(metrics::kSpace3);

    auto *headingRow = new QHBoxLayout();
    headingRow->setContentsMargins(0, 0, 0, 0);
    auto *titleLabel = new QLabel(QStringLiteral("全局默认设置"), ctrlTop);
    titleLabel->setProperty("role", QStringLiteral("pageTitle"));

    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);
    topLayout->addLayout(headingRow);

    backToPackButton_ = new QPushButton(QStringLiteral("返回「压缩打包」"), ctrlTop);
    backToPackButton_->setProperty("variant", QStringLiteral("ghost"));
    backToPackButton_->setIconSize(QSize(14, 14));
    backToPackButton_->setCursor(Qt::PointingHandCursor);
    topLayout->addWidget(backToPackButton_, 0, Qt::AlignLeft);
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
    scrollLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace3, metrics::kSpace2,
                                     metrics::kSpace4);
    scrollLayout->setSpacing(metrics::kSpace3);

    // Card 1: Principle explanation (read-only, subordinate)
    auto *principleCard = new QFrame(scrollContent);
    principleCard->setProperty("card", true);
    principleCard->setProperty("subtle", true);
    auto *principleLayout = new QVBoxLayout(principleCard);
    principleLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                        metrics::kSpace3);
    principleLayout->setSpacing(metrics::kSpace2);

    auto *principleTitle = new QLabel(QStringLiteral("全局默认与覆盖原则"), principleCard);
    principleTitle->setProperty("role", QStringLiteral("cardTitle"));
    principleLayout->addWidget(principleTitle);

    auto *principleBody = new QLabel(principleCard);
    principleBody->setProperty("role", QStringLiteral("secondary"));
    principleBody->setWordWrap(true);
    principleBody->setMaximumWidth(kProseMaxWidth);
    setProseText(principleBody,
                 QStringLiteral("• 压缩方式决定 Seed 与归档字节；运行参数仅影响速度与限额。\n"
                                "• 修改自动保存，不覆盖打包页已单独修改的本次参数。"));
    principleLayout->addWidget(principleBody);
    scrollLayout->addWidget(principleCard);

    // Card 2: Current default summary (read-only, subordinate)
    auto *summaryCard = new QFrame(scrollContent);
    summaryCard->setProperty("card", true);
    summaryCard->setProperty("subtle", true);
    auto *summaryLayout = new QVBoxLayout(summaryCard);
    summaryLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                      metrics::kSpace3);
    summaryLayout->setSpacing(metrics::kSpace2);

    auto *summaryTitle = new QLabel(QStringLiteral("当前默认摘要"), summaryCard);
    summaryTitle->setProperty("role", QStringLiteral("cardTitle"));
    summaryLayout->addWidget(summaryTitle);

    summaryTierValue_ = makeKvValue(summaryCard);
    summaryExactTimesValue_ = makeKvValue(summaryCard);
    summaryExactTimesValue_->setToolTip(
        QStringLiteral("对应命令行 --exact-times；开启后保留 1 ns 精度时间戳。"));
    summaryThreadsValue_ = makeKvValue(summaryCard, false);
    summaryMemBudgetValue_ = makeKvValue(summaryCard, false);
    summaryMemBudgetValue_->setToolTip(QStringLiteral("对应命令行 --memory-budget。"));
    summaryAppearanceValue_ = makeKvValue(summaryCard);

    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("默认档位 / 策略"), summaryTierValue_, summaryCard));
    summaryLayout->addLayout(
        makeKvRow(QStringLiteral("纳秒时间"), summaryExactTimesValue_, summaryCard));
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
    canvas->setObjectName(QStringLiteral("CanvasPane"));
    canvas->setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(canvas);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Top bar: empty, kept for window dragging and the caption controls. The rarely used,
    // destructive "restore factory defaults" lives at the bottom of the page instead.
    auto *bar = new QWidget(canvas);
    bar->setObjectName(QStringLiteral("CanvasBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(metrics::kTopBarMinHeight);
    layout->addWidget(bar, 0);

    // Scrollable responsive 2-column / 1-column settings grid
    auto *scrollArea = new QScrollArea(canvas);
    scrollArea->setObjectName(QStringLiteral("CanvasScroll"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    configureStableVerticalScrollBar(scrollArea);

    auto *scrollContent = new QWidget(scrollArea);
    auto *outerLayout = new QVBoxLayout(scrollContent);
    outerLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace2,
                                    metrics::kSpace4);
    outerLayout->setSpacing(metrics::kSpace4);

    // One column of content whose width is managed responsively: the two setting cards, the
    // appearance card below them, and the restore-defaults row at the very bottom.
    pageContainer_ = new QWidget(scrollContent);
    pageContainer_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *pageLayout = new QVBoxLayout(pageContainer_);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(metrics::kSpace4);

    columnsContainer_ = new QWidget(pageContainer_);
    columnsContainer_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    columnsLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, columnsContainer_);
    columnsLayout_->setContentsMargins(0, 0, 0, 0);
    columnsLayout_->setSpacing(metrics::kSpace4);

    // Left setting card: Default compression strategy (affects Seed)
    leftSettingCard_ = new QFrame(columnsContainer_);
    auto *leftCard = leftSettingCard_;
    leftCard->setProperty("settingCard", true);
    auto *leftLayout = new QVBoxLayout(leftCard);
    leftLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                                   metrics::kSpace4);
    leftLayout->setSpacing(metrics::kSpace3);
    leftLayout->addLayout(makeCardHeading(
        QStringLiteral("默认压缩方式"), QStringLiteral("决定 Seed 与归档的每一个字节"), leftCard));

    strategyWidget_ = new CompressionStrategyWidget(false, leftCard);
    leftLayout->addWidget(strategyWidget_);

    // Right setting card: Default runtime & appearance (never affects Seed)
    rightSettingCard_ = new QFrame(columnsContainer_);
    auto *rightCard = rightSettingCard_;
    rightCard->setProperty("settingCard", true);
    auto *rightLayout = new QVBoxLayout(rightCard);
    rightLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                                    metrics::kSpace4);
    rightLayout->setSpacing(metrics::kSpace3);
    rightLayout->addLayout(makeCardHeading(QStringLiteral("默认运行方式与限额"),
                                           QStringLiteral("只影响速度与限额，不改变归档内容"),
                                           rightCard));

    auto *threadsGrid = new QGridLayout();
    threadsGrid->setContentsMargins(0, 0, 0, 0);
    threadsGrid->setHorizontalSpacing(metrics::kSpace2);
    threadsGrid->setVerticalSpacing(0);
    threadsGrid->setColumnStretch(0, 1);
    threadsGrid->setColumnStretch(1, 1);

    packJobsCombo_ = makeComboBox(rightCard);
    packJobsCombo_->setAccessibleName(QStringLiteral("默认打包线程"));
    extractJobsCombo_ = makeComboBox(rightCard);
    extractJobsCombo_->setAccessibleName(QStringLiteral("默认解压校验线程"));

    threadsGrid->addLayout(
        makeFieldGroup(QStringLiteral("默认打包线程"), packJobsCombo_, rightCard), 0, 0);
    threadsGrid->addLayout(
        makeFieldGroup(QStringLiteral("默认解压/校验线程"), extractJobsCombo_, rightCard), 0, 1);
    rightLayout->addLayout(threadsGrid);

    const QString memBudgetTip =
        QStringLiteral("对应命令行 --memory-budget；保持默认时按档位策略自动决定。");
    memBudgetCombo_ = makeComboBox(rightCard);
    memBudgetCombo_->setAccessibleName(QStringLiteral("默认内存预算"));
    memBudgetCombo_->setToolTip(memBudgetTip);
    rightLayout->addLayout(
        makeFieldGroup(QStringLiteral("默认内存预算"), memBudgetCombo_, rightCard, memBudgetTip));

    auto *limitsGrid = new QGridLayout();
    limitsGrid->setContentsMargins(0, 0, 0, 0);
    limitsGrid->setHorizontalSpacing(metrics::kSpace2);
    limitsGrid->setVerticalSpacing(0);
    limitsGrid->setColumnStretch(0, 1);
    limitsGrid->setColumnStretch(1, 1);

    maxFilesEdit_ = new QLineEdit(rightCard);
    maxFilesEdit_->setFont(monoFont());
    maxFilesEdit_->setPlaceholderText(QString::number(seedarc::experimental::default_max_files));
    maxFilesEdit_->setAccessibleName(QStringLiteral("默认最大文件数"));

    maxOutputEdit_ = new QLineEdit(rightCard);
    maxOutputEdit_->setFont(monoFont());
    maxOutputEdit_->setPlaceholderText(QStringLiteral("如 4 GiB"));
    maxOutputEdit_->setToolTip(QStringLiteral("留空表示不设限，支持单位如 512 MiB、4 GiB。"));
    maxOutputEdit_->setAccessibleName(QStringLiteral("默认解压输出上限"));
    configureLineEditClearIcon(maxOutputEdit_, tokens_);

    limitsGrid->addLayout(
        makeFieldGroup(QStringLiteral("默认最大文件数"), maxFilesEdit_, rightCard), 0, 0);
    limitsGrid->addLayout(
        makeFieldGroup(QStringLiteral("默认解压输出上限"), maxOutputEdit_, rightCard,
                       QStringLiteral("留空表示不设限，支持单位如 512 MiB、4 GiB。")),
        0, 1);
    rightLayout->addLayout(limitsGrid);

    recheckContentsCheck_ =
        makeCheckBox(QStringLiteral("解压落盘后重读校验 CRC32C（推荐开启）"), rightCard);
    recheckContentsCheck_->setToolTip(
        QStringLiteral("关闭后对应 CLI --no-recheck：写出前仍会校验全部解码字节的 "
                       "CRC32C，仅跳过写盘后的二次读回校验。"));
    rightLayout->addWidget(recheckContentsCheck_);

    runtimeValidationHint_ = new QLabel(rightCard);
    runtimeValidationHint_->setTextFormat(Qt::PlainText);
    runtimeValidationHint_->setProperty("role", QStringLiteral("errorHint"));
    runtimeValidationHint_->setWordWrap(true);
    runtimeValidationHint_->setVisible(false);
    rightLayout->addWidget(runtimeValidationHint_);

    // Appearance card (display only: never touches archives), full width below the two cards.
    appearanceCard_ = new QFrame(pageContainer_);
    appearanceCard_->setProperty("settingCard", true);
    auto *appearanceLayout = new QVBoxLayout(appearanceCard_);
    appearanceLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                                         metrics::kSpace4);
    appearanceLayout->setSpacing(metrics::kSpace3);
    appearanceLayout->addLayout(makeCardHeading(
        QStringLiteral("外观与显示"), QStringLiteral("只改变界面的样子"), appearanceCard_));
    auto *appearanceSection = appearanceLayout;

    auto *paletteFieldGroup = new QVBoxLayout();
    paletteFieldGroup->setContentsMargins(0, 0, 0, 0);
    paletteFieldGroup->setSpacing(metrics::kSpace1);
    paletteFieldGroup->addWidget(makeFieldLabel(QStringLiteral("配色方案"), appearanceCard_));

    // All palettes in one row, equal widths: no lone tile on a half-empty last row.
    auto *paletteGrid = new QHBoxLayout();
    paletteGrid->setContentsMargins(0, 0, 0, 0);
    paletteGrid->setSpacing(metrics::kSpace2);

    paletteGroup_ = new QButtonGroup(this);
    paletteGroup_->setExclusive(true);

    const auto &palettes = allPalettes();
    paletteButtons_.clear();
    paletteButtons_.reserve(palettes.size());
    for (std::size_t i = 0; i < palettes.size(); ++i) {
        const PaletteMeta &meta = palettes[i];
        auto *btn = new QPushButton(meta.displayName, appearanceCard_);
        btn->setProperty("paletteCard", true);
        btn->setCheckable(true);
        btn->setIcon(makePalettePreviewIcon(meta, tokens_.darkMode));
        btn->setIconSize(QSize(20, 16));
        btn->setToolTip(meta.description);
        btn->setProperty("paletteKey", meta.key);
        btn->setCursor(Qt::PointingHandCursor);

        paletteGroup_->addButton(btn, static_cast<int>(i));
        paletteButtons_.push_back(btn);

        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        btn->setMinimumWidth(0);
        paletteGrid->addWidget(btn, 1);
    }
    paletteFieldGroup->addLayout(paletteGrid);
    appearanceSection->addLayout(paletteFieldGroup);

    auto *modeBox = new QFrame(appearanceCard_);
    modeBox->setMaximumWidth(320);
    modeBox->setProperty("segContainer", true);
    auto *modeLayout = new QHBoxLayout(modeBox);
    modeLayout->setContentsMargins(3, 3, 3, 3);
    modeLayout->setSpacing(3);

    modeGroup_ = new QButtonGroup(this);
    modeGroup_->setExclusive(true);

    darkModeButton_ = new QPushButton(QStringLiteral("深色"), modeBox);
    darkModeButton_->setProperty("segButton", true);
    darkModeButton_->setCheckable(true);

    lightModeButton_ = new QPushButton(QStringLiteral("浅色"), modeBox);
    lightModeButton_->setProperty("segButton", true);
    lightModeButton_->setCheckable(true);

    modeGroup_->addButton(darkModeButton_, 1);
    modeGroup_->addButton(lightModeButton_, 0);
    modeLayout->addWidget(darkModeButton_, 1);
    modeLayout->addWidget(lightModeButton_, 1);
    auto *modeFieldGroup = new QVBoxLayout();
    modeFieldGroup->setContentsMargins(0, 0, 0, 0);
    modeFieldGroup->setSpacing(metrics::kSpace1);
    modeFieldGroup->addWidget(
        makeFieldLabel(QStringLiteral("界面深浅主题"), appearanceCard_, darkModeButton_));
    modeFieldGroup->addWidget(modeBox);
    appearanceSection->addLayout(modeFieldGroup);

    utcTimesCheck_ = makeCheckBox(QStringLiteral("以 UTC 显示包内文件的修改时间"), appearanceCard_);
    utcTimesCheck_->setToolTip(
        QStringLiteral("默认按本机时区显示；勾选后按 UTC 显示。只影响显示，不改变归档。"));
    appearanceSection->addWidget(utcTimesCheck_);

    // Explorer's right-click commands (SHELL-001).
    auto *shellCard = new QFrame(pageContainer_);
    shellCard->setProperty("settingCard", true);
    auto *shellLayout = new QVBoxLayout(shellCard);
    shellLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                                    metrics::kSpace4);
    shellLayout->setSpacing(metrics::kSpace3);
    shellLayout->addLayout(makeCardHeading(
        QStringLiteral("资源管理器右键"),
        QStringLiteral("「直接压缩」照此执行，「压缩…」以此为初始值；线程与限额沿用上面的设置"),
        shellCard));
    shellFormatCombo_ = makeComboBox(shellCard);
    shellFormatCombo_->setAccessibleName(QStringLiteral("右键直接压缩的格式"));
    shellFormatCombo_->addItem(QStringLiteral("SeedArc (.sarc)"), QStringLiteral("sarc"));
    shellFormatCombo_->addItem(QStringLiteral("zip"), QStringLiteral("zip"));
    shellFormatCombo_->addItem(QStringLiteral("7z"), QStringLiteral("7z"));
    shellFormatCombo_->setMaximumWidth(320);
    shellLayout->addLayout(
        makeFieldGroup(QStringLiteral("直接压缩写成"), shellFormatCombo_, shellCard,
                       QStringLiteral("zip 与 7z 只用默认档位；自定义配方或 Seed 只用于 .sarc。")));

    shellSeedEdit_ = new QLineEdit(shellCard);
    shellSeedEdit_->setFont(monoFont());
    shellSeedEdit_->setPlaceholderText(QStringLiteral("留空则沿用默认压缩方式"));
    shellSeedEdit_->setAccessibleName(QStringLiteral("右键直接压缩的种子"));
    shellSeedEdit_->setMaximumWidth(480);
    configureLineEditClearIcon(shellSeedEdit_, tokens_);
    shellLayout->addLayout(
        makeFieldGroup(QStringLiteral("直接压缩的种子 (Seed / 配方)"), shellSeedEdit_, shellCard));
    shellSeedHint_ = new QLabel(shellCard);
    shellSeedHint_->setTextFormat(Qt::PlainText);
    shellSeedHint_->setWordWrap(true);
    shellLayout->addWidget(shellSeedHint_);

    columnsLayout_->addWidget(leftSettingCard_, 1, Qt::AlignTop);
    columnsLayout_->addWidget(rightSettingCard_, 1, Qt::AlignTop);
    pageLayout->addWidget(columnsContainer_);
    pageLayout->addWidget(shellCard);
    pageLayout->addWidget(appearanceCard_);

    // Restore factory defaults: last thing on the page, quiet until hovered, and confirmed in a
    // dialog (MainWindow::onResetToFactoryRequested).
    auto *resetRow = new QHBoxLayout();
    resetRow->setContentsMargins(0, 0, 0, 0);
    resetRow->addStretch(1);
    resetFactoryButton_ = new QPushButton(QStringLiteral("恢复出厂默认…"), pageContainer_);
    resetFactoryButton_->setProperty("variant", QStringLiteral("danger"));
    resetFactoryButton_->setProperty("size", QStringLiteral("sm"));
    resetFactoryButton_->setAccessibleName(QStringLiteral("恢复全部全局默认设置为出厂值"));
    resetRow->addWidget(resetFactoryButton_);
    pageLayout->addLayout(resetRow);

    outerLayout->addWidget(pageContainer_);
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
    connect(recheckContentsCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (!updatingUi_) {
            onUserEdited(false);
        }
    });

    connect(shellFormatCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_) {
            onUserEdited(false);
        }
    });

    connect(shellSeedEdit_, &QLineEdit::textChanged, this, [this](const QString &) {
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
    connect(utcTimesCheck_, &QCheckBox::toggled, this, [this](bool) {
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
    if (pageContainer_ == nullptr || columnsLayout_ == nullptr || leftSettingCard_ == nullptr ||
        rightSettingCard_ == nullptr) {
        return;
    }
    const int canvasWidth = std::max(0, width() - metrics::kCtrlPaneWidth);
    const bool sideBySide = (canvasWidth >= kTwoColumnThresholdPx);
    if (twoColumnMode_.has_value() && *twoColumnMode_ == sideBySide) {
        return;
    }
    twoColumnMode_ = sideBySide;

    pageContainer_->setMaximumWidth(sideBySide ? kTwoColumnMaxWidth : kOneColumnMaxWidth);
    columnsLayout_->setDirection(sideBySide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    if (sideBySide) {
        columnsLayout_->setAlignment(leftSettingCard_, Qt::AlignTop);
        columnsLayout_->setAlignment(rightSettingCard_, Qt::AlignTop);
        columnsLayout_->setStretch(0, 1);
        columnsLayout_->setStretch(1, 1);
    } else {
        columnsLayout_->setAlignment(leftSettingCard_, Qt::Alignment{});
        columnsLayout_->setAlignment(rightSettingCard_, Qt::Alignment{});
        columnsLayout_->setStretch(0, 0);
        columnsLayout_->setStretch(1, 0);
    }
}

void SettingsPage::updatePaletteSwatchIcons() {
    const auto &palettes = allPalettes();
    const std::size_t count = std::min(palettes.size(), paletteButtons_.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (paletteButtons_[i] != nullptr) {
            paletteButtons_[i]->setIcon(makePalettePreviewIcon(palettes[i], tokens_.darkMode));
        }
    }
}

void SettingsPage::populateRuntimeCombos() {
    populateJobCombo(packJobsCombo_, QStringLiteral("auto（推荐）"));
    populateJobCombo(extractJobsCombo_, QStringLiteral("auto（≤8）"));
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
    utcTimesCheck_->setChecked(appearance.utcTimes);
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
    recheckContentsCheck_->setChecked(s.runtime.recheckContents);
    runtimeValidationHint_->setVisible(false);

    shellFormatCombo_->setCurrentIndex(
        std::max(0, shellFormatCombo_->findData(s.shell.archiveFormat)));
    shellSeedEdit_->setText(s.shell.recipeOrSeed);
    updateShellSeed();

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
    recheckContentsCheck_->setEnabled(enabled);
    for (QPushButton *btn : paletteButtons_) {
        btn->setEnabled(enabled);
    }
    darkModeButton_->setEnabled(enabled);
    lightModeButton_->setEnabled(enabled);
    utcTimesCheck_->setEnabled(enabled);
    shellFormatCombo_->setEnabled(enabled);
    shellSeedEdit_->setEnabled(enabled &&
                               currentSettings_.shell.archiveFormat == QStringLiteral("sarc"));
}

void SettingsPage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    strategyWidget_->applyThemeColors(tokens_);
    if (backToPackButton_ != nullptr) {
        backToPackButton_->setIcon(makeIcon(IconKind::ArrowLeft, tokens_.iconMuted, 14));
    }
    if (maxOutputEdit_ != nullptr) {
        configureLineEditClearIcon(maxOutputEdit_, tokens_);
    }
    updatePaletteSwatchIcons();
}

void SettingsPage::onUserEdited(bool fromAppearance) {
    AppSettings next = currentSettings_;

    if (fromAppearance) {
        AppearanceConfig chosen = displayedAppearance_;
        if (auto *checkedPalette = paletteGroup_->checkedButton(); checkedPalette != nullptr) {
            chosen.paletteId = checkedPalette->property("paletteKey").toString();
        }
        chosen.darkMode = darkModeButton_->isChecked();
        chosen.utcTimes = utcTimesCheck_->isChecked();
        const bool appearanceChanged = (chosen != displayedAppearance_);
        displayedAppearance_ = chosen;
        next.appearance = chosen;

        const bool changed = (next != currentSettings_);
        if (changed) {
            currentSettings_ = next;
        }
        updateSummaryCard();
        if (changed) {
            emit settingsChanged(currentSettings_);
        }
        if (appearanceChanged) {
            emit appearanceExplicitlySelected(chosen);
        }
        return;
    }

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
        next.runtime.memoryBudgetBytes =
            static_cast<std::uint64_t>(memBudgetCombo_->currentData(Qt::UserRole).toULongLong());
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
    } else if (const auto parsed = parseByteSize(maxOutRaw); parsed.has_value() && *parsed > 0) {
        next.runtime.maxOutputBytes = *parsed;
        maxOutputEdit_->setProperty("invalid", false);
    } else {
        maxOutputEdit_->setProperty("invalid", true);
        validationErrors.push_back(
            QStringLiteral("解压输出上限格式无效（例如：512 MiB、4 GiB；未保存）"));
    }
    repolish(maxOutputEdit_);
    next.runtime.recheckContents = recheckContentsCheck_->isChecked();
    next.shell.archiveFormat = shellFormatCombo_->currentData().toString();
    if (const QString seed = shellSeedEdit_->text().trimmed();
        seed.isEmpty() ||
        resolveCompressionConfig({.tierName = {}, .customRecipeOrSeed = seed}).valid) {
        next.shell.recipeOrSeed = seed;
    }
    updateShellSeed();

    if (validationErrors.isEmpty()) {
        runtimeValidationHint_->setVisible(false);
    } else {
        runtimeValidationHint_->setText(validationErrors.join(QStringLiteral("；")));
        runtimeValidationHint_->setVisible(true);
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

// What the Seed field means, or why it is not saved.
void SettingsPage::updateShellSeed() {
    const bool sarc = shellFormatCombo_->currentData().toString() == QStringLiteral("sarc");
    const QString seed = shellSeedEdit_->text().trimmed();
    QString text;
    bool problem = false;
    if (!sarc) {
        text = QStringLiteral("种子只用于 .sarc；zip 与 7z 使用默认档位。");
    } else if (seed.isEmpty()) {
        text = QStringLiteral("沿用默认压缩方式。");
    } else {
        const CompressionResolution res =
            resolveCompressionConfig({.tierName = {}, .customRecipeOrSeed = seed});
        problem = !res.valid;
        text = problem ? QStringLiteral("无效（未保存）：") + res.errorMessage
                       : QStringLiteral("规范 Seed ") +
                             (res.canonicalSeed ? formatSeedHex(*res.canonicalSeed)
                                                : QStringLiteral("—")) +
                             QStringLiteral(" · ") + res.effectiveRecipe;
    }
    shellSeedEdit_->setEnabled(sarc);
    shellSeedEdit_->setProperty("invalid", problem);
    repolish(shellSeedEdit_);
    shellSeedHint_->setProperty("role",
                                problem ? QStringLiteral("errorHint") : QStringLiteral("muted"));
    repolish(shellSeedHint_);
    shellSeedHint_->setText(text);
}

void SettingsPage::updateSummaryCard() {
    const CompressionResolution res = resolveCompressionConfig(currentSettings_.compression);
    if (!currentSettings_.compression.customRecipeOrSeed.trimmed().isEmpty()) {
        if (res.valid && res.canonicalSeed.has_value()) {
            summaryTierValue_->setText(
                QStringLiteral("自定义 (%1)").arg(formatSeedHex(*res.canonicalSeed)));
        } else {
            summaryTierValue_->setText(res.valid
                                           ? QStringLiteral("自定义 (%1)").arg(res.effectiveRecipe)
                                           : QStringLiteral("自定义（无效）"));
        }
    } else {
        const QString tierName =
            tierDisplayName(currentSettings_.compression.tierName.toUtf8().toStdString());
        summaryTierValue_->setText(currentSettings_.compression.hasConstraints()
                                       ? QStringLiteral("%1 + 约束").arg(tierName)
                                       : tierName);
    }

    summaryExactTimesValue_->setText(currentSettings_.compression.exactTimes
                                         ? QStringLiteral("开启（1 ns）")
                                         : QStringLiteral("关闭（100 ns）"));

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
