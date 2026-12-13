// SPDX-License-Identifier: GPL-3.0-or-later
#include "main_window.hpp"

#include "append_page.hpp"
#include "browse_page.hpp"
#include "consolidate_page.hpp"
#include "extract_target_dialog.hpp"
#include "motion.hpp"
#include "pack_page.hpp"
#include "settings_page.hpp"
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

constexpr int kModuleBrowse = 0;
constexpr int kModulePack = 1;
constexpr int kModuleAppend = 2;
constexpr int kModuleConsolidate = 3;
constexpr int kModuleSettings = 4;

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
    : QMainWindow(parent), runner_(new OperationRunner(this)), elapsedTimer_(new QTimer(this)) {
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
    browsePage_->setRuntimeSummary(settings_.runtime);
    browsePage_->setRecentArchives(settingsStore_.loadRecentArchives());

    selectModule(kModulePack);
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
    settingsPage_ = new SettingsPage(pageStack_);

    pageStack_->addWidget(browsePage_);      // 0
    pageStack_->addWidget(packPage_);        // 1
    pageStack_->addWidget(appendPage_);      // 2
    pageStack_->addWidget(consolidatePage_); // 3
    pageStack_->addWidget(settingsPage_);    // 4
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
    railGroup_->addButton(settingsRailBtn_, kModuleSettings);

    layout->addWidget(railBrandIcon_, 0, Qt::AlignHCenter);
    layout->addSpacing(6);
    layout->addWidget(browseRailBtn_, 0, Qt::AlignHCenter);
    layout->addWidget(packRailBtn_, 0, Qt::AlignHCenter);
    layout->addWidget(appendRailBtn_, 0, Qt::AlignHCenter);
    layout->addWidget(consolidateRailBtn_, 0, Qt::AlignHCenter);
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
    connect(settingsPage_, &SettingsPage::resetToFactoryRequested, this,
            &MainWindow::onResetToFactoryRequested);
    connect(settingsPage_, &SettingsPage::backToPackRequested, this,
            [this]() { selectModule(kModulePack); });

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

    // BrowsePage
    connect(browsePage_, &BrowsePage::inspectRequested, this, &MainWindow::onInspectRequested);
    connect(browsePage_, &BrowsePage::verifyRequested, this, &MainWindow::onVerifyRequested);
    connect(browsePage_, &BrowsePage::extractRequested, this, &MainWindow::onExtractRequested);
    connect(browsePage_, &BrowsePage::appendToArchiveRequested, this,
            &MainWindow::onAppendToArchiveRequested);
    connect(browsePage_, &BrowsePage::consolidateArchiveRequested, this,
            &MainWindow::onConsolidateArchiveRequested);
    connect(browsePage_, &BrowsePage::archiveStateChanged, this,
            [this]() { updateFooterIdleSummary(); });
    connect(browsePage_, &BrowsePage::clearRecentArchivesRequested, this, [this]() {
        settingsStore_.clearRecentArchives();
        browsePage_->setRecentArchives({});
    });
    connect(browsePage_, &BrowsePage::openSettingsRequested, this,
            [this]() { selectModule(kModuleSettings); });

    // Footer & timer
    connect(footerBar_, &FooterBar::cancelRequested, this, &MainWindow::onCancelRequested);
    connect(elapsedTimer_, &QTimer::timeout, this, &MainWindow::onElapsedTimerTick);

    // OperationRunner
    connect(runner_, &OperationRunner::runningChanged, this, &MainWindow::onRunningChanged);
    connect(runner_, &OperationRunner::progressChanged, this, &MainWindow::onProgressChanged);
    connect(runner_, &OperationRunner::expansionConfirmationRequired, this,
            &MainWindow::onExpansionConfirmationRequired);
    connect(runner_, &OperationRunner::packFinished, this, &MainWindow::onPackFinished);
    connect(runner_, &OperationRunner::appendFinished, this, &MainWindow::onAppendFinished);
    connect(runner_, &OperationRunner::consolidateFinished, this,
            &MainWindow::onConsolidateFinished);
    connect(runner_, &OperationRunner::extractFinished, this, &MainWindow::onExtractFinished);
    connect(runner_, &OperationRunner::verifyFinished, this, &MainWindow::onVerifyFinished);
    connect(runner_, &OperationRunner::inspectFinished, this, &MainWindow::onInspectFinished);
    connect(runner_, &OperationRunner::describeFinished, this, &MainWindow::onDescribeFinished);
    connect(runner_, &OperationRunner::operationCancelled, this, &MainWindow::onOperationCancelled);
    connect(runner_, &OperationRunner::operationFailed, this, &MainWindow::onOperationFailed);
}

void MainWindow::selectModule(int index) {
    const int clamped = std::clamp(index, kModuleBrowse, kModuleSettings);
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
    AppearanceConfig preview;
    preview.paletteId = paletteKey(activePalette_);
    preview.darkMode = activeDarkMode_;
    settingsPage_->setAppearanceDisplay(preview, std::nullopt);

    applyCurrentTheme();
}

void MainWindow::openArchiveInBrowse(const QString &archivePath) {
    if (closing_ || runner_->isRunning() || archivePath.trimmed().isEmpty()) {
        return;
    }
    selectModule(kModuleBrowse);
    browsePage_->openArchivePath(archivePath, true);
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (!runner_->isRunning()) {
        dismissActiveExpansionDialog();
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
        dismissActiveExpansionDialog();
        if (activeErrorDialog_ != nullptr) {
            activeErrorDialog_->close();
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
            if (IsZoomed(msg->hwnd)) {
                const UINT dpi = GetDpiForWindow(msg->hwnd);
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
            RECT winRect{};
            GetWindowRect(msg->hwnd, &winRect);

            const qreal dpr = std::max(1.0, devicePixelRatioF());
            const int border = std::max(6, static_cast<int>(std::lround(6.0 * dpr)));
            if (!IsZoomed(msg->hwnd)) {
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
            ScreenToClient(msg->hwnd, &clientPt);
            const QPoint localPos(static_cast<int>(std::floor(clientPt.x / dpr)),
                                  static_cast<int>(std::floor(clientPt.y / dpr)));
            if (localPos.y() >= 0 && localPos.y() < metrics::kTopBarMinHeight) {
                QWidget *hit = childAt(localPos);
                if (!isInteractiveCaptionChild(hit, this)) {
                    *result = HTCAPTION;
                    return true;
                }
            }
        }
    }
    return QMainWindow::nativeEvent(eventType, message, result);
}
#endif

void MainWindow::onModuleSelected(int index) {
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
    browsePage_->setRuntimeSummary(settings_.runtime);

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

void MainWindow::onResetToFactoryRequested() {
    if (closing_ || runner_->isRunning()) {
        return;
    }

    QMessageBox box(
        QMessageBox::Question, QStringLiteral("恢复出厂默认设置"),
        QStringLiteral("确认将全局默认压缩策略、运行参数与外观主题恢复为出厂默认值吗？\n\n"
                       "打包页中已手动修改的单次覆写参数将被保留。"),
        QMessageBox::NoButton, this);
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
    browsePage_->setRuntimeSummary(settings_.runtime);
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
    }

    const QString jobsText = jobRuntime.packJobs.has_value() ? QString::number(*jobRuntime.packJobs)
                                                             : QStringLiteral("auto");
    const QString memText = jobRuntime.memoryBudgetBytes.has_value()
                                ? formatCompactByteLimit(*jobRuntime.memoryBudgetBytes)
                                : QStringLiteral("按档位默认");
    const QString rightMeta = QStringLiteral("打包线程 %1 · 内存 %2").arg(jobsText, memText);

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

void MainWindow::requestArchiveDescribe(const QString &archivePath, DescribeTarget target) {
    if (closing_ || runner_->isRunning() || archivePath.trimmed().isEmpty()) {
        return;
    }
    activeDescribeTarget_ = target;
    activeDescribePath_ = archivePath;
    if (!runner_->startDescribe(archivePath)) {
        activeDescribeTarget_ = DescribeTarget::None;
        activeDescribePath_.clear();
    }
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
    selectModule(kModuleAppend);
    appendPage_->setSourceArchivePath(archivePath, true);
}

void MainWindow::onConsolidateArchiveRequested(const QString &archivePath) {
    if (closing_ || runner_->isRunning() || archivePath.trimmed().isEmpty()) {
        return;
    }
    selectModule(kModuleConsolidate);
    consolidatePage_->setSourceArchivePath(archivePath, true);
}

void MainWindow::onInspectRequested(const QString &archivePath) {
    if (closing_ || runner_->isRunning() || archivePath.isEmpty()) {
        return;
    }
    activeInspectPath_ = archivePath;
    if (!runner_->startInspect(archivePath)) {
        activeInspectPath_.clear();
    }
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
    if (!runner_->startExtract(request)) {
        activeExtractTargetDir_.clear();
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
    if (running) {
        hasStickyFooterOutcome_ = false;
        operationClock_.start();
        elapsedTimer_->start();
        const OperationKind op = runner_->currentOperation();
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
    packPage_->showPackResult(activePackOutputPath_, summary);
    if (!activePackOutputPath_.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(activePackOutputPath_));
    }

    const QString ratioText = formatRatioPercent(summary.archive_bytes, summary.input_bytes, 2);
    const QString seedText = formatSeedHex(summary.recipe_seed);
    const QString recipeText = fromArchivePath(summary.recipe);

    QString workersText = QStringLiteral("%1 个工作线程").arg(summary.jobs.workers);
    if (summary.jobs.automatic && !summary.jobs.limited_by.empty()) {
        workersText.append(
            QStringLiteral("（自动，受限于 %1）").arg(fromArchivePath(summary.jobs.limited_by)));
    }

    const QString headline = QStringLiteral("压缩完成：%1 个文件 · 归档 %2（%3）· Seed %4")
                                 .arg(summary.files)
                                 .arg(formatBytes(summary.archive_bytes), ratioText, seedText);
    const QString detail =
        QStringLiteral(
            "输出归档：%1\n规范配方：%2\n规范 Seed：%3\n文件数：%4，空目录：%5，帧数：%6\n"
            "输入大小：%7 → 归档大小：%8（压缩比 %9）\n工作线程：%10")
            .arg(activePackOutputPath_, recipeText, seedText)
            .arg(summary.files)
            .arg(summary.empty_directories)
            .arg(summary.frames)
            .arg(formatBytesDetailed(summary.input_bytes),
                 formatBytesDetailed(summary.archive_bytes), ratioText, workersText);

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

void MainWindow::onExtractFinished(const seedarc::experimental::ExtractSummary &summary) {
    const QString headline = QStringLiteral("解压完成：%1 个文件，%2 个目录（%3）")
                                 .arg(summary.files)
                                 .arg(summary.directories)
                                 .arg(formatBytes(summary.bytes));
    const QString detail =
        QStringLiteral("解压目标：%1\n文件数：%2，目录数：%3，总字节数：%4，解码帧数：%5")
            .arg(activeExtractTargetDir_)
            .arg(summary.files)
            .arg(summary.directories)
            .arg(formatBytesDetailed(summary.bytes))
            .arg(summary.frames);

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
    browsePage_->setArchiveData(activeInspectPath_, description, listing);
    if (!activeInspectPath_.isEmpty()) {
        browsePage_->setRecentArchives(settingsStore_.recordRecentArchive(activeInspectPath_));
    }

    const QString headline = QStringLiteral("归档已加载：%1 个文件，%2 个空目录 · Seed %3")
                                 .arg(description.files)
                                 .arg(description.empty_directories)
                                 .arg(formatSeedHex(description.recipe_seed));
    const QString detail = QStringLiteral("归档文件：%1\n规范配方：%2\n规范 Seed：%3，格式 v%4\n"
                                          "文件数：%5（空目录 %6，别名 %7），%8 代 / %9 帧\n"
                                          "原始展开大小：%10，归档大小：%11")
                               .arg(activeInspectPath_, fromArchivePath(description.recipe),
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

    const QFileInfo fi(normalized);
    const QString headline = QStringLiteral("已读取源归档：%1 · %2 代 / %3 个文件 · 末代 Seed %4")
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
    footerBar_->setCompletedState(FooterBar::StatusTone::Success, headline, detail, false);
}

void MainWindow::onOperationCancelled(OperationKind kind) {
    if (kind == OperationKind::Describe) {
        const DescribeTarget target = activeDescribeTarget_;
        const QString expectedPath = activeDescribePath_;
        activeDescribeTarget_ = DescribeTarget::None;
        activeDescribePath_.clear();
        if (target == DescribeTarget::Append &&
            (expectedPath.isEmpty() ||
             normalizedArchivePathsEqual(appendPage_->sourceArchivePath(), expectedPath))) {
            appendPage_->clearSourceArchiveDescription();
        } else if (target == DescribeTarget::Consolidate &&
                   (expectedPath.isEmpty() ||
                    normalizedArchivePathsEqual(consolidatePage_->sourceArchivePath(),
                                                expectedPath))) {
            consolidatePage_->clearSourceArchiveDescription();
        }
    } else if (kind == OperationKind::Append) {
        activeAppendOutputPath_.clear();
    } else if (kind == OperationKind::Consolidate) {
        activeConsolidateOutputPath_.clear();
    }

    const QString opName = operationDisplayName(kind);
    const QString headline = QStringLiteral("%1已取消，未留下不完整文件。").arg(opName);
    const QString detail =
        QStringLiteral("已取消：%1已中止。目标输出未发布，临时文件已清理。").arg(opName);

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Warning, headline, detail, false);
}

void MainWindow::onOperationFailed(OperationKind kind, seedarc::ErrorCode code,
                                   const QString &title, const QString &message) {
    if (kind == OperationKind::Inspect) {
        browsePage_->clearArchiveView();
    } else if (kind == OperationKind::Describe) {
        const QString errHint =
            message.isEmpty() ? title : QStringLiteral("%1：%2").arg(title, message);
        const DescribeTarget target = activeDescribeTarget_;
        const QString expectedPath = activeDescribePath_;
        activeDescribeTarget_ = DescribeTarget::None;
        activeDescribePath_.clear();
        if (target == DescribeTarget::Append &&
            (expectedPath.isEmpty() ||
             normalizedArchivePathsEqual(appendPage_->sourceArchivePath(), expectedPath))) {
            appendPage_->clearSourceArchiveDescription(errHint);
        } else if (target == DescribeTarget::Consolidate &&
                   (expectedPath.isEmpty() ||
                    normalizedArchivePathsEqual(consolidatePage_->sourceArchivePath(),
                                                expectedPath))) {
            consolidatePage_->clearSourceArchiveDescription(errHint);
        }
    } else if (kind == OperationKind::Append) {
        activeAppendOutputPath_.clear();
    } else if (kind == OperationKind::Consolidate) {
        activeConsolidateOutputPath_.clear();
    }

    const QString opName = operationDisplayName(kind);
    const QString headline = (kind == OperationKind::Append &&
                              code == seedarc::ErrorCode::output_conflict && !message.isEmpty())
                                 ? QStringLiteral("%1失败：%2 — %3").arg(opName, title, message)
                                 : QStringLiteral("%1失败：%2").arg(opName, title);
    const QString fullDetail =
        QStringLiteral("操作：%1\n错误类型：%2\n核心库信息：%3")
            .arg(opName, title, message.isEmpty() ? QStringLiteral("（无附加信息）") : message);

    hasStickyFooterOutcome_ = true;
    footerBar_->setCompletedState(FooterBar::StatusTone::Error, headline, fullDetail, true);

    if (closing_ || kind == OperationKind::Describe) {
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

} // namespace seedarc::gui
