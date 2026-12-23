// SPDX-License-Identifier: GPL-3.0-or-later
#include "history_strip.hpp"

#include "path_utils.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kPadding = 10;
constexpr int kGap = 4;
constexpr int kScrollBar = 8; // its height in the style sheet
constexpr int kRoleAmount = Qt::UserRole;

QFont titleFont() {
    QFont font = uiFont();
    font.setWeight(QFont::DemiBold);
    return font;
}

int cellHeight() {
    return QFontMetrics(titleFont()).height() + QFontMetrics(uiFont()).height() + kPadding;
}

// Everything up to the chosen cell is what one sees, so all of it is tinted.
class CellDelegate final : public QStyledItemDelegate {
  public:
    explicit CellDelegate(QListWidget *cells) : QStyledItemDelegate(cells), cells_(cells) {}

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override {
        const ThemeTokens &tokens = activeThemeTokens();
        const int chosen = cells_->currentRow();
        const bool included = index.row() <= chosen;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF cell = QRectF(option.rect).adjusted(0.5, 0.5, -kGap - 0.5, -0.5);
        const bool hovered = (option.state & QStyle::State_MouseOver) != 0;
        painter->setPen(QPen(index.row() == chosen ? tokens.accentFg : tokens.borderSubtle, 1));
        painter->setBrush(included  ? tokens.bgSelected
                          : hovered ? tokens.bgHover
                                    : QBrush(Qt::NoBrush));
        painter->drawRoundedRect(cell, 8, 8);
        const QRectF text = cell.adjusted(kPadding, kPadding / 2.0, -kPadding, -kPadding / 2.0);
        painter->setFont(titleFont());
        painter->setPen(included ? tokens.text : tokens.textSecondary);
        painter->drawText(text, Qt::AlignLeft | Qt::AlignTop | Qt::TextSingleLine, title(index));
        painter->setFont(uiFont());
        painter->setPen(included ? tokens.textSecondary : tokens.textMuted);
        painter->drawText(text, Qt::AlignLeft | Qt::AlignBottom | Qt::TextSingleLine,
                          index.data(kRoleAmount).toString());
        painter->restore();
    }

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem &,
                                 const QModelIndex &index) const override {
        const int text =
            std::max(QFontMetrics(titleFont()).horizontalAdvance(title(index)),
                     QFontMetrics(uiFont()).horizontalAdvance(index.data(kRoleAmount).toString()));
        return {text + 2 * kPadding + kGap + 2, cellHeight()};
    }

  private:
    static QString title(const QModelIndex &index) {
        return QStringLiteral("第 %1 次").arg(index.row() + 1);
    }

    QListWidget *cells_;
};

} // namespace

std::vector<HistoryStep> historySteps(std::span<const seedarc::experimental::ListedFile> files) {
    std::vector<HistoryStep> steps(1);
    for (const auto &file : files) {
        if (file.generation >= steps.size()) {
            steps.resize(std::size_t{file.generation} + 1);
        }
        HistoryStep &step = steps[file.generation];
        step.latest = step.files == 0 ? file.modified : std::max(step.latest, file.modified);
        ++step.files;
        step.bytes += std::min(file.size, UINT64_MAX - step.bytes);
    }
    return steps;
}

HistoryStrip::HistoryStrip(QWidget *parent) : QFrame(parent) {
    setObjectName(QStringLiteral("HistoryStrip"));
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(metrics::kSpace4 + metrics::kSpace1, 0, metrics::kSpace4,
                               metrics::kSpace2);
    column->setSpacing(metrics::kSpace1);
    cells_ = new QListWidget(this);
    cells_->setObjectName(QStringLiteral("HistoryCells"));
    cells_->setAccessibleName(QStringLiteral("历史：第几次添加"));
    cells_->setFlow(QListView::LeftToRight);
    cells_->setWrapping(false);
    cells_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    cells_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    cells_->setSelectionMode(QAbstractItemView::SingleSelection);
    cells_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    cells_->setMouseTracking(true);
    cells_->setItemDelegate(new CellDelegate(cells_));
    cells_->setFixedHeight(cellHeight() + kScrollBar + metrics::kSpace1);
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
    steps_ = std::move(steps);
    {
        const QSignalBlocker blocker(cells_);
        cells_->clear();
        for (std::size_t i = 0; i < steps_.size(); ++i) {
            const QString amount = QStringLiteral("%1 个文件 · %2")
                                       .arg(steps_[i].files)
                                       .arg(formatBytes(steps_[i].bytes));
            auto *cell =
                new QListWidgetItem(QStringLiteral("第 %1 次 · ").arg(i + 1) + amount, cells_);
            cell->setData(kRoleAmount, amount);
        }
    }
    showTimes();
    showStep(lastStep());
}

void HistoryStrip::setUtcTimes(bool utc) {
    utc_ = utc;
    showTimes();
}

void HistoryStrip::showTimes() {
    for (int i = 0; i < cells_->count(); ++i) {
        const HistoryStep &step = steps_[static_cast<std::size_t>(i)];
        cells_->item(i)->setToolTip(
            step.files == 0 ? QStringLiteral("这次添加的文件都不在了")
                            : QStringLiteral("这批文件里最新的修改时间：%1\n"
                                             "这是文件自己的时间，压缩包没有记下是哪天添加的")
                                  .arg(formatTimestampNs(step.latest, utc_)));
    }
}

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
