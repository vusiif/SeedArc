// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QPointer>
#include <QRect>
#include <QWidget>

#include <functional>

class QProgressBar;
class QScrollArea;
class QStackedWidget;
class QVariantAnimation;

namespace seedarc::gui {

// Respects Windows SPI_GETCLIENTAREAANIMATION ("Animation effects") and optional
// SEEDARC_GUI_NO_ANIMATIONS=1 env override for reduced-motion accessibility.
[[nodiscard]] bool animationsEnabled();
[[nodiscard]] int animDuration(int nominalMs);

// Smooth height-animated collapsible container with zero horizontal drift.
// While collapsed and idle, content is hidden so it cannot widen parent scroll areas;
// once expanded, maximumHeight is released to QWIDGETSIZE_MAX so dynamic child growth never clips.
class CollapsibleSection final : public QWidget {
    Q_OBJECT

  public:
    explicit CollapsibleSection(QWidget *content, QWidget *parent = nullptr);

    void setExpanded(bool expanded);
    void setExpandedImmediate(bool expanded);

  signals:
    // Emitted continuously during transitions: 0.0 (collapsed) -> 1.0 (expanded).
    void progressChanged(qreal progress);

  private:
    [[nodiscard]] int computeTargetHeight() const;

    QPointer<QWidget> content_;
    QVariantAnimation *heightAnim_ = nullptr;
    bool expanded_ = false;
    qreal lastProgress_ = 0.0;
};

// Lightweight 3px rounded vertical accent indicator pill that glides smoothly along the left
// edge of #ModRail to track the currently checked module button.
class AnimatedRailIndicator final : public QWidget {
    Q_OBJECT

  public:
    explicit AnimatedRailIndicator(QWidget *railParent);

    void setAccentColor(const QColor &color);
    void moveToTarget(QWidget *target, bool animate);
    void snapToCurrentTarget();

  protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    [[nodiscard]] QRect indicatorRectFor(const QWidget *target) const;

    QPointer<QWidget> target_;
    QVariantAnimation *slideAnim_ = nullptr;
    QColor accentColor_;
};

// Zero-overhead page transition overlay: captures a DPR-aware snapshot of the outgoing page
// and fades it out over the newly active page without attaching QGraphicsOpacityEffect to live
// QTableViews or blocking mouse input.
class CrossfadeOverlay final : public QWidget {
    Q_OBJECT

  public:
    static void start(QStackedWidget *stack, QWidget *outgoingPage, int durationMs = 130);

  protected:
    void paintEvent(QPaintEvent *event) override;

  private:
    CrossfadeOverlay(QWidget *parent, QPixmap snapshot, int durationMs);

    QPixmap snapshot_;
    QVariantAnimation *fadeAnim_ = nullptr;
    qreal opacity_ = 1.0;
};

// Makes `change` at once, while a picture of `area` (in `host`) from before it fades out on top.
// What is new can be used from the start: the picture takes no clicks and no keys.
void crossfade(QWidget *host, const QRect &area, const std::function<void()> &change,
               int durationMs = 150);

// Lets a window grow or shrink to `height`. `scroll`, which fills it, shows no scroll bar on the
// way there.
void animateHeight(QWidget *window, QScrollArea *scroll, int height);
// Its height once that is over; the present one when nothing moves.
[[nodiscard]] int finalHeight(const QWidget *window);

// Smoothly eases determinate QProgressBar values without stalling indeterminate mode or resets.
void animateProgressBar(QProgressBar *bar, int targetValue, int durationMs = 150);

} // namespace seedarc::gui
