// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// 压缩程度 (AXIS-001): five named levels, and below them two axes, time and size, over the same
// points. Dragging one moves the other the opposite way: faster means larger.

#include "compression_axis.hpp"

#include <QSlider>
#include <QString>
#include <QWidget>

#include <cstddef>
#include <optional>
#include <vector>

class QLabel;
class QPushButton;
class QVariantAnimation;

namespace seedarc::gui {

// A slider whose values are the points of an axis, each at its own place.
class AxisTrack final : public QSlider {
    Q_OBJECT

  public:
    AxisTrack(const QString &name, QWidget *parent);

    // Of every value, from 0 (left) to 1, never decreasing. They slide there once it is shown.
    void setPlaces(std::vector<double> places);
    // What changes next is not the user's doing: the knob slides there too.
    void glide();
    // The middle of the knob at that value, once nothing slides.
    [[nodiscard]] int xOf(int value) const;
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

  protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

  private:
    void follow(const QMouseEvent *event);
    [[nodiscard]] double placeOf(int value) const;
    [[nodiscard]] double shownPlaceOf(int value) const;
    [[nodiscard]] double shownKnob() const;

    std::vector<double> places_;
    // While sliding: where all was before, and how much of the way is done.
    QVariantAnimation *slide_ = nullptr;
    std::vector<double> before_;
    double knobBefore_ = 0;
    double done_ = 1;
};

class LevelField final : public QWidget {
    Q_OBJECT

  public:
    explicit LevelField(QWidget *parent);

    void setLevel(const QString &name); // a point of the axes; an unknown one: the default
    // Without axes always one of the five.
    [[nodiscard]] QString level() const;
    // Formats of other programs know the five levels only.
    void setAxesShown(bool shown);
    // Not adjustable: `caption` tells what counts instead.
    void setAdjustable(bool adjustable, const QString &caption = {});

    // Known sizes are shown as such; else only how they compare.
    void setEstimate(const std::optional<SizeEstimate> &estimate);
    void setEstimating(bool estimating);

  signals:
    void changed();

  private:
    QWidget *createAxis(const QString &title, const QString &left, const QString &right,
                        AxisTrack *&track, QLabel *&value);
    void choose(std::size_t index);
    void placePoints();
    void showPoint();
    [[nodiscard]] QString sizeText() const;
    [[nodiscard]] QString hintText() const;

    std::size_t index_ = 0;
    std::optional<SizeEstimate> estimate_;
    bool estimating_ = false;
    bool axesShown_ = true;
    bool adjustable_ = true;

    QLabel *caption_ = nullptr;
    QWidget *body_ = nullptr;
    std::vector<QPushButton *> names_; // of the tiers, the fastest first
    QWidget *axes_ = nullptr;
    AxisTrack *time_ = nullptr;
    AxisTrack *size_ = nullptr; // its values count from the smallest archive
    QLabel *timeValue_ = nullptr;
    QLabel *sizeValue_ = nullptr;
    QLabel *hint_ = nullptr;
};

} // namespace seedarc::gui
