// SPDX-License-Identifier: GPL-3.0-or-later
#include "task_banner.hpp"

#include "motion.hpp"
#include "progress_details.hpp"
#include "theme.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kShowDelayMs = 300;
constexpr int kResultMs = 8000;
constexpr int kWidth = 460;
constexpr int kMargin = 16;
constexpr int kAboveBottom = 52; // clear of the status line
constexpr int kSteps = 1000;
constexpr int kRiseMs = 200;
constexpr int kProgressMs = 150;

} // namespace

TaskBanner::TaskBanner(QWidget *parent)
    : QFrame(parent), showTimer_(new QTimer(this)), hideTimer_(new QTimer(this)),
      rise_(new QVariantAnimation(this)) {
    setObjectName(QStringLiteral("TaskBanner"));
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(metrics::kSpace4, metrics::kSpace2, metrics::kSpace2,
                               metrics::kSpace2);
    column->setSpacing(metrics::kSpace1);
    auto *row = new QHBoxLayout();
    row->setSpacing(metrics::kSpace2);
    text_ = new QLabel(this);
    text_->setTextFormat(Qt::PlainText);
    text_->setWordWrap(true);
    percent_ = new QLabel(this);
    button_ = new QPushButton(this);
    closeButton_ = new QPushButton(QStringLiteral("关闭"), this);
    row->addWidget(text_, 1);
    detailsButton_ = new QPushButton(this);
    row->addWidget(percent_);
    row->addWidget(detailsButton_);
    row->addWidget(button_);
    row->addWidget(closeButton_);
    column->addLayout(row);
    bar_ = new QProgressBar(this);
    bar_->setTextVisible(false);
    bar_->setAccessibleName(QStringLiteral("进度"));
    column->addWidget(bar_);
    details_ = new ProgressDetails(this);
    column->addWidget(details_);
    detailsButton_->setVisible(false);
    setDetailsShown(false);
    connect(details_, &ProgressDetails::heightChanged, this, &TaskBanner::place);
    connect(detailsButton_, &QPushButton::clicked, this, [this]() {
        setDetailsShown(!detailsShown_);
        emit detailsToggled(detailsShown_);
    });

    showTimer_->setSingleShot(true);
    showTimer_->setInterval(kShowDelayMs);
    connect(showTimer_, &QTimer::timeout, this, &TaskBanner::appear);
    rise_->setStartValue(1.0);
    rise_->setEndValue(0.0);
    rise_->setEasingCurve(QEasingCurve::OutCubic);
    connect(rise_, &QVariantAnimation::valueChanged, this, &TaskBanner::place);
    hideTimer_->setSingleShot(true);
    hideTimer_->setInterval(kResultMs);
    connect(hideTimer_, &QTimer::timeout, this, [this]() {
        if (underMouse()) {
            hideTimer_->start(); // being read
        } else {
            dismiss();
        }
    });
    connect(closeButton_, &QPushButton::clicked, this, &TaskBanner::dismiss);
    connect(button_, &QPushButton::clicked, this, [this]() {
        if (state_ == State::running) {
            button_->setEnabled(false);
            text_->setText(QStringLiteral("正在取消…"));
            emit cancelRequested();
            return;
        }
        const auto action = std::exchange(action_, {});
        dismiss();
        if (action) {
            action();
        }
    });
    hide();
}

void TaskBanner::startTask(const QString &text) {
    vanish();
    hideTimer_->stop();
    action_ = {};
    state_ = State::running;
    text_->setText(text);
    percent_->clear();
    percent_->setVisible(true);
    button_->setText(QStringLiteral("取消"));
    button_->setEnabled(true);
    button_->setVisible(true);
    closeButton_->setVisible(false);
    detailsButton_->setVisible(false);
    details_->setVisible(false);
    details_->reset();
    bar_->setRange(0, 0);
    animateProgressBar(bar_, 0);
    bar_->setVisible(true);
    showTimer_->start();
}

void TaskBanner::setProgress(const QString &phase, std::uint64_t done, std::uint64_t total) {
    if (state_ != State::running) {
        return;
    }
    bar_->setAccessibleDescription(phase);
    if (total == 0) {
        bar_->setRange(0, 0);
        percent_->setText(phase);
        return;
    }
    const double share = std::min(1.0, static_cast<double>(done) / static_cast<double>(total));
    bar_->setRange(0, kSteps);
    const int value = static_cast<int>(share * kSteps);
    animateProgressBar(bar_, value, value > bar_->value() ? kProgressMs : 0);
    percent_->setText(QStringLiteral("%1 %2%").arg(phase).arg(static_cast<int>(share * 100.0)));
}

void TaskBanner::setDetails(const OperationProgress &progress) {
    if (state_ != State::running) {
        return;
    }
    details_->setProgress(progress);
    if (detailsButton_->isHidden()) {
        detailsButton_->setVisible(true);
        setDetailsShown(detailsShown_);
    }
}

void TaskBanner::setDetailsShown(bool shown) {
    detailsShown_ = shown;
    detailsButton_->setText(shown ? QStringLiteral("收起") : QStringLiteral("详细信息"));
    details_->setVisible(shown && !detailsButton_->isHidden());
    place();
}

void TaskBanner::endTask() {
    showTimer_->stop();
    if (state_ == State::running) {
        dismiss();
    }
}

void TaskBanner::showResult(const QString &text, const QString &actionName,
                            std::function<void()> action) {
    showTimer_->stop();
    state_ = State::result;
    text_->setText(text);
    percent_->setVisible(false);
    bar_->setVisible(false);
    detailsButton_->setVisible(false);
    details_->setVisible(false);
    action_ = std::move(action);
    button_->setText(actionName);
    button_->setEnabled(true);
    button_->setVisible(!actionName.isEmpty());
    closeButton_->setVisible(true);
    appear();
    hideTimer_->start();
}

void TaskBanner::appear() {
    const int duration = isVisible() || !parentWidget()->isVisible() ? 0 : animDuration(kRiseMs);
    if (duration > 0) {
        rise_->setDuration(duration);
        rise_->start();
    }
    place();
    show();
    raise();
}

void TaskBanner::vanish() {
    if (isVisible()) {
        crossfade(parentWidget(), geometry(), [this]() { hide(); });
    } else {
        hide();
    }
    rise_->stop();
}

void TaskBanner::dismiss() {
    showTimer_->stop();
    hideTimer_->stop();
    action_ = {};
    state_ = State::idle;
    vanish();
}

void TaskBanner::place() {
    const QWidget *area = parentWidget();
    const int w = std::min(kWidth, area->width() - 2 * kMargin);
    layout()->activate();
    const int h = std::max(layout()->heightForWidth(w), layout()->minimumSize().height());
    const double below =
        rise_->state() == QAbstractAnimation::Running ? rise_->currentValue().toDouble() : 0.0;
    setGeometry((area->width() - w) / 2,
                area->height() - kAboveBottom - h + qRound(below * (kAboveBottom + h)), w, h);
}

QString TaskBanner::text() const { return text_->text(); }

} // namespace seedarc::gui
