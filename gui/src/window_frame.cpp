// SPDX-License-Identifier: GPL-3.0-or-later
#include "window_frame.hpp"

#include "theme.hpp"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSize>
#include <QString>
#include <QTimer>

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

constexpr int kCaptionIcon = 11;

#ifdef _WIN32
// Whether a press on `widget` belongs to it and must not move the window.
bool takesPresses(const QWidget *widget, const QWidget *root) {
    for (const QWidget *w = widget; w != nullptr && w != root; w = w->parentWidget()) {
        if (qobject_cast<const QAbstractButton *>(w) != nullptr ||
            qobject_cast<const QLineEdit *>(w) != nullptr ||
            qobject_cast<const QComboBox *>(w) != nullptr ||
            qobject_cast<const QScrollBar *>(w) != nullptr ||
            qobject_cast<const QAbstractItemView *>(w) != nullptr) {
            return true;
        }
    }
    return false;
}
#endif

} // namespace

FramelessWindow::FramelessWindow(QWidget *parent) : QWidget(parent, Qt::Window) {
    // A plain QWidget subclass paints a style sheet background only with this.
    setAttribute(Qt::WA_StyledBackground, true);
    createCaption();
}

void FramelessWindow::createCaption() {
#ifdef _WIN32
    caption_ = new QWidget(this);
    caption_->setObjectName(QStringLiteral("AppCaption"));
    auto *row = new QHBoxLayout(caption_);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    const auto add = [this, row](const QString &name, bool close) {
        auto *button = new QPushButton(caption_);
        button->setProperty("captionButton", true);
        button->setProperty("captionClose", close);
        button->setFocusPolicy(Qt::NoFocus);
        button->setIconSize(QSize(kCaptionIcon, kCaptionIcon));
        button->setToolTip(name);
        button->setAccessibleName(name);
        row->addWidget(button);
        return button;
    };
    minimizeButton_ = add(QStringLiteral("最小化"), false);
    maximizeButton_ = add(QStringLiteral("最大化"), false);
    closeButton_ = add(QStringLiteral("关闭"), true);
    closeButton_->installEventFilter(this);
    connect(minimizeButton_, &QPushButton::clicked, this, &QWidget::showMinimized);
    connect(maximizeButton_, &QPushButton::clicked, this,
            [this]() { isMaximized() ? showNormal() : showMaximized(); });
    connect(closeButton_, &QPushButton::clicked, this, &QWidget::close);
    caption_->setFixedSize(metrics::kCaptionControlsWidth, kTitleHeight - 1);
#endif
}

void FramelessWindow::placeCaption() {
    if (caption_ != nullptr) {
        caption_->move(std::max(0, width() - caption_->width()), 0);
        caption_->raise();
    }
}

void FramelessWindow::updateCaptionIcons() {
    if (caption_ == nullptr) {
        return;
    }
    const QColor ink = activeThemeTokens().textSecondary;
    minimizeButton_->setIcon(makeIcon(IconKind::WindowMinimize, ink, kCaptionIcon));
    maximizeButton_->setIcon(makeIcon(
        isMaximized() ? IconKind::WindowRestore : IconKind::WindowMaximize, ink, kCaptionIcon));
    maximizeButton_->setToolTip(isMaximized() ? QStringLiteral("还原") : QStringLiteral("最大化"));
    closeButton_->setIcon(makeIcon(
        IconKind::Close, closeButton_->underMouse() ? QColor(Qt::white) : ink, kCaptionIcon));
}

bool FramelessWindow::eventFilter(QObject *watched, QEvent *event) {
    if (watched == closeButton_ &&
        (event->type() == QEvent::Enter || event->type() == QEvent::Leave)) {
        closeButton_->setIcon(makeIcon(
            IconKind::Close,
            event->type() == QEvent::Enter ? QColor(Qt::white) : activeThemeTokens().textSecondary,
            kCaptionIcon));
    }
    return QWidget::eventFilter(watched, event);
}

namespace {

class TitleBars final : public QObject {
  public:
    using QObject::QObject;

    bool eventFilter(QObject *watched, QEvent *event) override {
#ifdef _WIN32
        // A new theme arrives as a new style sheet.
        if (event->type() == QEvent::Show || event->type() == QEvent::StyleChange) {
            if (auto *widget = qobject_cast<QWidget *>(watched);
                widget != nullptr && widget->isWindow() && widget->isVisible()) {
                const BOOL dark = activeThemeTokens().darkMode ? TRUE : FALSE;
                constexpr DWORD kUseImmersiveDarkMode = 20;
                DwmSetWindowAttribute(reinterpret_cast<HWND>(widget->winId()),
                                      kUseImmersiveDarkMode, &dark, sizeof(dark));
            }
        }
#endif
        return QObject::eventFilter(watched, event);
    }
};

} // namespace

#ifdef _WIN32
namespace {

void forceToFront(HWND window) {
    SetForegroundWindow(window);
    if (GetForegroundWindow() == window) {
        return;
    }
    // Windows lets the process that sent the last input take the foreground; this input does
    // nothing else, the mouse does not move.
    INPUT nothing{};
    nothing.type = INPUT_MOUSE;
    SendInput(1, &nothing, sizeof(nothing));
    for (int i = 0; i < 5; ++i) { // the input takes effect a moment later
        SetForegroundWindow(window);
        if (GetForegroundWindow() == window) {
            return;
        }
        Sleep(10);
    }
    // At least to be seen: above the others, without the keyboard.
    constexpr UINT kOrderOnly = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, kOrderOnly);
    SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, kOrderOnly);
}

class FirstWindow final : public QObject {
  public:
    using QObject::QObject;

    bool eventFilter(QObject *watched, QEvent *event) override {
        auto *widget = qobject_cast<QWidget *>(watched);
        if (!done_ && event->type() == QEvent::Show && widget != nullptr && widget->isWindow()) {
            done_ = true;
            // The window itself appears only after this event.
            QTimer::singleShot(0, this, [this, window = QPointer<QWidget>(widget)]() {
                if (window != nullptr && window->isVisible()) {
                    forceToFront(reinterpret_cast<HWND>(window->winId()));
                }
                deleteLater();
            });
        }
        return false;
    }

  private:
    bool done_ = false;
};

} // namespace
#endif

void bringFirstWindowToFront([[maybe_unused]] QApplication &app) {
#ifdef _WIN32
    app.installEventFilter(new FirstWindow(&app));
#endif
}

void themeTitleBars(QApplication &app) { app.installEventFilter(new TitleBars(&app)); }

void FramelessWindow::applyFrameTheme() {
    updateCaptionIcons();
#ifdef _WIN32
    if (!isVisible()) {
        return; // showEvent comes back here; winId() would create the window too early
    }
    auto *hwnd = reinterpret_cast<HWND>(winId());
    const BOOL dark = activeThemeTokens().darkMode ? TRUE : FALSE;
    constexpr DWORD kUseImmersiveDarkMode = 20;
    DwmSetWindowAttribute(hwnd, kUseImmersiveDarkMode, &dark, sizeof(dark));
    if (!frameApplied_) {
        frameApplied_ = true;
        // The window keeps its system style (shadow, snapping, animations); WM_NCCALCSIZE below
        // only takes the title bar's room away.
        const MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(hwnd, &margins);
        constexpr DWORD kWindowCornerPreference = 33;
        constexpr DWORD kRound = 2;
        DwmSetWindowAttribute(hwnd, kWindowCornerPreference, &kRound, sizeof(kRound));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
#endif
}

void FramelessWindow::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    applyFrameTheme();
    placeCaption();
}

void FramelessWindow::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    placeCaption();
}

void FramelessWindow::changeEvent(QEvent *event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        updateCaptionIcons();
        placeCaption();
    }
}

#ifdef _WIN32
bool FramelessWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
    if (eventType != "windows_generic_MSG") {
        return QWidget::nativeEvent(eventType, message, result);
    }
    const auto *msg = static_cast<const MSG *>(message);
    if (msg->message == WM_NCCALCSIZE && msg->wParam == TRUE) {
        // The whole window is content; a maximised one reaches past the screen by its frame.
        if (IsZoomed(msg->hwnd) != FALSE) {
            RECT &area = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam)->rgrc[0];
            const UINT dpi = std::max(96U, GetDpiForWindow(msg->hwnd));
            const int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            InflateRect(&area, -(GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + pad),
                        -(GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + pad));
        }
        *result = 0;
        return true;
    }
    if (msg->message == WM_NCHITTEST) {
        const POINT screen{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
        const qreal dpr = std::max(1.0, devicePixelRatioF());
        RECT box{};
        if (IsZoomed(msg->hwnd) == FALSE && GetWindowRect(msg->hwnd, &box) != FALSE) {
            const int edge = std::max(6, static_cast<int>(std::lround(6.0 * dpr)));
            const int column = screen.x < box.left + edge     ? 0
                               : screen.x >= box.right - edge ? 2
                                                              : 1;
            const int row = screen.y < box.top + edge ? 0 : screen.y >= box.bottom - edge ? 2 : 1;
            static constexpr int kHits[3][3] = {{HTTOPLEFT, HTTOP, HTTOPRIGHT},
                                                {HTLEFT, HTNOWHERE, HTRIGHT},
                                                {HTBOTTOMLEFT, HTBOTTOM, HTBOTTOMRIGHT}};
            if (kHits[row][column] != HTNOWHERE) {
                *result = kHits[row][column];
                return true;
            }
        }
        POINT client = screen;
        if (ScreenToClient(msg->hwnd, &client) != FALSE) {
            const QPoint at(static_cast<int>(std::floor(client.x / dpr)),
                            static_cast<int>(std::floor(client.y / dpr)));
            if (rect().contains(at) && at.y() < kTitleHeight && !takesPresses(childAt(at), this)) {
                *result = HTCAPTION;
                return true;
            }
        }
    }
    return QWidget::nativeEvent(eventType, message, result);
}
#endif

} // namespace seedarc::gui
