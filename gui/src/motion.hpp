// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QRect>
#include <QWidget>

#include <functional>

class QProgressBar;
class QScrollArea;

namespace seedarc::gui {

// Respects Windows SPI_GETCLIENTAREAANIMATION ("Animation effects") and optional
// SEEDARC_GUI_NO_ANIMATIONS=1 env override for reduced-motion accessibility.
[[nodiscard]] bool animationsEnabled();
[[nodiscard]] int animDuration(int nominalMs);

// Makes `change` at once, while a picture of `area` (in `host`) from before it fades out on top.
// What is new can be used from the start: the picture takes no clicks and no keys.
void crossfade(QWidget *host, const QRect &area, const std::function<void()> &change,
               int durationMs = 150);

// Lets a window grow or shrink to `height`. `scroll`, which fills it, shows no scroll bar on the
// way there. A window that would reach below the screen moves up.
void animateHeight(QWidget *window, QScrollArea *scroll, int height);
// Its height once that is over; the present one when nothing moves.
[[nodiscard]] int finalHeight(const QWidget *window);

// Smoothly eases determinate QProgressBar values without stalling indeterminate mode or resets.
void animateProgressBar(QProgressBar *bar, int targetValue, int durationMs = 150);

} // namespace seedarc::gui
