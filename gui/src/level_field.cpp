// SPDX-License-Identifier: GPL-3.0-or-later
#include "level_field.hpp"

#include "path_utils.hpp"
#include "theme.hpp"

#include <QAbstractButton>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kKnob = 18;
constexpr int kLine = 4;
constexpr int kLast = static_cast<int>(kAxisPointCount) - 1;
constexpr double kWorthwhile = 0.995; // less of a gain is not worth a sentence

QString timeText(double times) {
    if (times > 0.95 && times < 1.05) {
        return QStringLiteral("和均衡一样");
    }
    if (times < 0.4) {
        return QStringLiteral("约均衡的 1/%1").arg(std::lround(1 / times));
    }
    return times < 1 ? QStringLiteral("约均衡的 %1%").arg(std::lround(times * 20) * 5)
                     : QStringLiteral("约均衡的 %1 倍").arg(times, 0, 'f', 1);
}

QString shareText(double share) {
    const double percent = share * 100;
    return QStringLiteral("%1%").arg(percent, 0, 'f', percent < 10 ? 1 : 0);
}

} // namespace

// ---- one axis -----------------------------------------------------------------------------------

AxisTrack::AxisTrack(const QString &name, QWidget *parent) : QSlider(Qt::Horizontal, parent) {
    setAccessibleName(name);
    setRange(0, kLast);
    setPageStep(1);
    setCursor(Qt::PointingHandCursor);
}

void AxisTrack::setPlaces(std::vector<double> places) {
    places_ = std::move(places);
    update();
}

int AxisTrack::xOf(int value) const {
    const double place = value >= 0 && std::cmp_less(value, places_.size())
                             ? places_[static_cast<std::size_t>(value)]
                             : 0.0;
    return kKnob / 2 + static_cast<int>(std::lround(place * (width() - kKnob)));
}

QSize AxisTrack::sizeHint() const { return {240, kKnob + 6}; }
QSize AxisTrack::minimumSizeHint() const { return {120, kKnob + 6}; }

void AxisTrack::paintEvent(QPaintEvent * /*event*/) {
    const ThemeTokens &colors = activeThemeTokens();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    const double middle = height() / 2.0;
    painter.setBrush(colors.scrollHandle);
    painter.drawRoundedRect(QRectF(0, middle - kLine / 2.0, width(), kLine), kLine / 2.0,
                            kLine / 2.0);
    painter.setBrush(colors.textMuted);
    for (int value = minimum(); value <= maximum(); ++value) {
        painter.drawRect(QRectF(xOf(value) - 1, middle - kLine, 2, 2 * kLine));
    }
    const QPointF knob(xOf(value()), middle);
    if (hasFocus()) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(colors.accentFg, 1.5));
        painter.drawEllipse(knob, kKnob / 2.0 + 1.5, kKnob / 2.0 + 1.5);
        painter.setPen(Qt::NoPen);
    }
    painter.setBrush(isEnabled() ? colors.accent : colors.textMuted);
    painter.drawEllipse(knob, kKnob / 2.0 - 0.5, kKnob / 2.0 - 0.5);
}

void AxisTrack::follow(const QMouseEvent *event) {
    const double x = event->position().x();
    int best = minimum();
    for (int value = minimum() + 1; value <= maximum(); ++value) {
        // At the same place: the later one, which for sizes is the faster one.
        if (std::abs(xOf(value) - x) <= std::abs(xOf(best) - x)) {
            best = value;
        }
    }
    setValue(best);
}

void AxisTrack::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }
    setSliderDown(true);
    follow(event);
    event->accept();
}

void AxisTrack::mouseMoveEvent(QMouseEvent *event) {
    if (isSliderDown()) {
        follow(event);
    }
    event->accept();
}

void AxisTrack::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        setSliderDown(false);
    }
    event->accept();
}

// ---- the whole field ----------------------------------------------------------------------------

LevelField::LevelField(QWidget *parent) : QWidget(parent) {
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace2);
    auto *row = new QHBoxLayout();
    row->addWidget(new QLabel(QStringLiteral("压缩程度"), this), 1);
    caption_ = new QLabel(this);
    caption_->setTextFormat(Qt::PlainText);
    caption_->setObjectName(QStringLiteral("LevelCaption"));
    caption_->hide();
    row->addWidget(caption_);
    column->addLayout(row);

    body_ = new QWidget(this);
    auto *body = new QVBoxLayout(body_);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(metrics::kSpace3);
    auto *names = new QWidget(body_);
    names->setObjectName(QStringLiteral("LevelNames"));
    names->setAttribute(Qt::WA_StyledBackground);
    auto *nameRow = new QHBoxLayout(names);
    nameRow->setContentsMargins(3, 3, 3, 3);
    nameRow->setSpacing(0);
    for (std::size_t i = 0; i < kAxisPointCount; ++i) {
        if (!isTierPoint(i)) {
            continue;
        }
        auto *button = new QPushButton(
            tierDisplayName(axisPoints()[i].name).section(QLatin1Char(' '), 0, 0), names);
        button->setProperty("segment", true);
        button->setCheckable(true);
        button->setAutoDefault(false);
        connect(button, &QPushButton::clicked, this, [this, i]() {
            choose(i);
            showPoint(); // clicking the chosen one again keeps it chosen
        });
        nameRow->addWidget(button, 1);
        names_.push_back(button);
    }
    body->addWidget(names);

    axes_ = new QWidget(body_);
    auto *axes = new QVBoxLayout(axes_);
    axes->setContentsMargins(0, 0, 0, 0);
    axes->setSpacing(metrics::kSpace2);
    axes->addWidget(createAxis(QStringLiteral("要等多久"), QStringLiteral("更快"),
                               QStringLiteral("更慢"), time_, timeValue_));
    axes->addWidget(createAxis(QStringLiteral("压缩包多大"), QStringLiteral("更小"),
                               QStringLiteral("更大"), size_, sizeValue_));
    hint_ = new QLabel(axes_);
    hint_->setTextFormat(Qt::PlainText);
    hint_->setWordWrap(true);
    hint_->setProperty("role", QStringLiteral("muted"));
    hint_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    axes->addWidget(hint_);
    body->addWidget(axes_);
    column->addWidget(body_);
    setFocusProxy(time_);

    connect(time_, &QSlider::valueChanged, this,
            [this](int value) { choose(static_cast<std::size_t>(value)); });
    connect(size_, &QSlider::valueChanged, this,
            [this](int value) { choose(static_cast<std::size_t>(kLast - value)); });
    index_ = axisIndex({});
    placePoints();
    showPoint();
}

QWidget *LevelField::createAxis(const QString &title, const QString &left, const QString &right,
                                AxisTrack *&track, QLabel *&value) {
    auto *box = new QWidget(axes_);
    auto *column = new QVBoxLayout(box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    auto *top = new QHBoxLayout();
    top->addWidget(new QLabel(title, box), 1);
    value = new QLabel(box);
    value->setTextFormat(Qt::PlainText);
    value->setProperty("role", QStringLiteral("axisValue"));
    top->addWidget(value);
    column->addLayout(top);
    track = new AxisTrack(title, box);
    column->addWidget(track);
    auto *ends = new QHBoxLayout();
    for (const QString &text : {left, right}) {
        auto *end = new QLabel(text, box);
        end->setProperty("role", QStringLiteral("muted"));
        ends->addWidget(end);
        if (ends->count() == 1) {
            ends->addStretch(1);
        }
    }
    column->addLayout(ends);
    return box;
}

void LevelField::choose(std::size_t index) {
    if (index == index_) {
        return;
    }
    index_ = index;
    showPoint();
    emit changed();
}

void LevelField::setLevel(const QString &name) { choose(axisIndex(name)); }

QString LevelField::level() const {
    const QString name = fromArchivePath(axisPoints()[index_].name);
    return axesShown_ ? name : nearestTier(name);
}

void LevelField::setAxesShown(bool shown) {
    axesShown_ = shown;
    showPoint();
}

void LevelField::setAdjustable(bool adjustable, const QString &caption) {
    adjustable_ = adjustable;
    caption_->setText(caption);
    showPoint();
}

void LevelField::setEstimate(const std::optional<SizeEstimate> &estimate) {
    if (estimate_ != estimate) {
        estimate_ = estimate;
        placePoints();
        showPoint();
    }
}

void LevelField::setEstimating(bool estimating) {
    if (estimating_ != estimating) {
        estimating_ = estimating;
        showPoint();
    }
}

// Where the points lie: time by its logarithm, or the fast ones would all be in one spot.
void LevelField::placePoints() {
    const auto &points = axisPoints();
    std::vector<double> times;
    std::vector<double> sizes;
    for (std::size_t i = 0; i < points.size(); ++i) {
        times.push_back(std::log(points[i].time));
        double size = points[i].size;
        if (estimate_) {
            // Those that cannot be told in advance go on as they do on the average.
            const std::size_t known = std::min(i, kLastSizedPoint);
            size = static_cast<double>(estimate_->bytes[known]) * size / points[known].size;
        }
        sizes.push_back(size);
    }
    const auto spread = [](std::vector<double> &values) {
        const auto [low, high] = std::ranges::minmax(values);
        for (double &value : values) {
            value = high > low ? (value - low) / (high - low) : 0.0;
        }
    };
    spread(times);
    spread(sizes);
    std::ranges::reverse(sizes);
    time_->setPlaces(std::move(times));
    size_->setPlaces(std::move(sizes));
}

QString LevelField::sizeText() const {
    if (!estimate_) {
        const double share = axisPoints()[index_].size;
        return share == 1.0 ? QStringLiteral("和均衡一样")
                            : QStringLiteral("约均衡的 %1").arg(shareText(share));
    }
    const QString bytes = formatRoughBytes(estimate_->bytes[std::min(index_, kLastSizedPoint)]);
    return (index_ > kLastSizedPoint ? QStringLiteral("不超过约 %1") : QStringLiteral("约 %1"))
        .arg(bytes);
}

QString LevelField::hintText() const {
    const auto &points = axisPoints();
    const auto sizeOf = [&](std::size_t i) {
        return estimate_ ? static_cast<double>(estimate_->bytes[i]) : points[i].size;
    };
    const std::size_t last = estimate_ ? kLastSizedPoint : points.size() - 1;
    if (estimating_) {
        return QStringLiteral("正在试压一小部分，看看压缩包会有多大…");
    }
    if (estimate_ && index_ <= last && sizeOf(last) > sizeOf(0) * kWorthwhile) {
        return QStringLiteral("这些文件大多已经压缩过，选哪档大小都差不多，选快的就好。");
    }
    for (std::size_t next = index_ + 1; next <= last; ++next) {
        if (sizeOf(next) < sizeOf(index_) * kWorthwhile) {
            const double less = sizeOf(index_) - sizeOf(next);
            const QString share = shareText(less / sizeOf(index_));
            return QStringLiteral("想再小%1，时间大约变成现在的 %2 倍。")
                .arg(estimate_ ? QStringLiteral("约 %1（%2）")
                                     .arg(formatRoughBytes(static_cast<std::uint64_t>(less)), share)
                               : QStringLiteral("约 ") + share)
                .arg(points[next].time / points[index_].time, 0, 'f', 1);
        }
    }
    return index_ + 1 == points.size()
               ? QStringLiteral("这是最小的一档，已经压缩过的照片、视频也会再压一遍。")
               : QStringLiteral("往后也许还能再小一点，要看文件内容。");
}

void LevelField::showPoint() {
    body_->setVisible(adjustable_);
    body_->setEnabled(adjustable_);
    caption_->setVisible(!adjustable_);
    axes_->setVisible(axesShown_);
    const std::size_t chosen = axesShown_ ? index_ : axisIndex(level());
    std::size_t button = 0;
    for (std::size_t i = 0; i < kAxisPointCount; ++i) {
        if (isTierPoint(i)) {
            names_[button++]->setChecked(i == chosen);
        }
    }
    const QSignalBlocker quietTime(time_);
    const QSignalBlocker quietSize(size_);
    time_->setValue(static_cast<int>(index_));
    size_->setValue(kLast - static_cast<int>(index_));
    timeValue_->setText(timeText(axisPoints()[index_].time));
    sizeValue_->setText(sizeText());
    time_->setAccessibleDescription(timeValue_->text());
    size_->setAccessibleDescription(sizeValue_->text());
    hint_->setText(hintText());
}

} // namespace seedarc::gui
