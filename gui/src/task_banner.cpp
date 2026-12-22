// SPDX-License-Identifier: GPL-3.0-or-later
#include "task_banner.hpp"

#include "theme.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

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

} // namespace

TaskBanner::TaskBanner(QWidget *parent)
    : QFrame(parent), showTimer_(new QTimer(this)), hideTimer_(new QTimer(this)) {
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
    row->addWidget(percent_);
    row->addWidget(button_);
    row->addWidget(closeButton_);
    column->addLayout(row);
    bar_ = new QProgressBar(this);
    bar_->setTextVisible(false);
    bar_->setAccessibleName(QStringLiteral("进度"));
    column->addWidget(bar_);

    showTimer_->setSingleShot(true);
    showTimer_->setInterval(kShowDelayMs);
    connect(showTimer_, &QTimer::timeout, this, [this]() {
        place();
        show();
        raise();
    });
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
    bar_->setRange(0, 0);
    bar_->setVisible(true);
    hide();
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
    bar_->setValue(static_cast<int>(share * kSteps));
    percent_->setText(QStringLiteral("%1 %2%").arg(phase).arg(static_cast<int>(share * 100.0)));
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
    action_ = std::move(action);
    button_->setText(actionName);
    button_->setEnabled(true);
    button_->setVisible(!actionName.isEmpty());
    closeButton_->setVisible(true);
    place();
    show();
    raise();
    hideTimer_->start();
}

void TaskBanner::dismiss() {
    showTimer_->stop();
    hideTimer_->stop();
    action_ = {};
    state_ = State::idle;
    hide();
}

void TaskBanner::place() {
    const QWidget *area = parentWidget();
    const int w = std::min(kWidth, area->width() - 2 * kMargin);
    layout()->activate();
    const int h = std::max(layout()->heightForWidth(w), layout()->minimumSize().height());
    setGeometry((area->width() - w) / 2, area->height() - kAboveBottom - h, w, h);
}

QString TaskBanner::text() const { return text_->text(); }

} // namespace seedarc::gui
