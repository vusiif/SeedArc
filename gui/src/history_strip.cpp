// SPDX-License-Identifier: GPL-3.0-or-later
#include "history_strip.hpp"

#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <utility>

namespace seedarc::gui {

HistoryStrip::HistoryStrip(QWidget *parent) : QFrame(parent) {
    setObjectName(QStringLiteral("HistoryStrip"));
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(metrics::kSpace4 + metrics::kSpace1, 0, metrics::kSpace4,
                               metrics::kSpace2);
    column->setSpacing(metrics::kSpace1);
    cells_ = new StepCells(StepCells::Kind::upToOne, this);
    cells_->setAccessibleName(QStringLiteral("历史：第几次添加"));
    column->addWidget(cells_);
    auto *row = new QHBoxLayout();
    row->setSpacing(metrics::kSpace3);
    hint_ = new QLabel(this);
    hint_->setTextFormat(Qt::PlainText);
    hint_->setProperty("role", QStringLiteral("muted"));
    latest_ = new QPushButton(QStringLiteral("回到最新"), this);
    QSizePolicy keep = latest_->sizePolicy();
    keep.setRetainSizeWhenHidden(true); // the files below stay where they are
    latest_->setSizePolicy(keep);
    row->addWidget(hint_, 1);
    row->addWidget(latest_);
    column->addLayout(row);
    connect(cells_, &QListWidget::currentRowChanged, this, [this](int step) {
        cells_->viewport()->update(); // the tint reaches further than the two cells
        showHint();
        if (step >= 0) {
            emit stepChosen(step);
        }
    });
    connect(latest_, &QPushButton::clicked, this, [this]() {
        cells_->setFocus(); // the button goes
        cells_->setCurrentRow(lastStep());
    });
    setSteps(std::vector<HistoryStep>(1));
}

void HistoryStrip::setSteps(std::vector<HistoryStep> steps) {
    cells_->setSteps(std::move(steps));
    showStep(lastStep());
}

void HistoryStrip::setUtcTimes(bool utc) { cells_->setUtcTimes(utc); }

void HistoryStrip::applyColors() { cells_->viewport()->update(); }

void HistoryStrip::showStep(int step) {
    {
        const QSignalBlocker blocker(cells_);
        cells_->setCurrentRow(step);
    }
    cells_->scrollToItem(cells_->currentItem());
    cells_->viewport()->update();
    showHint();
}

int HistoryStrip::lastStep() const { return cells_->lastStep(); }

int HistoryStrip::step() const { return cells_->currentRow(); }

void HistoryStrip::showHint() {
    const bool past = step() < lastStep();
    latest_->setVisible(past);
    hint_->setText(
        // One line each: a label that wraps would make the window taller than its minimum.
        past ? QStringLiteral("正在看第 %1 次添加之后的样子，删除过的不在里面。回到最新才能修改。")
                   .arg(step() + 1)
        : lastStep() == 0
            ? QStringLiteral("只添加过一次。以后每添加一次，这里就多一格，可以回头看。")
            : QStringLiteral("点一格，看那次添加之后的样子。删除过的文件不会再出现。"));
}

} // namespace seedarc::gui
