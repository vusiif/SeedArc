// SPDX-License-Identifier: GPL-3.0-or-later
#include "motion.hpp"

#include "theme.hpp"

#include <QEasingCurve>
#include <QGuiApplication>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QScreen>
#include <QScrollArea>
#include <QVariantAnimation>

#include <algorithm>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace seedarc::gui {

namespace {

constexpr int kHeightDurationMs = 180;

const QString kFadingPicture = QStringLiteral("FadingPicture");
const QString kHeightAnimation = QStringLiteral("HeightAnimation");

class FadingPicture final : public QWidget {
  public:
    FadingPicture(QWidget *host, const QRect &area, QPixmap picture, int durationMs)
        : QWidget(host), picture_(std::move(picture)) {
        setObjectName(kFadingPicture);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(area);
        auto *fade = new QVariantAnimation(this);
        fade->setDuration(durationMs);
        fade->setStartValue(1.0);
        fade->setEndValue(0.0);
        fade->setEasingCurve(QEasingCurve::OutCubic);
        connect(fade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
            opacity_ = value.toReal();
            update();
        });
        connect(fade, &QVariantAnimation::finished, this, [this]() {
            hide();
            deleteLater();
        });
        fade->start();
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setOpacity(opacity_);
        painter.drawPixmap(0, 0, picture_);
    }

  private:
    QPixmap picture_;
    qreal opacity_ = 1.0;
};

} // namespace

bool animationsEnabled() {
    if (qEnvironmentVariableIntValue("SEEDARC_GUI_NO_ANIMATIONS") > 0) {
        return false;
    }
#ifdef _WIN32
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) != 0) {
        return enabled != FALSE;
    }
#endif
    return true;
}

int animDuration(int nominalMs) {
    if (nominalMs <= 0 || !animationsEnabled()) {
        return 0;
    }
    return nominalMs;
}

// -----------------------------------------------------------------------------
// crossfade
// -----------------------------------------------------------------------------

void crossfade(QWidget *host, const QRect &area, const std::function<void()> &change,
               int durationMs) {
    const int duration = animDuration(durationMs);
    const QRect part = area.intersected(host->rect());
    if (duration <= 0 || !host->isVisible() || part.isEmpty()) {
        change();
        return;
    }
    const qreal ratio = host->devicePixelRatioF();
    QPixmap picture((QSizeF(part.size()) * ratio).toSize());
    picture.setDevicePixelRatio(ratio);
    picture.fill(activeThemeTokens().bgWindow);
    host->render(&picture, QPoint(), part, QWidget::DrawChildren);
    // The new picture holds what was left of these.
    for (QWidget *old : host->findChildren<QWidget *>(kFadingPicture, Qt::FindDirectChildrenOnly)) {
        if (part.contains(old->geometry())) {
            delete old;
        }
    }
    change();
    auto *overlay = new FadingPicture(host, part, std::move(picture), duration);
    overlay->show();
    overlay->raise();
}

// -----------------------------------------------------------------------------
// animateHeight
// -----------------------------------------------------------------------------

int finalHeight(const QWidget *window) {
    const auto *running =
        window->findChild<QVariantAnimation *>(kHeightAnimation, Qt::FindDirectChildrenOnly);
    return running != nullptr ? running->endValue().toInt() : window->height();
}

namespace {
void resizeOnScreen(QWidget *window, int height) {
    window->resize(window->width(), height);
    if (!window->isVisible()) {
        return; // placed when it is shown
    }
    const QScreen *screenObj = window->screen();
    if (screenObj == nullptr) {
        screenObj = QGuiApplication::primaryScreen();
    }
    if (screenObj == nullptr) {
        return;
    }
    const QRect screen = screenObj->availableGeometry();
    const QRect frame = window->frameGeometry();
    if (const int below = std::min(frame.bottom() - screen.bottom(), frame.top() - screen.top());
        below > 0) {
        window->move(window->x(), window->y() - below);
    }
}
} // namespace

void animateHeight(QWidget *window, QScrollArea *scroll, int height) {
    if (finalHeight(window) == height) {
        return;
    }
    // Deleting it brings the scroll bar back.
    delete window->findChild<QVariantAnimation *>(kHeightAnimation, Qt::FindDirectChildrenOnly);
    const int duration = window->isVisible() ? animDuration(kHeightDurationMs) : 0;
    if (duration <= 0) {
        resizeOnScreen(window, height);
        return;
    }
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *animation = new QVariantAnimation(window);
    animation->setObjectName(kHeightAnimation);
    animation->setDuration(duration);
    animation->setStartValue(window->height());
    animation->setEndValue(height);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(animation, &QVariantAnimation::valueChanged, window,
                     [window](const QVariant &value) { resizeOnScreen(window, value.toInt()); });
    QObject::connect(animation, &QObject::destroyed, scroll,
                     [scroll]() { scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded); });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}

// -----------------------------------------------------------------------------
// animateProgressBar
// -----------------------------------------------------------------------------

void animateProgressBar(QProgressBar *bar, int targetValue, int durationMs) {
    if (bar == nullptr) {
        return;
    }
    constexpr const char *kAnimObjName = "_seedarc_progress_anim";
    auto *anim = bar->findChild<QVariantAnimation *>(QString::fromLatin1(kAnimObjName));

    const bool indeterminate = (bar->minimum() == 0 && bar->maximum() == 0);
    const int clamped =
        indeterminate ? targetValue : std::clamp(targetValue, bar->minimum(), bar->maximum());
    const int dur = animDuration(durationMs);

    if (indeterminate || dur <= 0 || !bar->isVisible() || clamped == bar->minimum()) {
        if (anim != nullptr) {
            anim->stop();
        }
        bar->setValue(clamped);
        return;
    }

    if (anim != nullptr) {
        anim->stop();
    }

    const int current = bar->value();
    if (current == clamped) {
        return;
    }

    if (anim == nullptr) {
        anim = new QVariantAnimation(bar);
        anim->setObjectName(QString::fromLatin1(kAnimObjName));
        anim->setEasingCurve(QEasingCurve::OutCubic);
        QObject::connect(anim, &QVariantAnimation::valueChanged, bar,
                         [bar](const QVariant &v) { bar->setValue(v.toInt()); });
    }

    anim->setDuration(dur);
    anim->setStartValue(current);
    anim->setEndValue(clamped);
    anim->start();
}

} // namespace seedarc::gui
