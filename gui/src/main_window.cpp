// SPDX-License-Identifier: GPL-3.0-or-later
#include "main_window.hpp"

#include "append_page.hpp"
#include "browse_page.hpp"
#include "consolidate_page.hpp"
#include "extract_target_dialog.hpp"
#include "motion.hpp"
#include "pack_page.hpp"
#include "remove_archive_dialog.hpp"
#include "settings_page.hpp"
#include "splice_page.hpp"
#include "split_archive_dialog.hpp"
#include "ui_helpers.hpp"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSlider>
#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollBar>
#include <QShowEvent>
#include <QSize>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#include <windowsx.h>
#endif

namespace seedarc::gui {

namespace {

constexpr int kDefaultWindowWidth = 1180;
constexpr int kDefaultWindowHeight = 760;
constexpr int kMinWindowWidth = 980;
constexpr int kMinWindowHeight = 640;

constexpr int kRailWidth = 60;
constexpr int kElapsedTimerIntervalMs = 250;

constexpr int kModuleBrowse = static_cast<int>(MainWindow::ModuleIndex::Browse);
constexpr int kModulePack = static_cast<int>(MainWindow::ModuleIndex::Pack);
constexpr int kModuleAppend = static_cast<int>(MainWindow::ModuleIndex::Append);
constexpr int kModuleConsolidate = static_cast<int>(MainWindow::ModuleIndex::Consolidate);
constexpr int kModuleSplice = static_cast<int>(MainWindow::ModuleIndex::Splice);
constexpr int kModuleSettings = static_cast<int>(MainWindow::ModuleIndex::Settings);

QString operationDisplayName(OperationKind kind) {
    switch (kind) {
    case OperationKind::Pack:
        return QStringLiteral("压缩打包");
    case OperationKind::Extract:
        return QStringLiteral("解压归档");
    case OperationKind::Verify:
        return QStringLiteral("校验归档");
    case OperationKind::Inspect:
        return QStringLiteral("读取归档列表");
    case OperationKind::Describe:
        return QStringLiteral("读取归档信息");
    case OperationKind::Append:
        return QStringLiteral("追加到归档");
    case OperationKind::Consolidate:
        return QStringLiteral("整理归档");
    case OperationKind::CheckSplice:
        return QStringLiteral("预检拼包");
    case OperationKind::Splice:
        return QStringLiteral("拼包合并");
    case OperationKind::CheckSplit:
        return QStringLiteral("预检拆包");
    case OperationKind::Split:
        return QStringLiteral("拆包另存");
    case OperationKind::CheckRemove:
        return QStringLiteral("预检删除");
    case OperationKind::Remove:
        return QStringLiteral("删除归档内容");
    case OperationKind::None:
        break;
    }
    return QStringLiteral("当前操作");
}

QToolButton *makeRailButton(const QString &label, bool checkable, QWidget *parent) {
    auto *btn = new QToolButton(parent);
    btn->setProperty("railButton", true);
    btn->setText(label);
    btn->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    btn->setIconSize(QSize(18, 18));
    btn->setCheckable(checkable);
    btn->setAutoRaise(false);
    btn->setCursor(Qt::PointingHandCursor);
    return btn;
}

class CaptionCloseHoverFilter final : public QObject {
  public:
    explicit CaptionCloseHoverFilter(QPushButton *button) : QObject(button), button_(button) {}

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == button_ && event != nullptr) {
            if (event->type() == QEvent::Enter || event->type() == QEvent::HoverEnter) {
                button_->setIcon(makeIcon(IconKind::Close, QColor(QStringLiteral("#ffffff")), 11));
            } else if (event->type() == QEvent::Leave || event->type() == QEvent::HoverLeave) {
                button_->setIcon(makeIcon(IconKind::Close, activeThemeTokens().textSecondary, 11));
            }
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    QPushButton *button_ = nullptr;
};

bool isInteractiveCaptionChild(QWidget *widget, const QWidget *root) {
    for (QWidget *cur = widget; cur != nullptr && cur != root; cur = cur->parentWidget()) {
        if (qobject_cast<QAbstractButton *>(cur) != nullptr ||
            qobject_cast<QLineEdit *>(cur) != nullptr ||
            qobject_cast<QComboBox *>(cur) != nullptr ||
            qobject_cast<QAbstractSlider *>(cur) != nullptr ||
            qobject_cast<QScrollBar *>(cur) != nullptr ||
            qobject_cast<QAbstractItemView *>(cur) != nullptr) {
            return true;
        }
    }
    return false;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), runner_(new OperationRunner(this)),
      preflightRunner_(new OperationRunner(this)), elapsedTimer_(new QTimer(this)) {
    settings_ = settingsStore_.load();
    activePalette_ = paletteFromKey(settings_.appearance.paletteId);
    activeDarkMode_ = settings_.appearance.darkMode;

    elapsedTimer_->setInterval(kElapsedTimerIntervalMs);

    setupUi();
    connectSignals();

    settingsPage_->setSettings(settings_);
    packPage_->initializeDefaults(settings_);
    appendPage_->initializeDefaults(settings_);
    consolidatePage_->initializeDefaults(settings_);
    splicePage_->initializeDefaults(settings_);
    browsePage_->setRuntimeSummary(settings_.runtime);
    browsePage_->setUtcTimes(settings_.appearance.utcTimes);
    browsePage_->setRecentArchives(settingsStore_.loadRecentArchives());

    selectModule(ModuleIndex::Pack);
    applyCurrentTheme();
    updateFooterIdleSummary();
}

void MainWindow::setupUi() {
    resize(kDefaultWindowWidth, kDefaultWindowHeight);
    setMinimumSize(kMinWindowWidth, kMinWindowHeight);

    auto *central = new QWidget(this);
    auto *rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto *bodyLayout = new QHBoxLayout();
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    bodyLayout->addWidget(createModuleRail(), 0);

    pageStack_ = new QStackedWidget(central);
    pageStack_->setFocusPolicy(Qt::ClickFocus);
    browsePage_ = new BrowsePage(pageStack_);
    packPage_ = new PackPage(pageStack_);
    appendPage_ = new AppendPage(pageStack_);
    consolidatePage_ = new ConsolidatePage(pageStack_);
    splicePage_ = new SplicePage(pageStack_);
    settingsPage_ = new SettingsPage(pageStack_);

    pageStack_->addWidget(browsePage_);      // 0
    pageStack_->addWidget(packPage_);        // 1
    pageStack_->addWidget(appendPage_);      // 2
    pageStack_->addWidget(consolidatePage_); // 3
    pageStack_->addWidget(splicePage_);      // 4
    pageStack_->addWidget(settingsPage_);    // 5
    bodyLayout->addWidget(pageStack_, 1);

    rootLayout->addLayout(bodyLayout, 1);

    footerBar_ = new FooterBar(central);
    rootLayout->addWidget(footerBar_, 0);

    createWindowCaptionControls(central);

    setCentralWidget(central);
}

void MainWindow::createWindowCaptionControls(QWidget *parent) {
#ifdef _WIN32
    captionControls_ = new QWidget(parent);
    captionControls_->setFixedSize(metrics::kCaptionControlsWidth, metrics::kTopBarMinHeight - 1);

    auto *capLayout = new QHBoxLayout(captionControls_);
    capLayout->setContentsMargins(0, 0, 0, 0);
    capLayout->setSpacing(0);

    auto *capSep = new QFrame(captionControls_);
    capSep->setFrameShape(QFrame::VLine);
    capSep->setObjectName(QStringLiteral("NavSeparator"));
    capSep->setFixedSize(1, 16);

    auto makeCapBtn = [this](const QString &tip, const QString &accName, bool isClose) {
        auto *btn = new QPushButton(captionControls_);
        btn->setProperty("captionButton", true);
        if (isClose) {
            btn->setProperty("captionClose", true);
        }
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setIconSize(QSize(11, 11));
        btn->setToolTip(tip);
        btn->setAccessibleName(accName);
        return btn;
    };

    captionMinBtn_ = makeCapBtn(QStringLiteral("最小化"), QStringLiteral("最小化窗口"), false);
    captionMaxBtn_ =
        makeCapBtn(QStringLiteral("最大化"), QStringLiteral("最大化或还原窗口"), false);
    captionCloseBtn_ = makeCapBtn(QStringLiteral("关闭"), QStringLiteral("关闭窗口"), true);
    captionCloseBtn_->installEventFilter(new CaptionCloseHoverFilter(captionCloseBtn_));

    capLayout->addSpacing(metrics::kSpace1);
    capLayout->addWidget(capSep, 0, Qt::AlignVCenter);
    capLayout->addSpacing(1);
    capLayout->addWidget(captionMinBtn_);
    capLayout->addWidget(captionMaxBtn_);
    capLayout->addWidget(captionCloseBtn_);

    connect(captionMinBtn_, &QPushButton::clicked, this, &QWidget::showMinimized);
    connect(captionMaxBtn_, &QPushButton::clicked, this, [this]() {
        if (isMaximized()) {
            showNormal();
        } else {
            showMaximized();
        }
    });
    connect(captionCloseBtn_, &QPushButton::clicked, this, &QWidget::close);
#else
    Q_UNUSED(parent);
#endif
}

void MainWindow::positionWindowCaptionControls() {
    if (captionControls_ == nullptr || centralWidget() == nullptr) {
        return;
    }
    const int x = std::max(0, centralWidget()->width() - captionControls_->width());
    captionControls_->move(x, 0);
    captionControls_->raise();
}

void MainWindow::updateWindowCaptionIcons(const ThemeTokens &tokens) {
    if (captionMinBtn_ == nullptr || captionMaxBtn_ == nullptr || captionCloseBtn_ == nullptr) {
        return;
    }
    captionMinBtn_->setIcon(makeIcon(IconKind::WindowMinimize, tokens.textSecondary, 11));
    const bool maxed = isMaximized();
    captionMaxBtn_->setIcon(makeIcon(maxed ? IconKind::WindowRestore : IconKind::WindowMaximize,
                                     tokens.textSecondary, 11));
    captionMaxBtn_->setToolTip(maxed ? QStringLiteral("还原") : QStringLiteral("最大化"));
    const QColor closeInk =
        captionCloseBtn_->underMouse() ? QColor(QStringLiteral("#ffffff")) : tokens.textSecondary;
    captionCloseBtn_->setIcon(makeIcon(IconKind::Close, closeInk, 11));
}

void MainWindow::applyNativeWindowFrame() {
#ifdef _WIN32
    auto *hwnd = reinterpret_cast<HWND>(winId());
    if (hwnd == nullptr) {
        return;
    }
    const BOOL dark = activeDarkMode_ ? TRUE : FALSE;
    constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
    DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &dark, sizeof(dark));

    if (!nativeFrameApplied_) {
        nativeFrameApplied_ = true;
        // Preserve WS_THICKFRAME | WS_CAPTION for native Win11 rounded corners, drop shadow,
        // Aero Snap, and smooth minimize/maximize while WM_NCCALCSIZE removes the OS titlebar.
        const MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(hwnd, &margins);
        constexpr DWORD kDwmwaWindowCornerPreference = 33;
        constexpr DWORD kDwmwcpRound = 2;
        DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &kDwmwcpRound,
                              sizeof(kDwmwcpRound));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
#endif
}

QWidget *MainWindow::createModuleRail() {
    auto *rail = new QWidget(this);
    rail->setObjectName(QStringLiteral("ModRail"));
    rail->setAttribute(Qt::WA_StyledBackground, true);
    rail->setFixedWidth(kRailWidth);

    auto *layout = new QVBoxLayout(rail);
    layout->setContentsMargins(6, 10, 6, 8);
    layout->setSpacing(4);
    layout->setAlignment(Qt::AlignHCenter);

    railBrandIcon_ = new QLabel(rail);
    railBrandIcon_->setFixedSize(24, 24);
    railBrandIcon_->setAlignment(Qt::AlignCenter);
    railBrandIcon_->setToolTip(QStringLiteral("SeedArc"));
    railBrandIcon_->setPixmap(makeAppIcon().pixmap(QSize(22, 22), devicePixelRatioF()));

    browseRailBtn_ = makeRailButton(QStringLiteral("浏览"), true, rail);
    browseRailBtn_->setToolTip(QStringLiteral("浏览 / 解压 / 校验归档"));
    browseRailBtn_->setAccessibleName(QStringLiteral("切换到浏览归档页面"));

    packRailBtn_ = makeRailButton(QStringLiteral("打包"), true, rail);
    packRailBtn_->setToolTip(QStringLiteral("压缩打包文件与文件夹"));
    packRailBtn_->setAccessibleName(QStringLiteral("切换到压缩打包页面"));

    appendRailBtn_ = makeRailButton(QStringLiteral("追加"), true, rail);
    appendRailBtn_->setToolTip(QStringLiteral("向已有归档追加新世代（写出新包）"));
    appendRailBtn_->setAccessibleName(QStringLiteral("切换到追加到归档页面"));

    consolidateRailBtn_ = makeRailButton(QStringLiteral("整理"), true, rail);
    consolidateRailBtn_->setToolTip(QStringLiteral("将多代归档重压整理为 1 代"));
    consolidateRailBtn_->setAccessibleName(QStringLiteral("切换到整理归档页面"));

    spliceRailBtn_ = makeRailButton(QStringLiteral("拼包"), true, rail);
    spliceRailBtn_->setToolTip(QStringLiteral("按顺序合并多个归档（不重压，写出新包）"));
    spliceRailBtn_->setAccessibleName(QStringLiteral("切换到拼包合并归档页面"));

    auto *sep = new QFrame(rail);
    sep->setObjectName(QStringLiteral("RailSeparator"));
    sep->setFixedSize(32, 1);

    settingsRailBtn_ = makeRailButton(QStringLiteral("设置"), true, rail);
    settingsRailBtn_->setToolTip(QStringLiteral("全局默认设置与外观配色"));
    settingsRailBtn_->setAccessibleName(QStringLiteral("切换到全局默认设置页面"));

    railGroup_ = new QButtonGroup(this);
    railGroup_->setExclusive(true);
    railGroup_->addButton(browseRailBtn_, kModuleBrowse);
    railGroup_->addButton(packRailBtn_, kModulePack);
    railGroup_->addButton(appendRailBtn_, kModuleAppend);
    railGroup_->addButton(consolidateRailBtn_, kModuleConsolidate);
    railGroup_->addButton(spliceRailBtn_, kModuleSplice);
    railGroup_->addButton(settingsRailBtn_, kModuleSettings);

    layout->addWidget(railBrandIcon_, 0, Qt::AlignHCenter);
    layout->addSpacing(6);
    layout->addWidget(browseRailBtn_, 0, Qt::AlignHCenter);
    layout->addWidget(packRailBtn_, 0, Qt::AlignHCenter);
    layout->addWidget(appendRailBtn_, 0, Qt::AlignHCenter);
    layout->addWidget(consolidateRailBtn_, 0, Qt::AlignHCenter);
    layout->addWidget(spliceRailBtn_, 0, Qt::AlignHCenter);
    layout->addStretch(1);
    layout->addWidget(sep, 0, Qt::AlignHCenter);
    layout->addWidget(settingsRailBtn_, 0, Qt::AlignHCenter);

    railIndicator_ = new AnimatedRailIndicator(rail);

    return rail;
}

void MainWindow::connectSignals() {
    // Module rail
    connect(railGroup_, &QButtonGroup::idClicked, this, &MainWindow::onModuleSelected);

    // SettingsPage
    connect(settingsPage_, &SettingsPage::settingsChanged, this, &MainWindow::onSettingsChanged);
    connect(settingsPage_, &SettingsPage::appearanceExplicitlySelected, this,
            &MainWindow::onAppearanceExplicitlySelected);
    connect(settingsPage_, &SettingsPage::resetToFactoryRequested, this,
            &MainWindow::onResetToFactoryRequested);
    connect(settingsPage_, &SettingsPage::backToPackRequested, this,
            [this]() { selectModule(ModuleIndex::Pack); });

    // PackPage
    connect(packPage_, &PackPage::packRequested, this, &MainWindow::onPackRequested);
    connect(packPage_, &PackPage::openArchiveRequested, this, &MainWindow::onOpenArchiveRequested);
    connect(packPage_, &PackPage::jobStateChanged, this, [this]() { updateFooterIdleSummary(); });

    // AppendPage
    connect(appendPage_, &AppendPage::describeArchiveRequested, this,
            [this](const QString &archivePath) {
                requestArchiveDescribe(archivePath, DescribeTarget::Append);
            });
    connect(appendPage_, &AppendPage::appendRequested, this, &MainWindow::onAppendRequested);
    connect(appendPage_, &AppendPage::openArchiveRequested, this,
            &MainWindow::onOpenArchiveRequested);
    connect(appendPage_, &AppendPage::jobStateChanged, this,
            [this]() { updateFooterIdleSummary(); });

    // ConsolidatePage
    connect(consolidatePage_, &ConsolidatePage::describeArchiveRequested, this,
            [this](const QString &archivePath) {
                requestArchiveDescribe(archivePath, DescribeTarget::Consolidate);
            });
    connect(consolidatePage_, &ConsolidatePage::consolidateRequested, this,
            &MainWindow::onConsolidateRequested);
    connect(consolidatePage_, &ConsolidatePage::openArchiveRequested, this,
            &MainWindow::onOpenArchiveRequested);
    connect(consolidatePage_, &ConsolidatePage::jobStateChanged, this,
            [this]() { updateFooterIdleSummary(); });

    // SplicePage
    connect(splicePage_, &SplicePage::checkSpliceRequested, this,
            &MainWindow::onCheckSpliceRequested);
    connect(splicePage_, &SplicePage::cancelSpliceCheckRequested, this,
            &MainWindow::cancelSplicePreflight);
    connect(splicePage_, &SplicePage::spliceRequested, this, &MainWindow::onSpliceRequested);
    connect(splicePage_, &SplicePage::openArchiveRequested, this,
            &MainWindow::onOpenArchiveRequested);
    connect(splicePage_, &SplicePage::jobStateChanged, this,
            [this]() { updateFooterIdleSummary(); });

    // BrowsePage
    connect(browsePage_, &BrowsePage::inspectRequested, this, &MainWindow::onInspectRequested);
    connect(browsePage_, &BrowsePage::verifyRequested, this, &MainWindow::onVerifyRequested);
    connect(browsePage_, &BrowsePage::extractRequested, this, &MainWindow::onExtractRequested);
    connect(browsePage_, &BrowsePage::foreignNameEncodingChosen, this,
            &MainWindow::onForeignNameEncodingChosen);
    connect(browsePage_, &BrowsePage::appendToArchiveRequested, this,
            &MainWindow::onAppendToArchiveRequested);
    connect(browsePage_, &BrowsePage::consolidateArchiveRequested, this,
            &MainWindow::onConsolidateArchiveRequested);
    connect(browsePage_, &BrowsePage::splitGenerationsRequested, this,
            &MainWindow::onSplitGenerationsRequested);
    connect(browsePage_, &BrowsePage::removePathsRequested, this,
            &MainWindow::onRemovePathsRequested);
    connect(browsePage_, &BrowsePage::archiveStateChanged, this,
            [this]() { updateFooterIdleSummary(); });
    connect(browsePage_, &BrowsePage::clearRecentArchivesRequested, this, [this]() {
        settingsStore_.clearRecentArchives();
        browsePage_->setRecentArchives({});
    });
    connect(browsePage_, &BrowsePage::openSettingsRequested, this,
            [this]() { selectModule(ModuleIndex::Settings); });

    // Footer & timer
    connect(footerBar_, &FooterBar::cancelRequested, this, &MainWindow::onCancelRequested);
    connect(elapsedTimer_, &QTimer::timeout, this, &MainWindow::onElapsedTimerTick);

    // OperationRunner (heavy operations)
    connect(runner_, &OperationRunner::runningChanged, this, &MainWindow::onRunningChanged);
    connect(runner_, &OperationRunner::progressChanged, this, &MainWindow::onProgressChanged);
    connect(runner_, &OperationRunner::expansionConfirmationRequired, this,
            &MainWindow::onExpansionConfirmationRequired);
    connect(runner_, &OperationRunner::packFinished, this, &MainWindow::onPackFinished);
    connect(runner_, &OperationRunner::foreignPackFinished, this,
            &MainWindow::onForeignPackFinished);
    connect(runner_, &OperationRunner::appendFinished, this, &MainWindow::onAppendFinished);
    connect(runner_, &OperationRunner::consolidateFinished, this,
            &MainWindow::onConsolidateFinished);
    connect(runner_, &OperationRunner::spliceFinished, this, &MainWindow::onSpliceFinished);
    connect(runner_, &OperationRunner::splitFinished, this, &MainWindow::onSplitFinished);
    connect(runner_, &OperationRunner::removeFinished, this, &MainWindow::onRemoveFinished);
    connect(runner_, &OperationRunner::extractFinished, this, &MainWindow::onExtractFinished);
    connect(runner_, &OperationRunner::verifyFinished, this, &MainWindow::onVerifyFinished);
    connect(runner_, &OperationRunner::inspectFinished, this, &MainWindow::onInspectFinished);
    connect(runner_, &OperationRunner::foreignInspectFinished, this,
            &MainWindow::onForeignInspectFinished);
    connect(runner_, &OperationRunner::foreignExtractFinished, this,
            &MainWindow::onForeignExtractFinished);
    connect(runner_, &OperationRunner::operationCancelled, this, &MainWindow::onOperationCancelled);
    connect(runner_, &OperationRunner::operationFailed, this, &MainWindow::onOperationFailed);

    // Dedicated preflight runner (lightweight read-only Describe / CheckSplice / CheckSplit)
    connect(preflightRunner_, &OperationRunner::describeFinished, this,
            &MainWindow::onDescribeFinished);
    connect(preflightRunner_, &OperationRunner::spliceCheckFinished, this,
            &MainWindow::onSpliceCheckFinished);
    connect(preflightRunner_, &OperationRunner::splitCheckFinished, this,
            &MainWindow::onSplitCheckFinished);
    connect(preflightRunner_, &OperationRunner::removeCheckFinished, this,
            &MainWindow::onRemoveCheckFinished);
    connect(preflightRunner_, &OperationRunner::operationCancelled, this,
            &MainWindow::onPreflightCancelled);
    connect(preflightRunner_, &OperationRunner::operationFailed, this,
            &MainWindow::onPreflightFailed);
}

void MainWindow::selectModule(ModuleIndex module) {
    const int clamped = std::clamp(static_cast<int>(module), kModuleBrowse, kModuleSettings);
    if (auto *btn = railGroup_->button(clamped); btn != nullptr) {
        btn->setChecked(true);
    }
    onModuleSelected(clamped);
    pageStack_->setFocus(Qt::OtherFocusReason);
}

void MainWindow::applyStartupThemeOverride(const QString &paletteKeyStr,
                                           std::optional<bool> darkMode) {
    if (!paletteKeyStr.trimmed().isEmpty()) {
        activePalette_ = paletteFromKey(paletteKeyStr);
        startupPaletteOverridden_ = true;
    }
    if (darkMode.has_value()) {
        activeDarkMode_ = *darkMode;
        startupDarkOverridden_ = true;
    }

    // Reflect preview appearance on SettingsPage without mutating or persisting QSettings.
    AppearanceConfig preview = settings_.appearance;
    preview.paletteId = paletteKey(activePalette_);
    preview.darkMode = activeDarkMode_;
    settingsPage_->setAppearanceDisplay(preview, std::nullopt);

    applyCurrentTheme();
}

void MainWindow::openArchiveInBrowse(const QString &archivePath) {
    if (closing_ || runner_->isRunning() || archivePath.trimmed().isEmpty()) {
        return;
    }
    selectModule(ModuleIndex::Browse);
    browsePage_->openArchivePath(archivePath, true);
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (!runner_->isRunning()) {
        pendingPreflight_ = std::monostate{};
        preflightRunner_->cancel();
        dismissActiveExpansionDialog();
        forgetForeignPassword();
        event->accept();
        return;
    }

    event->ignore();
    if (closing_) {
        return;
    }
    if (activeCloseDialog_ != nullptr) {
        activeCloseDialog_->raise();
        activeCloseDialog_->activateWindow();
        return;
    }

    auto *box =
        new QMessageBox(QMessageBox::Question, QStringLiteral("任务正在执行"),
                        QStringLiteral("当前有正在执行的操作（%1）。是否取消该操作并退出 SeedArc？")
                            .arg(operationDisplayName(runner_->currentOperation())),
                        QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    QPushButton *abortBtn =
        box->addButton(QStringLiteral("强制中断并退出"), QMessageBox::DestructiveRole);
    QPushButton *keepBtn = box->addButton(QStringLiteral("继续执行"), QMessageBox::RejectRole);
    box->setDefaultButton(keepBtn);
    box->setEscapeButton(keepBtn);
    styleThemedMessageBox(box, nullptr, abortBtn);
    box->setWindowModality(Qt::WindowModal);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    activeCloseDialog_ = box;

    connect(box, &QMessageBox::finished, this, [this, box, abortBtn](int) {
        if (activeCloseDialog_ == box) {
            activeCloseDialog_.clear();
        }
        if (box->clickedButton() != abortBtn) {
            return;
        }
        closing_ = true;
        forgetForeignPassword();
        pendingPreflight_ = std::monostate{};
        preflightRunner_->cancel();
        dismissActiveExpansionDialog();
        if (activeErrorDialog_ != nullptr) {
            activeErrorDialog_->close();
        }
        if (activeSplitDialog_ != nullptr) {
            activeSplitDialog_->close();
        }
        if (runner_->isRunning()) {
            runner_->cancel();
        } else {
            QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
        }
    });
    box->open();
}

void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    applyNativeWindowFrame();
    positionWindowCaptionControls();
    if (railIndicator_ != nullptr) {
        railIndicator_->snapToCurrentTarget();
        if (!initialRailSynced_) {
            initialRailSynced_ = true;
            QTimer::singleShot(0, this, [this]() {
                positionWindowCaptionControls();
                if (railIndicator_ != nullptr) {
                    railIndicator_->snapToCurrentTarget();
                }
            });
        }
    }
}

void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    positionWindowCaptionControls();
}

void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event != nullptr && event->type() == QEvent::WindowStateChange) {
        updateWindowCaptionIcons(themeTokens(activePalette_, activeDarkMode_));
        positionWindowCaptionControls();
    }
}

#ifdef _WIN32
bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
    if (eventType == "windows_generic_MSG" && message != nullptr && result != nullptr) {
        auto *msg = static_cast<MSG *>(message);
        if (msg->message == WM_NCCALCSIZE && msg->wParam == TRUE) {
            auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
            if (params == nullptr) {
                return false;
            }
            if (IsZoomed(msg->hwnd)) {
                const UINT rawDpi = GetDpiForWindow(msg->hwnd);
                const UINT dpi = rawDpi == 0 ? 96U : rawDpi;
                const int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                const int cx = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + pad;
                const int cy = GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + pad;
                params->rgrc[0].left += cx;
                params->rgrc[0].top += cy;
                params->rgrc[0].right -= cx;
                params->rgrc[0].bottom -= cy;
            }
            *result = 0;
            return true;
        }
        if (msg->message == WM_NCHITTEST) {
            const int px = GET_X_LPARAM(msg->lParam);
            const int py = GET_Y_LPARAM(msg->lParam);
            const qreal dpr = std::max(1.0, devicePixelRatioF());
            const int border = std::max(6, static_cast<int>(std::lround(6.0 * dpr)));
            RECT winRect{};
            if (!IsZoomed(msg->hwnd) && GetWindowRect(msg->hwnd, &winRect) != FALSE) {
                const bool onLeft = px >= winRect.left && px < winRect.left + border;
                const bool onRight = px < winRect.right && px >= winRect.right - border;
                const bool onTop = py >= winRect.top && py < winRect.top + border;
                const bool onBottom = py < winRect.bottom && py >= winRect.bottom - border;

                if (onTop && onLeft) {
                    *result = HTTOPLEFT;
                    return true;
                }
                if (onTop && onRight) {
                    *result = HTTOPRIGHT;
                    return true;
                }
                if (onBottom && onLeft) {
                    *result = HTBOTTOMLEFT;
                    return true;
                }
                if (onBottom && onRight) {
                    *result = HTBOTTOMRIGHT;
                    return true;
                }
                if (onLeft) {
                    *result = HTLEFT;
                    return true;
                }
                if (onRight) {
                    *result = HTRIGHT;
                    return true;
                }
                if (onTop) {
                    *result = HTTOP;
                    return true;
                }
                if (onBottom) {
                    *result = HTBOTTOM;
                    return true;
                }
            }

            POINT clientPt{px, py};
            if (ScreenToClient(msg->hwnd, &clientPt) != FALSE) {
                const QPoint localPos(static_cast<int>(std::floor(clientPt.x / dpr)),
                                      static_cast<int>(std::floor(clientPt.y / dpr)));
                if (rect().contains(localPos) && localPos.y() < metrics::kTopBarMinHeight) {
                    QWidget *hit = childAt(localPos);
                    if (!isInteractiveCaptionChild(hit, this)) {
                        *result = HTCAPTION;
                        return true;
                    }
                }
            }
        }
    }
    return QMainWindow::nativeEvent(eventType, message, result);
}
#endif

void MainWindow::onModuleSelected(int index) {
    if (pageStack_->currentIndex() == kModuleSplice && index != kModuleSplice) {
        splicePage_->cancelPendingPreflight();
        cancelSplicePreflight();
    }
    QWidget *outgoing = (pageStack_->currentIndex() != index && isVisible())
                            ? pageStack_->currentWidget()
                            : nullptr;
    pageStack_->setCurrentIndex(index);
    if (outgoing != nullptr) {
        CrossfadeOverlay::start(pageStack_, outgoing, 130);
    }
    if (railIndicator_ != nullptr) {
        if (auto *activeBtn = railGroup_->button(index); activeBtn != nullptr) {
            railIndicator_->moveToTarget(activeBtn, isVisible());
        }
    }
    updateWindowTitle();
    updateRailIcons(themeTokens(activePalette_, activeDarkMode_));
    footerBar_->setMetaVisible(index != kModuleBrowse);
    updateFooterIdleSummary(false);
}

void MainWindow::onSettingsChanged(const AppSettings &newSettings) {
    const AppSettings prevSettings = settings_;
    const bool appearanceEdited = (newSettings.appearance != prevSettings.appearance);

    settings_ = newSettings;
    settingsStore_.save(settings_);

    packPage_->syncDefaults(prevSettings, settings_);
    appendPage_->syncDefaults(prevSettings, settings_);
    consolidatePage_->syncDefaults(prevSettings, settings_);
    splicePage_->syncDefaults(prevSettings, settings_);
    browsePage_->setRuntimeSummary(settings_.runtime);
    browsePage_->setUtcTimes(settings_.appearance.utcTimes);

    if (appearanceEdited) {
        startupPaletteOverridden_ = false;
        startupDarkOverridden_ = false;
        const PaletteId newPalette = paletteFromKey(settings_.appearance.paletteId);
        const bool newDark = settings_.appearance.darkMode;
        if (newPalette != activePalette_ || newDark != activeDarkMode_) {
            activePalette_ = newPalette;
            activeDarkMode_ = newDark;
            applyCurrentTheme();
        }
    }
    updateFooterIdleSummary(false);
}

void MainWindow::onAppearanceExplicitlySelected(const AppearanceConfig &appearance) {
    startupPaletteOverridden_ = false;
    startupDarkOverridden_ = false;
    const bool persistedChanged = (settings_.appearance != appearance);
    settings_.appearance = appearance;
    if (persistedChanged) {
        settingsStore_.save(settings_);
    }
    browsePage_->setUtcTimes(appearance.utcTimes);
    settingsPage_->setAppearanceDisplay(appearance, appearance);

    const PaletteId newPalette = paletteFromKey(appearance.paletteId);
    const bool newDark = appearance.darkMode;
    if (newPalette != activePalette_ || newDark != activeDarkMode_) {
        activePalette_ = newPalette;
        activeDarkMode_ = newDark;
        applyCurrentTheme();
    }
    updateFooterIdleSummary(false);
}

void MainWindow::onResetToFactoryRequested() {
    if (closing_ || runner_->isRunning()) {
        return;
    }

    QMessageBox box(
        QMessageBox::Question, QStringLiteral("恢复出厂默认设置"),
        QStringLiteral("确认将全局默认压缩策略、运行参数与外观主题恢复为出厂默认值吗？\n\n"
                       "各任务页中已手动修改的单次覆写参数将被保留，最近打开记录将被清空。"),
        QMessageBox::NoButton, this);
    box.setTextFormat(Qt::PlainText);
    QPushButton *resetBtn = box.addButton(QStringLiteral("恢复默认"), QMessageBox::DestructiveRole);
    QPushButton *cancelBtn = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(cancelBtn);
    box.setEscapeButton(cancelBtn);
    styleThemedMessageBox(&box, nullptr, resetBtn);
    box.exec();
    if (box.clickedButton() != resetBtn || closing_ || runner_->isRunning()) {
        return;
    }

    const AppSettings prevSettings = settings_;
    settingsStore_.resetToFactory();
    const AppSettings factory = SettingsStore::factoryDefaults();
    settings_ = factory;
    startupPaletteOverridden_ = false;
    startupDarkOverridden_ = false;
    activePalette_ = paletteFromKey(settings_.appearance.paletteId);
    activeDarkMode_ = settings_.appearance.darkMode;

    settingsPage_->setSettings(settings_);
    packPage_->syncDefaults(prevSettings, settings_);
    appendPage_->syncDefaults(prevSettings, settings_);
    consolidatePage_->syncDefaults(prevSettings, settings_);
    splicePage_->syncDefaults(prevSettings, settings_);
    browsePage_->setRuntimeSummary(settings_.runtime);
    browsePage_->setUtcTimes(settings_.appearance.utcTimes);
    browsePage_->setRecentArchives({});
    applyCurrentTheme();
    updateFooterIdleSummary(false);
}

void MainWindow::applyCurrentTheme() {
    if (auto *app = qobject_cast<QApplication *>(QApplication::instance()); app != nullptr) {
        applyTheme(*app, activePalette_, activeDarkMode_);
    }

    const ThemeTokens tokens = themeTokens(activePalette_, activeDarkMode_);
    if (railIndicator_ != nullptr) {
        railIndicator_->setAccentColor(tokens.accentFg);
    }
    updateRailIcons(tokens);
    updateWindowCaptionIcons(tokens);
    if (isVisible()) {
        applyNativeWindowFrame();
    }
    footerBar_->applyThemeColors(tokens);
    packPage_->applyThemeColors(tokens);
    appendPage_->applyThemeColors(tokens);
    consolidatePage_->applyThemeColors(tokens);
    splicePage_->applyThemeColors(tokens);
    browsePage_->applyThemeColors(tokens);
    settingsPage_->applyThemeColors(tokens);
}

void MainWindow::updateRailIcons(const ThemeTokens &tokens) {
    const int activeIdx = pageStack_->currentIndex();
    browseRailBtn_->setIcon(makeIcon(
        IconKind::Browse, activeIdx == kModuleBrowse ? tokens.accentFg : tokens.iconMuted, 18));
    packRailBtn_->setIcon(makeIcon(
        IconKind::Pack, activeIdx == kModulePack ? tokens.accentFg : tokens.iconMuted, 18));
    appendRailBtn_->setIcon(makeIcon(
        IconKind::Append, activeIdx == kModuleAppend ? tokens.accentFg : tokens.iconMuted, 18));
    consolidateRailBtn_->setIcon(
        makeIcon(IconKind::Consolidate,
                 activeIdx == kModuleConsolidate ? tokens.accentFg : tokens.iconMuted, 18));
    spliceRailBtn_->setIcon(makeIcon(
        IconKind::Splice, activeIdx == kModuleSplice ? tokens.accentFg : tokens.iconMuted, 18));
    settingsRailBtn_->setIcon(makeIcon(
        IconKind::Settings, activeIdx == kModuleSettings ? tokens.accentFg : tokens.iconMuted, 18));
}

void MainWindow::updateWindowTitle() {
    switch (pageStack_->currentIndex()) {
    case kModuleBrowse:
        setWindowTitle(QStringLiteral("SeedArc — 浏览归档"));
        break;
    case kModuleAppend:
        setWindowTitle(QStringLiteral("SeedArc — 追加到归档"));
        break;
    case kModuleConsolidate:
        setWindowTitle(QStringLiteral("SeedArc — 整理归档"));
        break;
    case kModuleSplice:
        setWindowTitle(QStringLiteral("SeedArc — 拼包（合并归档）"));
        break;
    case kModuleSettings:
        setWindowTitle(QStringLiteral("SeedArc — 全局默认设置"));
        break;
    case kModulePack:
    default:
        setWindowTitle(QStringLiteral("SeedArc — 压缩打包"));
        break;
    }
}

void MainWindow::updateFooterIdleSummary(bool forceReset) {
    if (runner_->isRunning() || (!forceReset && hasStickyFooterOutcome_)) {
        return;
    }
    hasStickyFooterOutcome_ = false;

    const int currentIdx = pageStack_->currentIndex();
    RuntimeConfig jobRuntime = packPage_->currentRuntimeConfig();
    if (currentIdx == kModuleAppend) {
        jobRuntime = appendPage_->currentRuntimeConfig();
    } else if (currentIdx == kModuleConsolidate) {
        jobRuntime = consolidatePage_->currentRuntimeConfig();
    } else if (currentIdx == kModuleSplice) {
        jobRuntime = splicePage_->currentRuntimeConfig();
    } else if (currentIdx == kModuleSettings) {
        jobRuntime = settings_.runtime;
    }

    QString rightMeta;
    if (currentIdx == kModuleSplice) {
        const QString jobsText = jobRuntime.extractJobs.has_value()
                                     ? QString::number(*jobRuntime.extractJobs)
                                     : QStringLiteral("auto");
        const QString memText = jobRuntime.memoryBudgetBytes.has_value()
                                    ? formatCompactByteLimit(*jobRuntime.memoryBudgetBytes)
                                    : QStringLiteral("按档位默认");
        rightMeta = QStringLiteral("解码线程 %1 · 内存 %2").arg(jobsText, memText);
    } else {
        const QString jobsText = jobRuntime.packJobs.has_value()
                                     ? QString::number(*jobRuntime.packJobs)
                                     : QStringLiteral("auto");
        const QString memText = jobRuntime.memoryBudgetBytes.has_value()
                                    ? formatCompactByteLimit(*jobRuntime.memoryBudgetBytes)
                                    : QStringLiteral("按档位默认");
        rightMeta = QStringLiteral("打包线程 %1 · 内存 %2").arg(jobsText, memText);
    }

    QString leftText;
    if (currentIdx == kModuleBrowse && browsePage_->hasLoadedArchive()) {
        const QFileInfo fi(browsePage_->loadedArchivePath());
        leftText = QStringLiteral("已加载归档 %1 · %2 个文件")
                       .arg(fi.fileName(), QString::number(browsePage_->loadedFileCount()));
    } else if (currentIdx == kModuleAppend) {
        const CompressionResolution res = appendPage_->currentCompressionResolution();
        if (appendPage_->isInheritingLastGeneration()) {
            leftText = res.effectiveRecipe.isEmpty()
                           ? QStringLiteral("追加策略：沿用上一代（待选择源归档）")
                           : QStringLiteral("追加策略：沿用上一代 · %1").arg(res.effectiveRecipe);
        } else if (res.valid) {
            leftText = QStringLiteral("追加策略：%1").arg(res.effectiveRecipe);
        } else {
            leftText = QStringLiteral("追加压缩策略配置无效，请检查自定义 Seed 或约束条件");
        }
    } else if (currentIdx == kModuleConsolidate) {
        const CompressionResolution res = consolidatePage_->currentCompressionResolution();
        if (consolidatePage_->isInheritingLastGeneration()) {
            leftText = res.effectiveRecipe.isEmpty()
                           ? QStringLiteral("整理策略：沿用最后一代（待选择源归档）")
                           : QStringLiteral("整理策略：沿用最后一代 · %1").arg(res.effectiveRecipe);
        } else if (res.valid) {
            leftText = QStringLiteral("整理策略：%1").arg(res.effectiveRecipe);
        } else {
            leftText = QStringLiteral("整理压缩策略配置无效，请检查自定义 Seed 或约束条件");
        }
    } else if (currentIdx == kModuleSplice) {
        const auto inputCount = splicePage_->inputArchivePaths().size();
        if (inputCount == 0) {
            leftText = QStringLiteral("拼包：请添加至少 2 个 .sarc 归档（帧原样拷贝，不重压）");
        } else if (inputCount == 1) {
            leftText = QStringLiteral("拼包：已添加 1 个归档，请再添加至少 1 个归档");
        } else if (splicePage_->outputArchivePath().isEmpty()) {
            leftText = QStringLiteral("拼包：已添加 %1 个归档，请指定输出路径").arg(inputCount);
        } else {
            leftText = QStringLiteral("拼包：%1 个输入归档 · 帧原样拷贝，不重压").arg(inputCount);
        }
    } else if (currentIdx == kModuleSettings) {
        leftText = QStringLiteral("全局默认设置 · 修改将自动保存并同步至各任务页");
    } else {
        const CompressionResolution res = packPage_->currentCompressionResolution();
        if (res.valid) {
            leftText = QStringLiteral("当前压缩策略 %1").arg(res.effectiveRecipe);
        } else {
            leftText = QStringLiteral("压缩策略配置无效，请检查自定义 Seed 或约束条件");
        }
    }

    footerBar_->setIdleSummary(leftText, rightMeta);
}

void MainWindow::dismissActiveExpansionDialog() {
    activeExpansionPromptId_ = 0;
    if (activeExpansionDialog_ != nullptr) {
        QMessageBox *dlg = activeExpansionDialog_;
        activeExpansionDialog_.clear();
        dlg->disconnect(this);
        dlg->close();
    }
}

void MainWindow::onPackRequested(const PackRequest &request) {
    if (closing_ || runner_->isRunning()) {
        return;
    }
    activePackOutputPath_ = request.outputArchive;
    if (!runner_->startPack(request)) {
        activePackOutputPath_.clear();
    }
}

void MainWindow::onAppendRequested(const AppendRequest &request) {
    if (closing_ || runner_->isRunning()) {
        return;
    }
    activeAppendOutputPath_ = request.outputArchive;
    if (!runner_->startAppend(request)) {
        activeAppendOutputPath_.clear();
    }
}

void MainWindow::onConsolidateRequested(const ConsolidateRequest &request) {
    if (closing_ || runner_->isRunning()) {
        return;
    }
    activeConsolidateOutputPath_ = request.outputArchive;
    if (!runner_->startConsolidate(request)) {
        activeConsolidateOutputPath_.clear();
    }
}

void MainWindow::onCheckSpliceRequested(const SpliceCheckRequest &request) {
    if (closing_ || pageStack_->currentIndex() != kModuleSplice || activeSplitDialog_ != nullptr) {
        splicePage_->cancelPendingPreflight();
        return;
    }
    if (preflightRunner_->isRunning()) {
        pendingPreflight_ = request;
        preflightRunner_->cancel();
        return;
    }
    if (!preflightRunner_->startCheckSplice(request)) {
        splicePage_->setSpliceCheckCancelled();
    }
}

void MainWindow::onSpliceRequested(const SpliceRequest &request) {
    if (closing_ || runner_->isRunning()) {
        return;
    }
    activeSpliceInputPaths_ = request.archivePaths;
    activeSpliceOutputPath_ = request.outputArchive;
    if (!runner_->startSplice(request)) {
        activeSpliceInputPaths_.clear();
        activeSpliceOutputPath_.clear();
    }
}

void MainWindow::onSplitGenerationsRequested(const QString &archivePath,
                                             const QList<std::uint32_t> &generations,
                                             std::uint32_t totalGenerations) {
    if (closing_ || runner_->isRunning() || archivePath.trimmed().isEmpty() ||
        generations.isEmpty()) {
        return;
    }
    if (activeSplitDialog_ != nullptr) {
        activeSplitDialog_->raise();
        activeSplitDialog_->activateWindow();
        return;
    }

    splicePage_->cancelPendingPreflight();
    cancelSplicePreflight();

    auto *dialog = new SplitArchiveDialog(archivePath, generations, totalGenerations,
                                          themeTokens(activePalette_, activeDarkMode_), this);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    activeSplitDialog_ = dialog;

    connect(dialog, &SplitArchiveDialog::checkSplitRequested, this,
            &MainWindow::onCheckSplitRequested);
    connect(dialog, &QDialog::finished, this, [this, dialog, archivePath, generations](int result) {
        const QString outputArchive = dialog->outputArchivePath();
        if (activeSplitDialog_ == dialog) {
            activeSplitDialog_.clear();
        }
        cancelSplitPreflight();

        if (result != QDialog::Accepted) {
            return;
        }
        if (closing_ || outputArchive.trimmed().isEmpty()) {
            return;
        }
        if (runner_->isRunning()) {
            QMessageBox box(
                QMessageBox::Warning, QStringLiteral("无法开始拆包"),
                QStringLiteral("当前有正在执行的操作（%1），请等待该操作完成或取消后再执行拆包。")
                    .arg(operationDisplayName(runner_->currentOperation())),
                QMessageBox::NoButton, this);
            box.setTextFormat(Qt::PlainText);
            QPushButton *okBtn = box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
            box.setDefaultButton(okBtn);
            box.setEscapeButton(okBtn);
            styleThemedMessageBox(&box, okBtn, nullptr);
            box.exec();
            return;
        }

        activeSplitSourcePath_ = archivePath;
        activeSplitOutputPath_ = outputArchive;
        SplitRequest request;
        request.archivePath = archivePath;
        request.generations = generations;
        request.outputArchive = outputArchive;
        request.runtime = settings_.runtime;
        if (!runner_->startSplit(request)) {
            activeSplitSourcePath_.clear();
            activeSplitOutputPath_.clear();
        }
    });

    dialog->open();
}

void MainWindow::onCheckSplitRequested(const SplitCheckRequest &request) {
    if (closing_ || activeSplitDialog_ == nullptr) {
        return;
    }
    if (preflightRunner_->isRunning()) {
        pendingPreflight_ = request;
        activeSplitDialog_->setCheckBusy(true);
        preflightRunner_->cancel();
        return;
    }
    activeSplitDialog_->setCheckBusy(true);
    if (!preflightRunner_->startCheckSplit(request)) {
        activeSplitDialog_->setCheckBusy(false);
    }
}

void MainWindow::onRemovePathsRequested(const QString &archivePath,
                                        const QStringList &selectedArchivePaths) {
    if (closing_ || runner_->isRunning() || archivePath.trimmed().isEmpty() ||
        selectedArchivePaths.isEmpty()) {
        return;
    }
    if (activeRemoveDialog_ != nullptr) {
        activeRemoveDialog_->raise();
        activeRemoveDialog_->activateWindow();
        return;
    }

    splicePage_->cancelPendingPreflight();
    cancelSplicePreflight();
    cancelSplitPreflight();

    auto *dialog = new RemoveArchiveDialog(archivePath, selectedArchivePaths,
                                           themeTokens(activePalette_, activeDarkMode_), this);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    activeRemoveDialog_ = dialog;

    connect(dialog, &RemoveArchiveDialog::checkRemoveRequested, this,
            &MainWindow::onCheckRemoveRequested);
    connect(dialog, &QDialog::finished, this,
            [this, dialog, archivePath, selectedArchivePaths](int result) {
                const QString outputArchive = dialog->outputArchivePath();
                if (activeRemoveDialog_ == dialog) {
                    activeRemoveDialog_.clear();
                }
                cancelRemovePreflight();

                if (result != QDialog::Accepted || closing_ || outputArchive.trimmed().isEmpty()) {
                    return;
                }
                if (runner_->isRunning()) {
                    return;
                }

                activeRemoveSourcePath_ = archivePath;
                activeRemoveOutputPath_ = outputArchive;
                RemoveRequest request;
                request.archivePath = archivePath;
                request.archivePaths = selectedArchivePaths;
                request.outputArchive = outputArchive;
                request.runtime = settings_.runtime;
                if (!runner_->startRemove(request)) {
                    activeRemoveSourcePath_.clear();
                    activeRemoveOutputPath_.clear();
                }
            });

    dialog->open();
}

void MainWindow::onCheckRemoveRequested(const RemoveCheckRequest &request) {
    if (closing_ || activeRemoveDialog_ == nullptr) {
        return;
    }
    if (preflightRunner_->isRunning()) {
        pendingPreflight_ = request;
        activeRemoveDialog_->setCheckBusy(true);
        preflightRunner_->cancel();
        return;
    }
    activeRemoveDialog_->setCheckBusy(true);
    if (!preflightRunner_->startCheckRemove(request)) {
        activeRemoveDialog_->setCheckBusy(false);
    }
}

void MainWindow::requestArchiveDescribe(const QString &archivePath, DescribeTarget target) {
    if (closing_ || archivePath.trimmed().isEmpty()) {
        return;
    }
    if (preflightRunner_->isRunning()) {
        pendingPreflight_ = PendingDescribeRequest{archivePath, target};
        preflightRunner_->cancel();
        return;
    }
    activeDescribeTarget_ = target;
    activeDescribePath_ = archivePath;
    if (!preflightRunner_->startDescribe(archivePath)) {
        activeDescribeTarget_ = DescribeTarget::None;
        activeDescribePath_.clear();
    }
}

void MainWindow::cancelSplicePreflight() {
    if (std::holds_alternative<SpliceCheckRequest>(pendingPreflight_)) {
        pendingPreflight_ = std::monostate{};
    }
    if (preflightRunner_->isRunning() &&
        preflightRunner_->currentOperation() == OperationKind::CheckSplice) {
        preflightRunner_->cancel();
    }
}

void MainWindow::cancelSplitPreflight() {
    if (std::holds_alternative<SplitCheckRequest>(pendingPreflight_)) {
        pendingPreflight_ = std::monostate{};
    }
    if (preflightRunner_->isRunning() &&
        preflightRunner_->currentOperation() == OperationKind::CheckSplit) {
        preflightRunner_->cancel();
    }
}

void MainWindow::cancelRemovePreflight() {
    if (std::holds_alternative<RemoveCheckRequest>(pendingPreflight_)) {
        pendingPreflight_ = std::monostate{};
    }
    if (preflightRunner_->isRunning() &&
        preflightRunner_->currentOperation() == OperationKind::CheckRemove) {
        preflightRunner_->cancel();
    }
}

bool MainWindow::drainPendingPreflight() {
    if (closing_) {
        pendingPreflight_ = std::monostate{};
        return false;
    }
    if (std::holds_alternative<std::monostate>(pendingPreflight_)) {
        return false;
    }
    PendingPreflightRequest next = std::move(pendingPreflight_);
    pendingPreflight_ = std::monostate{};

    if (auto *describeReq = std::get_if<PendingDescribeRequest>(&next); describeReq != nullptr) {
        requestArchiveDescribe(describeReq->archivePath, describeReq->target);
        return true;
    }
    if (auto *spliceReq = std::get_if<SpliceCheckRequest>(&next); spliceReq != nullptr) {
        onCheckSpliceRequested(*spliceReq);
        return true;
    }
    if (auto *splitReq = std::get_if<SplitCheckRequest>(&next); splitReq != nullptr) {
        onCheckSplitRequested(*splitReq);
        return true;
    }
    if (auto *removeReq = std::get_if<RemoveCheckRequest>(&next); removeReq != nullptr) {
        onCheckRemoveRequested(*removeReq);
        return true;
    }
    return false;
}

void MainWindow::onOpenArchiveRequested(const QString &archivePath) {
    if (closing_ || runner_->isRunning() || archivePath.isEmpty()) {
        return;
    }
    openArchiveInBrowse(archivePath);
}

void MainWindow::onAppendToArchiveRequested(const QString &archivePath) {
    if (closing_ || runner_->isRunning() || archivePath.trimmed().isEmpty()) {
        return;
    }
    selectModule(ModuleIndex::Append);
    appendPage_->setSourceArchivePath(archivePath, true);
}

void MainWindow::onConsolidateArchiveRequested(const QString &archivePath) {
    if (closing_ || runner_->isRunning() || archivePath.trimmed().isEmpty()) {
        return;
    }
    selectModule(ModuleIndex::Consolidate);
    consolidatePage_->setSourceArchivePath(archivePath, true);
}

void MainWindow::onInspectRequested(const QString &archivePath) {
    if (closing_ || runner_->isRunning() || archivePath.isEmpty()) {
        return;
    }
    if (!normalizedArchivePathsEqual(archivePath, foreignPasswordArchive_)) {
        forgetForeignPassword();
    }
    if (!normalizedArchivePathsEqual(archivePath, foreignNameEncodingArchive_)) {
        foreignNameEncodingArchive_ = archivePath;
        foreignNameEncoding_ = seedarc::experimental::ForeignNameEncoding::automatic;
    }
    activeInspectPath_ = archivePath;
    if (!runner_->startInspect(archivePath, foreignPassword_, foreignNameEncoding_)) {
        activeInspectPath_.clear();
    }
}

void MainWindow::onForeignNameEncodingChosen(const QString &archivePath,
                                             seedarc::experimental::ForeignNameEncoding encoding) {
    if (closing_ || runner_->isRunning() || archivePath.isEmpty()) {
        return;
    }
    foreignNameEncodingArchive_ = archivePath;
    foreignNameEncoding_ = encoding;
    onInspectRequested(archivePath);
}

void MainWindow::onVerifyRequested(const QString &archivePath) {
    if (closing_ || runner_->isRunning() || archivePath.isEmpty()) {
        return;
    }
    VerifyRequest request;
    request.archivePath = archivePath;
    request.runtime = settings_.runtime;
    (void)runner_->startVerify(request);
}

void MainWindow::onExtractRequested(const QString &archivePath,
                                    const QStringList &selectedArchivePaths) {
    if (closing_ || runner_->isRunning() || archivePath.isEmpty()) {
        return;
    }

    const QString dialogTitle =
        selectedArchivePaths.isEmpty()
            ? QStringLiteral("全部解压 — 选择新目标目录")
            : QStringLiteral("解压所选 (%1 项) — 选择新目标目录").arg(selectedArchivePaths.size());
    const QString targetDir = promptExtractTargetDir(archivePath, dialogTitle);
    if (targetDir.isEmpty() || closing_ || runner_->isRunning()) {
        return;
    }
    if (fsPathExists(targetDir)) {
        QMessageBox box(
            QMessageBox::Warning, QStringLiteral("目标目录已存在"),
            QStringLiteral("目标目录已存在：\n%1\n\nSeedArc 不会覆盖已有目录，请重新指定新的目录。")
                .arg(targetDir),
            QMessageBox::NoButton, this);
        box.setTextFormat(Qt::PlainText);
        QPushButton *okBtn = box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
        box.setDefaultButton(okBtn);
        box.setEscapeButton(okBtn);
        styleThemedMessageBox(&box, okBtn, nullptr);
        box.exec();
        return;
    }

    activeExtractTargetDir_ = targetDir;
    ExtractRequest request;
    request.archivePath = archivePath;
    request.targetDir = targetDir;
    request.selectedArchivePaths = selectedArchivePaths;
    request.runtime = settings_.runtime;
    if (browsePage_->isForeignLoaded() &&
        normalizedArchivePathsEqual(archivePath, browsePage_->loadedArchivePath())) {
        request.foreign = true;
        request.selectedArchivePaths.clear(); // the page offers only 全部解压 for these
        if (normalizedArchivePathsEqual(archivePath, foreignPasswordArchive_)) {
            request.password = foreignPassword_;
        }
        if (normalizedArchivePathsEqual(archivePath, foreignNameEncodingArchive_)) {
            request.nameEncoding = foreignNameEncoding_;
        }
        activeForeignExtract_ = request;
    }
    if (!runner_->startExtract(request)) {
        activeExtractTargetDir_.clear();
        activeForeignExtract_.reset();
    }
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

void MainWindow::onCancelRequested() {
    if (!runner_->isRunning()) {
        return;
    }
    dismissActiveExpansionDialog();
    runner_->cancel();
}

void MainWindow::onElapsedTimerTick() {
    if (operationClock_.isValid()) {
        footerBar_->setElapsedMs(operationClock_.elapsed());
    }
}

void MainWindow::onRunningChanged(bool running) {
    const OperationKind op = runner_->currentOperation();

    if (running) {
        hasStickyFooterOutcome_ = false;
        operationClock_.start();
        elapsedTimer_->start();
        const QString phaseText = (op == OperationKind::Consolidate)
                                      ? QString()
                                      : QStringLiteral("正在%1…").arg(operationDisplayName(op));
        footerBar_->setRunningState(op, phaseText);
    } else {
        elapsedTimer_->stop();
        dismissActiveExpansionDialog();
        if (operationClock_.isValid()) {
            footerBar_->setElapsedMs(operationClock_.elapsed());
        }
    }

    packPage_->setRunning(running);
    appendPage_->setRunning(running);
    consolidatePage_->setRunning(running);
    splicePage_->setRunning(running);
    browsePage_->setRunning(running);
    settingsPage_->setControlsEnabled(!running);

    if (!running && closing_) {
        if (activeCloseDialog_ != nullptr) {
            activeCloseDialog_->close();
        }
        QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
    }
}

void MainWindow::onProgressChanged(seedarc::experimental::ProgressPhase phase, quint64 done,
                                   quint64 total) {
    if (!runner_->isRunning()) {
        return;
    }
    footerBar_->updateProgress(phase, runner_->currentOperation(), done, total);
}

void MainWindow::onExpansionConfirmationRequired(quint64 promptId, quint64 outputBytes,
                                                 quint64 archiveBytes) {
    if (closing_ || !runner_->isRunning()) {
        runner_->respondToExpansionPrompt(promptId, false);
        return;
    }

    dismissActiveExpansionDialog();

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

    // Non-modal child dialog so the user can also click the footer Cancel button at any time.
    auto *box = new QMessageBox(QMessageBox::Warning, QStringLiteral("可疑解压膨胀警告"), message,
                                QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    QPushButton *continueBtn =
        box->addButton(QStringLiteral("继续解压"), QMessageBox::DestructiveRole);
    QPushButton *cancelBtn = box->addButton(QStringLiteral("取消解压"), QMessageBox::RejectRole);
    box->setDefaultButton(cancelBtn);
    box->setEscapeButton(cancelBtn);
    styleThemedMessageBox(box, nullptr, continueBtn);
    box->setWindowModality(Qt::NonModal);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    activeExpansionDialog_ = box;
    activeExpansionPromptId_ = static_cast<std::uint64_t>(promptId);

    connect(box, &QMessageBox::finished, this, [this, box, promptId, continueBtn](int) {
        if (activeExpansionDialog_ == box) {
            activeExpansionDialog_.clear();
        }
        if (activeExpansionPromptId_ != static_cast<std::uint64_t>(promptId)) {
            return;
        }
        activeExpansionPromptId_ = 0;
        runner_->respondToExpansionPrompt(promptId, box->clickedButton() == continueBtn);
    });
    box->show();
    box->raise();
    box->activateWindow();
}

void MainWindow::onPackFinished(const seedarc::experimental::PackSummary &summary) {
    const QString outputPath = activePackOutputPath_;
    activePackOutputPath_.clear();

    packPage_->showPackResult(outputPath, summary);
    if (!outputPath.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(outputPath));
    }

    const QString ratioText = formatRatioPercent(summary.archive_bytes, summary.input_bytes, 2);
    const QString savedText = QStringLiteral("节省 %1").arg(
        formatSavedPercent(summary.archive_bytes, summary.input_bytes, 2));
    const QString seedText = formatSeedHex(summary.recipe_seed);
    const QString recipeText = fromArchivePath(summary.recipe);

    QString workersText = QStringLiteral("%1 个工作线程").arg(summary.jobs.workers);
    if (summary.jobs.automatic && !summary.jobs.limited_by.empty()) {
        workersText.append(
            QStringLiteral("（自动，受限于 %1）").arg(fromArchivePath(summary.jobs.limited_by)));
    }

    const QString headline = QStringLiteral("压缩完成：%1 个文件 · 归档 %2（%3）· Seed %4")
                                 .arg(summary.files)
                                 .arg(formatBytes(summary.archive_bytes), savedText, seedText);
    const QString detail =
        QStringLiteral(
            "输出归档：%1\n规范配方：%2\n规范 Seed：%3\n文件数：%4，空目录：%5，帧数：%6\n"
            "输入大小：%7 → 归档大小：%8（为原来的 %9）\n工作线程：%10")
            .arg(outputPath, recipeText, seedText)
            .arg(summary.files)
            .arg(summary.empty_directories)
            .arg(summary.frames)
            .arg(formatBytesDetailed(summary.input_bytes),
                 formatBytesDetailed(summary.archive_bytes), ratioText, workersText);

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::onForeignPackFinished(const seedarc::experimental::ForeignCreateSummary &summary) {
    const QString outputPath = activePackOutputPath_;
    activePackOutputPath_.clear();

    packPage_->showForeignPackResult(outputPath, summary);
    if (!outputPath.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(outputPath));
    }

    const QString format =
        QString::fromStdString(seedarc::experimental::foreign_format_label(summary.layers));
    const QString savedText = QStringLiteral("节省 %1").arg(
        formatSavedPercent(summary.archive_bytes, summary.input_bytes, 2));
    const QString levelText =
        summary.layers.outer == seedarc::experimental::ForeignFormat::tar && !summary.layers.inner
            ? QStringLiteral("不压缩")
            : QStringLiteral("级别 %1").arg(summary.level);
    const QString headline = QStringLiteral("压缩完成：%1 个文件 · %2 归档 %3（%4）")
                                 .arg(summary.files)
                                 .arg(format, formatBytes(summary.archive_bytes), savedText);
    const QString detail =
        QStringLiteral("输出归档：%1\n格式：%2（%3）\n文件数：%4，目录数：%5\n"
                       "输入大小：%6 → 归档大小：%7（为原来的 %8）")
            .arg(outputPath, format, levelText)
            .arg(summary.files)
            .arg(summary.directories)
            .arg(formatBytesDetailed(summary.input_bytes),
                 formatBytesDetailed(summary.archive_bytes),
                 formatRatioPercent(summary.archive_bytes, summary.input_bytes, 2));

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::onAppendFinished(const seedarc::experimental::AppendSummary &summary) {
    const QString outputPath = activeAppendOutputPath_;
    activeAppendOutputPath_.clear();

    appendPage_->showAppendResult(outputPath, summary);
    if (!outputPath.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(outputPath));
    }

    const QString seedText = formatSeedHex(summary.added.recipe_seed);
    const QString recipeText = fromArchivePath(summary.added.recipe);
    const QString strategySource =
        summary.recipe_from_last ? QStringLiteral("沿用上一代") : QStringLiteral("指定配方");

    QString workersText = QStringLiteral("%1 个工作线程").arg(summary.added.jobs.workers);
    if (summary.added.jobs.automatic && !summary.added.jobs.limited_by.empty()) {
        workersText.append(QStringLiteral("（自动，受限于 %1）")
                               .arg(fromArchivePath(summary.added.jobs.limited_by)));
    }

    const QString headline =
        QStringLiteral("追加完成：第 #%1 代 · 新增 %2 个文件 · 归档 %3 → %4 · Seed %5")
            .arg(summary.generation)
            .arg(summary.added.files)
            .arg(formatBytes(summary.old_archive_bytes), formatBytes(summary.added.archive_bytes),
                 seedText);
    const QString detail =
        QStringLiteral("输出归档：%1\n新增代号：第 #%2 代（%3）\n规范配方：%4\n规范 Seed：%5\n"
                       "新增文件：%6，新增帧数：%7，归档空目录：%8\n"
                       "旧包大小：%9 → 新包大小：%10\n工作线程：%11")
            .arg(outputPath)
            .arg(summary.generation)
            .arg(strategySource, recipeText, seedText)
            .arg(summary.added.files)
            .arg(summary.added.frames)
            .arg(summary.added.empty_directories)
            .arg(formatBytesDetailed(summary.old_archive_bytes),
                 formatBytesDetailed(summary.added.archive_bytes), workersText);

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::onConsolidateFinished(const seedarc::experimental::ConsolidateSummary &summary) {
    const QString outputPath = activeConsolidateOutputPath_;
    activeConsolidateOutputPath_.clear();

    consolidatePage_->showConsolidateResult(outputPath, summary);
    if (!outputPath.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(outputPath));
    }

    const QString seedText = formatSeedHex(summary.packed.recipe_seed);
    const QString recipeText = fromArchivePath(summary.packed.recipe);
    const QString strategySource =
        summary.recipe_from_last ? QStringLiteral("沿用最后一代") : QStringLiteral("指定配方");

    QString workersText = QStringLiteral("%1 个工作线程").arg(summary.packed.jobs.workers);
    if (summary.packed.jobs.automatic && !summary.packed.jobs.limited_by.empty()) {
        workersText.append(QStringLiteral("（自动，受限于 %1）")
                               .arg(fromArchivePath(summary.packed.jobs.limited_by)));
    }

    QString detail =
        QStringLiteral("输出归档：%1\n代数变化：%2 代 → 1 代（%3）\n规范配方：%4\n规范 Seed：%5\n"
                       "文件数：%6，空目录：%7，帧数：%8\n"
                       "归档体积：%9 → %10\n工作线程：%11")
            .arg(outputPath)
            .arg(summary.generations_before)
            .arg(strategySource, recipeText, seedText)
            .arg(summary.packed.files)
            .arg(summary.packed.empty_directories)
            .arg(summary.packed.frames)
            .arg(formatBytesDetailed(summary.archive_bytes_before),
                 formatBytesDetailed(summary.packed.archive_bytes), workersText);

    hasStickyFooterOutcome_ = true;
    if (summary.leftover.empty()) {
        const QString headline = QStringLiteral("整理完成：%1 代 → 1 代 · 归档 %2 → %3 · Seed %4")
                                     .arg(summary.generations_before)
                                     .arg(formatBytes(summary.archive_bytes_before),
                                          formatBytes(summary.packed.archive_bytes), seedText);
        footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
    } else {
        const QString leftoverText = QString::fromUtf8(
            summary.leftover.data(), static_cast<qsizetype>(summary.leftover.size()));
        detail.append(QStringLiteral("\n\n注意：新归档已完整写出，但暂存目录未完全删除：\n%1")
                          .arg(leftoverText));
        footerBar_->setCompletedState(FooterBar::StatusTone::Warning,
                                      QStringLiteral("整理完成（暂存目录有残留）"), detail, true);
    }
}

void MainWindow::onSpliceCheckFinished(const QStringList &archivePaths,
                                       const QString &outputArchive,
                                       const seedarc::experimental::GenerationsCheck &check) {
    if (drainPendingPreflight()) {
        return;
    }
    if (pageStack_->currentIndex() == kModuleSplice && activeSplitDialog_ == nullptr) {
        splicePage_->setSpliceCheckResult(archivePaths, outputArchive, check);
        updateFooterIdleSummary(false);
    }
}

void MainWindow::onSpliceFinished(const seedarc::experimental::SpliceSummary &summary) {
    const QStringList inputPaths = activeSpliceInputPaths_;
    const QString outputPath = activeSpliceOutputPath_;
    activeSpliceInputPaths_.clear();
    activeSpliceOutputPath_.clear();

    splicePage_->showSpliceResult(inputPaths, outputPath, summary);
    if (!outputPath.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(outputPath));
    }

    QStringList genMappingLines;
    genMappingLines.reserve(static_cast<qsizetype>(summary.generations.size()));
    for (std::size_t i = 0; i < summary.generations.size(); ++i) {
        const auto &src = summary.generations[i];
        QString srcName;
        if (src.input < static_cast<std::size_t>(inputPaths.size())) {
            const QFileInfo fi(inputPaths[static_cast<qsizetype>(src.input)]);
            srcName = fi.fileName().isEmpty() ? inputPaths[static_cast<qsizetype>(src.input)]
                                              : fi.fileName();
        } else {
            srcName = QStringLiteral("输入 #%1").arg(src.input + 1);
        }
        genMappingLines.push_back(
            QStringLiteral("  #%1 ← %2（原第 #%3 代）").arg(i).arg(srcName).arg(src.generation));
    }

    const QString headline = QStringLiteral("拼包完成：%1 代 · %2 个文件 · 归档 %3（不重压）")
                                 .arg(summary.generations.size())
                                 .arg(summary.files)
                                 .arg(formatBytes(summary.archive_bytes));
    QString detail =
        QStringLiteral("输出归档：%1\n总代数：%2 代，文件数：%3，空目录：%4，帧数：%5\n"
                       "输入归档合计：%6 → 新归档大小：%7")
            .arg(outputPath)
            .arg(summary.generations.size())
            .arg(summary.files)
            .arg(summary.empty_directories)
            .arg(summary.frames)
            .arg(formatBytesDetailed(summary.input_archive_bytes),
                 formatBytesDetailed(summary.archive_bytes));
    if (!genMappingLines.isEmpty()) {
        detail.append(QStringLiteral("\n各代来源：\n"));
        detail.append(genMappingLines.join(QLatin1Char('\n')));
    }

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::onSplitCheckFinished(const QString &archivePath,
                                      const QList<std::uint32_t> &generations,
                                      const QString &outputArchive,
                                      const seedarc::experimental::GenerationsCheck &check) {
    if (drainPendingPreflight()) {
        return;
    }
    if (activeSplitDialog_ != nullptr) {
        activeSplitDialog_->setCheckResult(archivePath, generations, outputArchive, check);
    }
    updateFooterIdleSummary(false);
}

void MainWindow::onSplitFinished(const seedarc::experimental::SplitSummary &summary) {
    const QString sourcePath = activeSplitSourcePath_;
    const QString outputPath = activeSplitOutputPath_;
    activeSplitSourcePath_.clear();
    activeSplitOutputPath_.clear();

    if (!outputPath.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(outputPath));
    }

    QStringList genMappingLines;
    genMappingLines.reserve(static_cast<qsizetype>(summary.generations.size()));
    for (std::size_t i = 0; i < summary.generations.size(); ++i) {
        const auto &src = summary.generations[i];
        genMappingLines.push_back(QStringLiteral("  #%1 ← 原第 #%2 代").arg(i).arg(src.generation));
    }

    const QFileInfo outFi(outputPath);
    const QString outName = outFi.fileName().isEmpty() ? outputPath : outFi.fileName();
    const QString headline = QStringLiteral("拆包完成：%1 · %2 代 / %3 个文件 · 归档 %4（不重压）")
                                 .arg(outName)
                                 .arg(summary.generations.size())
                                 .arg(summary.files)
                                 .arg(formatBytes(summary.archive_bytes));
    QString detail =
        QStringLiteral(
            "源归档：%1\n输出归档：%2\n新包代数：%3 代，文件数：%4，空目录：%5，帧数：%6\n"
            "源归档大小：%7 → 新归档大小：%8")
            .arg(sourcePath, outputPath)
            .arg(summary.generations.size())
            .arg(summary.files)
            .arg(summary.empty_directories)
            .arg(summary.frames)
            .arg(formatBytesDetailed(summary.input_archive_bytes),
                 formatBytesDetailed(summary.archive_bytes));
    if (!genMappingLines.isEmpty()) {
        detail.append(QStringLiteral("\n各代映射：\n"));
        detail.append(genMappingLines.join(QLatin1Char('\n')));
    }

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, true);
}

void MainWindow::onRemoveCheckFinished(const QString &archivePath,
                                       const QStringList &selectedArchivePaths,
                                       const QString &outputArchive,
                                       const seedarc::experimental::RemovePlan &plan) {
    if (drainPendingPreflight()) {
        return;
    }
    if (activeRemoveDialog_ != nullptr) {
        activeRemoveDialog_->setCheckResult(archivePath, selectedArchivePaths, outputArchive, plan);
    }
    updateFooterIdleSummary(false);
}

void MainWindow::onRemoveFinished(const seedarc::experimental::RemoveSummary &summary) {
    const QString sourcePath = activeRemoveSourcePath_;
    const QString outputPath = activeRemoveOutputPath_;
    activeRemoveSourcePath_.clear();
    activeRemoveOutputPath_.clear();

    if (!outputPath.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(outputPath));
    }

    std::size_t copied = 0, rebuilt = 0, dropped = 0;
    QStringList genLines;
    genLines.reserve(static_cast<qsizetype>(summary.generations.size()));
    for (const auto &g : summary.generations) {
        QString actionStr;
        if (g.action == seedarc::experimental::RemoveAction::copy) {
            ++copied;
            actionStr = QStringLiteral("原样复制 → #%1").arg(*g.new_generation);
        } else if (g.action == seedarc::experimental::RemoveAction::rebuild) {
            ++rebuilt;
            actionStr = QStringLiteral("重建 → #%1（保留 %2 / 删除 %3）")
                            .arg(*g.new_generation)
                            .arg(g.kept_files)
                            .arg(g.removed_files);
        } else {
            ++dropped;
            actionStr = QStringLiteral("丢弃（删除 %1）").arg(g.removed_files);
        }
        genLines.append(QStringLiteral("  原 #%1：%2").arg(g.old_generation).arg(actionStr));
    }

    const QFileInfo outFi(outputPath);
    const QString outName = outFi.fileName().isEmpty() ? outputPath : outFi.fileName();
    const bool hasLeftover = !summary.leftover.empty();
    const QString headline =
        QStringLiteral(
            "删除完成：%1 · 删 %2 文件 / 留 %3 文件 · 归档 %4（复制 %5 / 重建 %6 / 丢弃 %7 代）")
            .arg(outName)
            .arg(summary.removed_files)
            .arg(summary.files)
            .arg(formatBytes(summary.archive_bytes))
            .arg(copied)
            .arg(rebuilt)
            .arg(dropped);
    QString detail = QStringLiteral("源归档：%1\n输出归档：%2\n删除：%3 文件（%4），%5 空目录\n"
                                    "新包保留：%6 文件，%7 空目录（含 D2 新增 %8），%9 帧\n"
                                    "源归档大小：%10 → 新归档大小：%11")
                         .arg(sourcePath, outputPath)
                         .arg(summary.removed_files)
                         .arg(formatBytesDetailed(summary.removed_bytes))
                         .arg(summary.removed_empty_directories)
                         .arg(summary.files)
                         .arg(summary.empty_directories)
                         .arg(summary.added_empty_directories)
                         .arg(summary.frames)
                         .arg(formatBytesDetailed(summary.input_archive_bytes),
                              formatBytesDetailed(summary.archive_bytes));
    if (!genLines.isEmpty()) {
        detail.append(QStringLiteral("\n各代处理：\n"));
        detail.append(genLines.join(QLatin1Char('\n')));
    }
    if (hasLeftover) {
        detail.append(QStringLiteral("\n警告（新归档完整可用，但暂存清理有残留）：%1")
                          .arg(fromArchivePath(summary.leftover)));
    }

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(hasLeftover ? FooterBar::StatusTone::Warning
                                              : FooterBar::StatusTone::Success,
                                  headline, detail, true);
}

void MainWindow::onExtractFinished(const seedarc::experimental::ExtractSummary &summary) {
    const QString targetDir = activeExtractTargetDir_;
    activeExtractTargetDir_.clear();

    const QString headline = QStringLiteral("解压完成：%1 个文件，%2 个目录（%3）")
                                 .arg(summary.files)
                                 .arg(summary.directories)
                                 .arg(formatBytes(summary.bytes));
    const QString detail =
        QStringLiteral("解压目标：%1\n文件数：%2，目录数：%3，总字节数：%4，解码帧数：%5")
            .arg(targetDir)
            .arg(summary.files)
            .arg(summary.directories)
            .arg(formatBytesDetailed(summary.bytes))
            .arg(summary.frames);

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::onForeignExtractFinished(
    const seedarc::experimental::ForeignExtractSummary &summary) {
    const QString targetDir = activeExtractTargetDir_;
    activeExtractTargetDir_.clear();
    activeForeignExtract_.reset();

    QString headline = QStringLiteral("解压完成：%1 个文件，%2 个目录（%3）")
                           .arg(summary.files)
                           .arg(summary.directories)
                           .arg(formatBytes(summary.bytes));
    if (!summary.skipped.empty()) {
        headline += QStringLiteral("，跳过 %1 个链接或特殊项").arg(summary.skipped.size());
    }
    QString detail = QStringLiteral("解压目标：%1\n文件数：%2，目录数：%3，总字节数：%4")
                         .arg(targetDir)
                         .arg(summary.files)
                         .arg(summary.directories)
                         .arg(formatBytesDetailed(summary.bytes));
    constexpr std::size_t kShownSkipped = 20;
    for (std::size_t i = 0; i < summary.skipped.size() && i < kShownSkipped; ++i) {
        detail += QStringLiteral("\n未写出：%1").arg(fromArchivePath(summary.skipped[i].path));
    }
    if (summary.skipped.size() > kShownSkipped) {
        detail +=
            QStringLiteral("\n……另有 %1 项未写出").arg(summary.skipped.size() - kShownSkipped);
    }
    for (const auto &warning : summary.warnings) {
        detail += QStringLiteral("\n提示：%1").arg(fromArchivePath(warning));
    }
    if (summary.legacy_names) {
        detail += QStringLiteral("\n未标明 Unicode 的文件名按 %1 读取")
                      .arg(QString::fromLatin1(
                          seedarc::experimental::foreign_name_encoding_label(*summary.legacy_names)
                              .data()));
    }

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::onVerifyFinished(const seedarc::experimental::VerifySummary &summary) {
    const QString headline = QStringLiteral("校验通过：全部 %1 个文件完整性一致（%2）")
                                 .arg(summary.files)
                                 .arg(formatBytes(summary.bytes));
    const QString detail =
        QStringLiteral(
            "校验通过：所有帧与文件的 CRC32C 校验均一致。\n文件数：%1，总字节数：%2，帧数：%3")
            .arg(summary.files)
            .arg(formatBytesDetailed(summary.bytes))
            .arg(summary.frames);

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::onInspectFinished(const seedarc::experimental::ArchiveDescription &description,
                                   const seedarc::experimental::ArchiveListing &listing) {
    const QString inspectPath = activeInspectPath_;
    activeInspectPath_.clear();

    browsePage_->setArchiveData(inspectPath, description, listing);
    if (!inspectPath.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(inspectPath));
    }

    const QString headline = QStringLiteral("归档已加载：%1 个文件，%2 个空目录 · Seed %3")
                                 .arg(description.files)
                                 .arg(description.empty_directories)
                                 .arg(formatSeedHex(description.recipe_seed));
    const QString detail = QStringLiteral("归档文件：%1\n规范配方：%2\n规范 Seed：%3，格式 v%4\n"
                                          "文件数：%5（空目录 %6，别名 %7），%8 代 / %9 帧\n"
                                          "原始展开大小：%10，归档大小：%11")
                               .arg(inspectPath, fromArchivePath(description.recipe),
                                    formatSeedHex(description.recipe_seed))
                               .arg(description.format_version)
                               .arg(description.files)
                               .arg(description.empty_directories)
                               .arg(description.alias_files)
                               .arg(description.generations.size())
                               .arg(description.frames)
                               .arg(formatBytesDetailed(description.expanded_bytes),
                                    formatBytesDetailed(description.archive_bytes));

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::onForeignInspectFinished(const seedarc::experimental::ForeignListing &listing,
                                          quint64 archiveBytes) {
    const QString inspectPath = activeInspectPath_;
    activeInspectPath_.clear();

    browsePage_->setForeignArchiveData(
        inspectPath, listing, archiveBytes,
        normalizedArchivePathsEqual(inspectPath, foreignNameEncodingArchive_)
            ? foreignNameEncoding_
            : seedarc::experimental::ForeignNameEncoding::automatic);
    if (!inspectPath.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(inspectPath));
    }

    QString format = QString::fromLatin1(
        seedarc::experimental::foreign_format_name(listing.layers.outer).data());
    if (listing.layers.inner) {
        format = QString::fromLatin1(
                     seedarc::experimental::foreign_format_name(*listing.layers.inner).data()) +
                 QStringLiteral(".") + format;
    }
    const QString headline = QStringLiteral("归档已加载：%1 格式，%2 项（只能整包解压）")
                                 .arg(format)
                                 .arg(listing.entries.size());
    const QString detail =
        QStringLiteral("归档文件：%1\n格式：%2（其他程序的归档）\n条目数：%3，归档大小：%4")
            .arg(inspectPath, format)
            .arg(listing.entries.size())
            .arg(formatBytesDetailed(archiveBytes));

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::forgetForeignPassword() {
    if (foreignPassword_) {
        foreignPassword_->fill(QChar(u'\0'));
    }
    foreignPassword_.reset();
    foreignPasswordArchive_.clear();
}

bool MainWindow::retryForeignWithPassword(OperationKind kind, seedarc::ErrorCode code,
                                          const QString &message) {
    const bool needed =
        message == QLatin1StringView(seedarc::experimental::foreign_password_needed);
    const bool wrong = message == QLatin1StringView(seedarc::experimental::foreign_wrong_password);
    if (closing_ || code != seedarc::ErrorCode::invalid_argument || (!needed && !wrong)) {
        return false;
    }
    QString archivePath;
    std::optional<ExtractRequest> extract;
    if (kind == OperationKind::Inspect && !activeInspectPath_.isEmpty()) {
        archivePath = activeInspectPath_;
    } else if (kind == OperationKind::Extract && activeForeignExtract_) {
        extract = activeForeignExtract_;
        archivePath = extract->archivePath;
    } else {
        return false;
    }
    activeInspectPath_.clear();
    activeExtractTargetDir_.clear();
    activeForeignExtract_.reset();
    if (kind == OperationKind::Inspect) {
        browsePage_->clearArchiveView();
    }

    // After the runner's signal has returned: the dialog runs its own event loop.
    QTimer::singleShot(
        0, this,
        [this, kind, code, message, archivePath, wrong, extract = std::move(extract)]() mutable {
            if (closing_ || runner_->isRunning()) {
                return;
            }
            QInputDialog dialog(this);
            dialog.setWindowTitle(wrong ? QStringLiteral("密码不正确")
                                        : QStringLiteral("需要密码"));
            dialog.setLabelText((wrong ? QStringLiteral("密码不正确，请重新输入「%1」的密码：")
                                       : QStringLiteral("「%1」已加密，请输入密码："))
                                    .arg(QFileInfo(archivePath).fileName()));
            dialog.setTextEchoMode(QLineEdit::Password);
            dialog.setOkButtonText(QStringLiteral("确定"));
            dialog.setCancelButtonText(QStringLiteral("取消"));
            const bool accepted = dialog.exec() == QDialog::Accepted;
            QString typed = dialog.textValue();
            dialog.setTextValue(QString());
            if (!accepted || closing_ || runner_->isRunning()) {
                typed.fill(QChar(u'\0'));
                forgetForeignPassword();
                if (!closing_) {
                    reportOperationFailure(
                        kind, code,
                        wrong ? QStringLiteral("密码不正确") : QStringLiteral("需要密码"), message);
                }
                return;
            }
            forgetForeignPassword();
            foreignPasswordArchive_ = archivePath;
            foreignPassword_ = typed;
            typed.fill(QChar(u'\0'));
            if (kind == OperationKind::Inspect) {
                browsePage_->openArchivePath(archivePath, true);
                return;
            }
            extract->password = foreignPassword_;
            activeExtractTargetDir_ = extract->targetDir;
            activeForeignExtract_ = extract;
            if (!runner_->startExtract(*extract)) {
                activeExtractTargetDir_.clear();
                activeForeignExtract_.reset();
            }
        });
    return true;
}

void MainWindow::onDescribeFinished(const QString &archivePath,
                                    const seedarc::experimental::ArchiveDescription &description) {
    const DescribeTarget target = activeDescribeTarget_;
    const QString expectedPath = activeDescribePath_;
    activeDescribeTarget_ = DescribeTarget::None;
    activeDescribePath_.clear();

    const QString normalized = QDir::toNativeSeparators(archivePath.trimmed());
    auto matchesPage = [&](const QString &pagePath) {
        return !pagePath.trimmed().isEmpty() &&
               (normalizedArchivePathsEqual(pagePath, normalized) ||
                (!expectedPath.isEmpty() && normalizedArchivePathsEqual(pagePath, expectedPath)));
    };
    if (matchesPage(appendPage_->sourceArchivePath())) {
        appendPage_->setSourceArchiveDescription(normalized, description);
    } else if (target == DescribeTarget::Append && appendPage_->sourceArchivePath().isEmpty()) {
        appendPage_->clearSourceArchiveDescription();
    }
    if (matchesPage(consolidatePage_->sourceArchivePath())) {
        consolidatePage_->setSourceArchiveDescription(normalized, description);
    } else if (target == DescribeTarget::Consolidate &&
               consolidatePage_->sourceArchivePath().isEmpty()) {
        consolidatePage_->clearSourceArchiveDescription();
    }

    if (!runner_->isRunning()) {
        const QFileInfo fi(normalized);
        const QString headline =
            QStringLiteral("已读取源归档：%1 · %2 代 / %3 个文件 · 末代 Seed %4")
                .arg(fi.fileName().isEmpty() ? normalized : fi.fileName())
                .arg(description.generations.size())
                .arg(description.files)
                .arg(formatSeedHex(description.recipe_seed));
        const QString detail =
            QStringLiteral("源归档：%1\n当前代数：%2 代，文件数：%3（空目录 %4），帧数：%5\n"
                           "末代配方：%6\n末代 Seed：%7\n"
                           "展开大小：%8，归档大小：%9")
                .arg(normalized)
                .arg(description.generations.size())
                .arg(description.files)
                .arg(description.empty_directories)
                .arg(description.frames)
                .arg(fromArchivePath(description.recipe), formatSeedHex(description.recipe_seed),
                     formatBytesDetailed(description.expanded_bytes),
                     formatBytesDetailed(description.archive_bytes));

        hasStickyFooterOutcome_ = true;
        footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false,
                                      false);
    }

    (void)drainPendingPreflight();
}

void MainWindow::onOperationCancelled(OperationKind kind) {
    if (kind == OperationKind::Pack) {
        activePackOutputPath_.clear();
    } else if (kind == OperationKind::Extract) {
        activeExtractTargetDir_.clear();
        activeForeignExtract_.reset();
    } else if (kind == OperationKind::Inspect) {
        activeInspectPath_.clear();
    } else if (kind == OperationKind::Append) {
        activeAppendOutputPath_.clear();
    } else if (kind == OperationKind::Consolidate) {
        activeConsolidateOutputPath_.clear();
    } else if (kind == OperationKind::Splice) {
        activeSpliceInputPaths_.clear();
        activeSpliceOutputPath_.clear();
    } else if (kind == OperationKind::Split) {
        activeSplitSourcePath_.clear();
        activeSplitOutputPath_.clear();
    } else if (kind == OperationKind::Remove) {
        activeRemoveSourcePath_.clear();
        activeRemoveOutputPath_.clear();
    }

    const QString opName = operationDisplayName(kind);
    const QString headline = QStringLiteral("%1已取消，未留下不完整文件。").arg(opName);
    const QString detail =
        QStringLiteral("已取消：%1已中止。目标输出未发布，临时文件已清理。").arg(opName);

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Cancelled, headline, detail, false);
}

void MainWindow::onOperationFailed(OperationKind kind, seedarc::ErrorCode code,
                                   const QString &title, const QString &message) {
    if (retryForeignWithPassword(kind, code, message)) {
        return;
    }
    if (kind == OperationKind::Pack) {
        activePackOutputPath_.clear();
    } else if (kind == OperationKind::Extract) {
        activeExtractTargetDir_.clear();
        activeForeignExtract_.reset();
    } else if (kind == OperationKind::Inspect) {
        activeInspectPath_.clear();
        browsePage_->clearArchiveView();
    } else if (kind == OperationKind::Append) {
        activeAppendOutputPath_.clear();
    } else if (kind == OperationKind::Consolidate) {
        activeConsolidateOutputPath_.clear();
    } else if (kind == OperationKind::Splice) {
        activeSpliceInputPaths_.clear();
        activeSpliceOutputPath_.clear();
    } else if (kind == OperationKind::Split) {
        activeSplitSourcePath_.clear();
        activeSplitOutputPath_.clear();
    } else if (kind == OperationKind::Remove) {
        activeRemoveSourcePath_.clear();
        activeRemoveOutputPath_.clear();
    }
    reportOperationFailure(kind, code, title, message);
}

void MainWindow::reportOperationFailure(OperationKind kind, seedarc::ErrorCode code,
                                        const QString &title, const QString &message) {
    const QString opName = operationDisplayName(kind);
    const bool showMessageInHeadline =
        !message.isEmpty() &&
        (kind == OperationKind::Splice || kind == OperationKind::Split ||
         (kind == OperationKind::Append && code == seedarc::ErrorCode::output_conflict));
    const QString headline = showMessageInHeadline
                                 ? QStringLiteral("%1失败：%2 — %3").arg(opName, title, message)
                                 : QStringLiteral("%1失败：%2").arg(opName, title);
    const QString fullDetail =
        QStringLiteral("操作：%1\n错误类型：%2\n核心库信息：%3")
            .arg(opName, title, message.isEmpty() ? QStringLiteral("（无附加信息）") : message);

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Error, headline, fullDetail, true);

    if (closing_) {
        return;
    }

    if (activeErrorDialog_ != nullptr) {
        activeErrorDialog_->close();
    }

    const QString dialogTitle = QStringLiteral("%1失败 — %2").arg(opName, title);
    const bool isUserInputWarning =
        (code == seedarc::ErrorCode::output_conflict ||
         code == seedarc::ErrorCode::invalid_argument || code == seedarc::ErrorCode::unsafe_path);
    auto *box = new QMessageBox(isUserInputWarning ? QMessageBox::Warning : QMessageBox::Critical,
                                dialogTitle, fullDetail, QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    QPushButton *okBtn = box->addButton(QStringLiteral("确定"), QMessageBox::AcceptRole);
    box->setDefaultButton(okBtn);
    box->setEscapeButton(okBtn);
    styleThemedMessageBox(box, okBtn, nullptr);
    box->setWindowModality(Qt::WindowModal);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    activeErrorDialog_ = box;
    connect(box, &QMessageBox::finished, this, [this, box](int) {
        if (activeErrorDialog_ == box) {
            activeErrorDialog_.clear();
        }
    });
    box->open();
}

void MainWindow::onPreflightCancelled(OperationKind kind) {
    const DescribeTarget describeTarget = activeDescribeTarget_;
    const QString describeExpectedPath = activeDescribePath_;
    if (kind == OperationKind::Describe) {
        activeDescribeTarget_ = DescribeTarget::None;
        activeDescribePath_.clear();
    }

    const auto *nextDescribe = std::get_if<PendingDescribeRequest>(&pendingPreflight_);
    const bool sameDescribePending = kind == OperationKind::Describe && nextDescribe != nullptr &&
                                     nextDescribe->target == describeTarget;
    if (kind == OperationKind::Describe && !sameDescribePending) {
        if (describeTarget == DescribeTarget::Append &&
            (describeExpectedPath.isEmpty() ||
             normalizedArchivePathsEqual(appendPage_->sourceArchivePath(), describeExpectedPath))) {
            appendPage_->clearSourceArchiveDescription();
        } else if (describeTarget == DescribeTarget::Consolidate &&
                   (describeExpectedPath.isEmpty() ||
                    normalizedArchivePathsEqual(consolidatePage_->sourceArchivePath(),
                                                describeExpectedPath))) {
            consolidatePage_->clearSourceArchiveDescription();
        }
    }

    if (drainPendingPreflight()) {
        return;
    }

    if (kind == OperationKind::CheckSplice) {
        splicePage_->setSpliceCheckCancelled();
        updateFooterIdleSummary(false);
    } else if (kind == OperationKind::CheckSplit) {
        if (activeSplitDialog_ != nullptr) {
            activeSplitDialog_->setCheckCancelled();
        }
        updateFooterIdleSummary(false);
    } else if (kind == OperationKind::CheckRemove) {
        if (activeRemoveDialog_ != nullptr) {
            activeRemoveDialog_->setCheckCancelled();
        }
        updateFooterIdleSummary(false);
    }
}

void MainWindow::onPreflightFailed(OperationKind kind, seedarc::ErrorCode code,
                                   const QString &title, const QString &message) {
    Q_UNUSED(code);
    const DescribeTarget describeTarget = activeDescribeTarget_;
    const QString describeExpectedPath = activeDescribePath_;
    if (kind == OperationKind::Describe) {
        activeDescribeTarget_ = DescribeTarget::None;
        activeDescribePath_.clear();
    }

    const QString errHint =
        message.isEmpty() ? title : QStringLiteral("%1：%2").arg(title, message);
    const auto *nextDescribe = std::get_if<PendingDescribeRequest>(&pendingPreflight_);
    const bool sameDescribePending = kind == OperationKind::Describe && nextDescribe != nullptr &&
                                     nextDescribe->target == describeTarget;
    if (kind == OperationKind::Describe && !sameDescribePending) {
        if (describeTarget == DescribeTarget::Append &&
            (describeExpectedPath.isEmpty() ||
             normalizedArchivePathsEqual(appendPage_->sourceArchivePath(), describeExpectedPath))) {
            appendPage_->clearSourceArchiveDescription(errHint);
        } else if (describeTarget == DescribeTarget::Consolidate &&
                   (describeExpectedPath.isEmpty() ||
                    normalizedArchivePathsEqual(consolidatePage_->sourceArchivePath(),
                                                describeExpectedPath))) {
            consolidatePage_->clearSourceArchiveDescription(errHint);
        }
    }

    if (drainPendingPreflight()) {
        return;
    }

    if (kind == OperationKind::Describe) {
        // Already surfaced to the target page above.
    } else if (kind == OperationKind::CheckSplice) {
        splicePage_->setSpliceCheckFailed(errHint);
    } else if (kind == OperationKind::CheckSplit) {
        if (activeSplitDialog_ != nullptr) {
            activeSplitDialog_->setCheckFailed(errHint);
        }
    } else if (kind == OperationKind::CheckRemove) {
        if (activeRemoveDialog_ != nullptr) {
            activeRemoveDialog_->setCheckFailed(errHint);
        }
    }

    if (!runner_->isRunning()) {
        const QString opName = operationDisplayName(kind);
        const QString headline = QStringLiteral("%1失败：%2").arg(opName, title);
        const QString fullDetail =
            QStringLiteral("操作：%1\n错误类型：%2\n核心库信息：%3")
                .arg(opName, title, message.isEmpty() ? QStringLiteral("（无附加信息）") : message);
        hasStickyFooterOutcome_ = true;
        footerBar_->setCompletedState(FooterBar::StatusTone::Error, headline, fullDetail, true,
                                      false);
    }
}

} // namespace seedarc::gui
