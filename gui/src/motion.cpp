// SPDX-License-Identifier: GPL-3.0-or-later
#include "motion.hpp"

#include "theme.hpp"

#include <QEasingCurve>
#include <QEvent>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>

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

constexpr int kCollapseDurationMs = 180;
constexpr int kRailSlideDurationMs = 160;
constexpr int kRailPillWidth = 3;
constexpr int kRailPillInsetY = 7;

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
// CollapsibleSection
// -----------------------------------------------------------------------------

CollapsibleSection::CollapsibleSection(QWidget *content, QWidget *parent)
    : QWidget(parent), content_(content), heightAnim_(new QVariantAnimation(this)) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    if (content_ != nullptr) {
        content_->setParent(this);
        layout->addWidget(content_);
    }

    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    heightAnim_->setEasingCurve(QEasingCurve::OutCubic);

    connect(heightAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        const int h = std::max(0, v.toInt());
        setMaximumHeight(h);
        const int start = heightAnim_->startValue().toInt();
        const int end = heightAnim_->endValue().toInt();
        if (end != start) {
            const qreal frac = static_cast<qreal>(h - start) / static_cast<qreal>(end - start);
            const qreal prog =
                expanded_ ? std::clamp(frac, 0.0, 1.0) : std::clamp(1.0 - frac, 0.0, 1.0);
            if (std::abs(prog - lastProgress_) >= 0.02) {
                lastProgress_ = prog;
                emit progressChanged(prog);
            }
        }
    });

    connect(heightAnim_, &QVariantAnimation::finished, this, [this]() {
        if (expanded_) {
            setMaximumHeight(QWIDGETSIZE_MAX);
            lastProgress_ = 1.0;
            emit progressChanged(1.0);
        } else {
            setMaximumHeight(0);
            if (content_ != nullptr) {
                content_->setVisible(false);
            }
            lastProgress_ = 0.0;
            emit progressChanged(0.0);
        }
    });

    setExpandedImmediate(false);
}

int CollapsibleSection::computeTargetHeight() const {
    if (content_ == nullptr) {
        return 0;
    }
    int w = width();
    if (w <= 0 && parentWidget() != nullptr) {
        w = parentWidget()->contentsRect().width();
    }
    if (content_->layout() != nullptr) {
        content_->layout()->activate();
    }
    if (w > 0 && content_->hasHeightForWidth()) {
        return std::max(0, content_->heightForWidth(w));
    }
    return std::max(0, content_->sizeHint().height());
}

void CollapsibleSection::setExpandedImmediate(bool expanded) {
    heightAnim_->stop();
    expanded_ = expanded;
    if (content_ != nullptr) {
        content_->setVisible(expanded);
    }
    setMaximumHeight(expanded ? QWIDGETSIZE_MAX : 0);
    lastProgress_ = expanded ? 1.0 : 0.0;
    emit progressChanged(lastProgress_);
}

void CollapsibleSection::setExpanded(bool expanded) {
    if (expanded_ == expanded && heightAnim_->state() != QAbstractAnimation::Running) {
        return;
    }
    expanded_ = expanded;

    const int dur = animDuration(kCollapseDurationMs);
    if (dur <= 0 || !isVisible()) {
        setExpandedImmediate(expanded);
        return;
    }

    const bool wasRunning = (heightAnim_->state() == QAbstractAnimation::Running);
    const int currentHeight = wasRunning ? maximumHeight() : (expanded ? 0 : height());
    heightAnim_->stop();

    if (expanded) {
        if (content_ != nullptr) {
            content_->setVisible(true);
        }
        const int targetHeight = computeTargetHeight();
        if (targetHeight <= currentHeight) {
            setExpandedImmediate(true);
            return;
        }
        setMaximumHeight(currentHeight);
        heightAnim_->setDuration(dur);
        heightAnim_->setStartValue(currentHeight);
        heightAnim_->setEndValue(targetHeight);
        heightAnim_->start();
    } else {
        if (currentHeight <= 0) {
            setExpandedImmediate(false);
            return;
        }
        setMaximumHeight(currentHeight);
        heightAnim_->setDuration(dur);
        heightAnim_->setStartValue(currentHeight);
        heightAnim_->setEndValue(0);
        heightAnim_->start();
    }
}

// -----------------------------------------------------------------------------
// AnimatedRailIndicator
// -----------------------------------------------------------------------------

AnimatedRailIndicator::AnimatedRailIndicator(QWidget *railParent)
    : QWidget(railParent), slideAnim_(new QVariantAnimation(this)),
      accentColor_(activeThemeTokens().accentFg) {
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::NoFocus);
    hide();

    if (railParent != nullptr) {
        railParent->installEventFilter(this);
    }

    slideAnim_->setEasingCurve(QEasingCurve::OutCubic);
    connect(slideAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        const QRect r = v.toRect();
        if (r.isValid()) {
            setGeometry(r);
            update();
        }
    });
    connect(slideAnim_, &QVariantAnimation::finished, this, [this]() {
        if (target_ != nullptr) {
            const QRect dest = indicatorRectFor(target_);
            if (dest.isValid() && geometry() != dest) {
                setGeometry(dest);
                update();
            }
        }
    });
}

void AnimatedRailIndicator::setAccentColor(const QColor &color) {
    accentColor_ = color;
    update();
}

QRect AnimatedRailIndicator::indicatorRectFor(const QWidget *target) const {
    if (target == nullptr || parentWidget() == nullptr) {
        return {};
    }
    const QPoint topLeft = target->mapTo(parentWidget(), QPoint(0, 0));
    const int h = std::max(14, target->height() - kRailPillInsetY * 2);
    const int y = topLeft.y() + (target->height() - h) / 2;
    return QRect(topLeft.x(), y, kRailPillWidth, h);
}

void AnimatedRailIndicator::moveToTarget(QWidget *target, bool animate) {
    target_ = target;
    if (target_ == nullptr) {
        slideAnim_->stop();
        hide();
        return;
    }

    const QRect dest = indicatorRectFor(target_);
    if (!dest.isValid() || target_->height() <= 0) {
        return;
    }

    const int dur = animate ? animDuration(kRailSlideDurationMs) : 0;
    if (dur <= 0 || !isVisible() || !geometry().isValid()) {
        slideAnim_->stop();
        setGeometry(dest);
        show();
        raise();
        update();
        return;
    }

    const QRect startRect = geometry();
    if (startRect == dest) {
        show();
        raise();
        return;
    }

    slideAnim_->stop();
    slideAnim_->setDuration(dur);
    slideAnim_->setStartValue(startRect);
    slideAnim_->setEndValue(dest);
    show();
    raise();
    slideAnim_->start();
}

void AnimatedRailIndicator::snapToCurrentTarget() {
    if (target_ != nullptr) {
        moveToTarget(target_, false);
    }
}

void AnimatedRailIndicator::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(accentColor_);
    p.drawRoundedRect(QRectF(rect()), 1.5, 1.5);
}

bool AnimatedRailIndicator::eventFilter(QObject *watched, QEvent *event) {
    if (watched == parentWidget() && event != nullptr &&
        (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest ||
         event->type() == QEvent::Show)) {
        if (slideAnim_->state() != QAbstractAnimation::Running) {
            snapToCurrentTarget();
        }
    }
    return QWidget::eventFilter(watched, event);
}

// -----------------------------------------------------------------------------
// CrossfadeOverlay
// -----------------------------------------------------------------------------

void CrossfadeOverlay::start(QStackedWidget *stack, QWidget *outgoingPage, int durationMs) {
    if (stack == nullptr || outgoingPage == nullptr || !stack->isVisible()) {
        return;
    }
    const int dur = animDuration(durationMs);
    if (dur <= 0 || stack->width() <= 0 || stack->height() <= 0) {
        return;
    }

    // Remove any in-flight overlay so rapid module clicks never pile up.
    for (CrossfadeOverlay *existing : stack->findChildren<CrossfadeOverlay *>()) {
        if (existing != nullptr) {
            if (existing->fadeAnim_ != nullptr) {
                existing->fadeAnim_->stop();
            }
            existing->hide();
            existing->deleteLater();
        }
    }

    QPixmap snapshot = outgoingPage->grab();
    if (snapshot.isNull()) {
        return;
    }

    auto *overlay = new CrossfadeOverlay(stack, std::move(snapshot), dur);
    overlay->setGeometry(stack->rect());
    overlay->show();
    overlay->raise();
}

CrossfadeOverlay::CrossfadeOverlay(QWidget *parent, QPixmap snapshot, int durationMs)
    : QWidget(parent), snapshot_(std::move(snapshot)), fadeAnim_(new QVariantAnimation(this)) {
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::NoFocus);

    fadeAnim_->setDuration(durationMs);
    fadeAnim_->setStartValue(1.0);
    fadeAnim_->setEndValue(0.0);
    fadeAnim_->setEasingCurve(QEasingCurve::OutCubic);

    connect(fadeAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        opacity_ = std::clamp(v.toReal(), 0.0, 1.0);
        update();
    });
    connect(fadeAnim_, &QVariantAnimation::finished, this, &QObject::deleteLater);
    fadeAnim_->start();
}

void CrossfadeOverlay::paintEvent(QPaintEvent *) {
    if (snapshot_.isNull() || opacity_ <= 0.001) {
        return;
    }
    QPainter p(this);
    p.setOpacity(opacity_);
    p.drawPixmap(rect(), snapshot_);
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
