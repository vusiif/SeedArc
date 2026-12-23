// SPDX-License-Identifier: GPL-3.0-or-later
#include "step_cells.hpp"

#include "path_utils.hpp"
#include "theme.hpp"

#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QStyledItemDelegate>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kPadding = 10;
constexpr int kGap = 4;
constexpr int kTick = 16;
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

// Tinted is what one sees, everything up to the current cell, or what is ticked.
class CellDelegate final : public QStyledItemDelegate {
  public:
    CellDelegate(StepCells::Kind kind, QListWidget *cells)
        : QStyledItemDelegate(cells), ticks_(kind == StepCells::Kind::ticked), cells_(cells) {}

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override {
        const ThemeTokens &tokens = activeThemeTokens();
        const bool current = index.row() == cells_->currentRow();
        const bool included = ticks_ ? isTicked(index) : index.row() <= cells_->currentRow();
        const bool outlined = ticks_ ? included || (current && cells_->hasFocus()) : current;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF cell =
            QRectF(option.rect).adjusted(0.5, 0.5, -kGap - 0.5, (ticks_ ? -kGap : 0) - 0.5);
        const bool hovered = (option.state & QStyle::State_MouseOver) != 0;
        painter->setPen(QPen(outlined ? tokens.accentFg : tokens.borderSubtle, 1));
        painter->setBrush(included  ? tokens.bgSelected
                          : hovered ? tokens.bgHover
                                    : QBrush(Qt::NoBrush));
        painter->drawRoundedRect(cell, 8, 8);
        QRectF text = cell.adjusted(kPadding, kPadding / 2.0, -kPadding, -kPadding / 2.0);
        if (ticks_) {
            const QRectF box(text.left(), cell.center().y() - kTick / 2.0, kTick, kTick);
            painter->setPen(QPen(included ? tokens.accent : tokens.textMuted, 1));
            painter->setBrush(included ? QBrush(tokens.accent) : QBrush(Qt::NoBrush));
            painter->drawRoundedRect(box, 4, 4);
            if (included) {
                makeIcon(IconKind::Check, tokens.accentText, kTick)
                    .paint(painter, box.toRect().adjusted(2, 2, -2, -2));
            }
            text.setLeft(box.right() + kPadding);
        }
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
        const int tick = ticks_ ? kTick + kPadding : 0;
        return {tick + text + 2 * kPadding + kGap + 2, cellHeight() + (ticks_ ? kGap : 0)};
    }

    // A click anywhere on the cell ticks it, or the space bar.
    bool editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &,
                     const QModelIndex &index) override {
        if (!ticks_ || !index.flags().testFlag(Qt::ItemIsEnabled)) {
            return false;
        }
        const bool clicked = event->type() == QEvent::MouseButtonRelease &&
                             static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;
        const bool pressed = event->type() == QEvent::KeyPress &&
                             static_cast<QKeyEvent *>(event)->key() == Qt::Key_Space;
        return (clicked || pressed) &&
               model->setData(index, isTicked(index) ? Qt::Unchecked : Qt::Checked,
                              Qt::CheckStateRole);
    }

  private:
    static bool isTicked(const QModelIndex &index) {
        return index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
    }
    static QString title(const QModelIndex &index) {
        return QStringLiteral("第 %1 次").arg(index.row() + 1);
    }

    bool ticks_;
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

StepCells::StepCells(Kind kind, QWidget *parent) : QListWidget(parent) {
    setObjectName(QStringLiteral("HistoryCells"));
    setFlow(QListView::LeftToRight);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setMouseTracking(true);
    setItemDelegate(new CellDelegate(kind, this));
    if (kind == Kind::upToOne) {
        setWrapping(false);
        setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFixedHeight(cellHeight() + kScrollBar + metrics::kSpace1);
    } else {
        setWrapping(true);
        setResizeMode(QListView::Adjust);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setMinimumHeight(2 * (cellHeight() + kGap) + metrics::kSpace1);
    }
}

void StepCells::setSteps(std::vector<HistoryStep> steps) {
    steps_ = std::move(steps);
    {
        const QSignalBlocker blocker(this);
        clear();
        for (std::size_t i = 0; i < steps_.size(); ++i) {
            const QString amount = QStringLiteral("%1 个文件 · %2")
                                       .arg(steps_[i].files)
                                       .arg(formatBytes(steps_[i].bytes));
            auto *cell =
                new QListWidgetItem(QStringLiteral("第 %1 次 · ").arg(i + 1) + amount, this);
            cell->setData(kRoleAmount, amount);
            if (isWrapping()) {
                cell->setCheckState(Qt::Unchecked);
            }
        }
    }
    showTimes();
}

QList<std::uint32_t> StepCells::ticked() const {
    QList<std::uint32_t> out;
    for (int i = 0; i < count(); ++i) {
        if (item(i)->checkState() == Qt::Checked) {
            out += static_cast<std::uint32_t>(i);
        }
    }
    return out;
}

void StepCells::setUtcTimes(bool utc) {
    utc_ = utc;
    showTimes();
}

void StepCells::showTimes() {
    for (int i = 0; i < count(); ++i) {
        const HistoryStep &step = steps_[static_cast<std::size_t>(i)];
        item(i)->setToolTip(step.files == 0
                                ? QStringLiteral("这次添加的文件都不在了")
                                : QStringLiteral("这批文件里最新的修改时间：%1\n"
                                                 "这是文件自己的时间，压缩包没有记下是哪天添加的")
                                      .arg(formatTimestampNs(step.latest, utc_)));
    }
}

} // namespace seedarc::gui
