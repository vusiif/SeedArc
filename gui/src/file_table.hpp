// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The file list of ArchiveView: its rows, header and mouse handling. Only archive_view.cpp uses it.

#include "archive_browser_model.hpp"
#include "preview_pane.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QAbstractItemView>
#include <QEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QHeaderView>
#include <QMouseEvent>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTableView>

#include <array>
#include <functional>
#include <utility>

namespace seedarc::gui {

inline constexpr int kRowHeight = 38;
inline constexpr int kCellPadding = 12;
inline constexpr int kFileIcon = 18;

// The file table's rows without "..": the path above the list goes up.
class EntryProxy final : public ArchiveSortProxyModel {
  public:
    using ArchiveSortProxyModel::ArchiveSortProxyModel;

    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override {
        if (role == Qt::ToolTipRole) {
            // The full name for a cut-off one; the model's own text speaks of frames.
            const auto *model = static_cast<const ArchiveBrowserModel *>(sourceModel());
            return plainToolTip(model->archivePathAt(mapToSource(index).row()));
        }
        return ArchiveSortProxyModel::data(index, role);
    }

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex &index) const override {
        const Qt::ItemFlags own = ArchiveSortProxyModel::flags(index);
        return index.isValid() ? own | Qt::ItemIsDragEnabled : own;
    }

  protected:
    [[nodiscard]] bool filterAcceptsRow(int row, const QModelIndex &) const override {
        return !static_cast<const ArchiveBrowserModel *>(sourceModel())->isParentNavAt(row);
    }
};

// Qt's own drag gives file paths at once; this one is left to the window (drag_out.hpp).
class FileTable final : public QTableView {
  public:
    FileTable(std::function<void()> dragged, QWidget *parent)
        : QTableView(parent), dragged_(std::move(dragged)) {
        setDragEnabled(true);
        setDragDropMode(QAbstractItemView::DragOnly);
    }

  protected:
    void startDrag(Qt::DropActions) override {
        ending_ = true;
        dragged_();
    }
    void mousePressEvent(QMouseEvent *event) override {
        ending_ = false;
        QTableView::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (!std::exchange(ending_, false)) { // else a click: only one row would stay selected
            QTableView::mouseReleaseEvent(event);
        }
    }

  private:
    std::function<void()> dragged_;
    bool ending_ = false; // the next release belongs to a drag
};

// The native sort arrow is black on every background; this one is a chevron beside the text.
class EntryHeader final : public QHeaderView {
  public:
    explicit EntryHeader(QWidget *parent) : QHeaderView(Qt::Horizontal, parent) {
        setSectionsClickable(true);
    }

  protected:
    void paintSection(QPainter *painter, const QRect &rect, int section) const override {
        painter->save();
        QHeaderView::paintSection(painter, rect, section);
        painter->restore();
        if (!isSortIndicatorShown() || sortIndicatorSection() != section) {
            return;
        }
        constexpr int side = 12;
        const auto header = [this, section](int role) {
            return model()->headerData(section, Qt::Horizontal, role);
        };
        const int width = fontMetrics().horizontalAdvance(header(Qt::DisplayRole).toString());
        const bool right = (header(Qt::TextAlignmentRole).toInt() & Qt::AlignRight) != 0;
        const int x = right ? rect.right() - kCellPadding - width - side - 4
                            : rect.left() + kCellPadding + width + 4;
        const qreal tip = sortIndicatorOrder() == Qt::AscendingOrder ? -2.0 : 2.0;
        const QPointF middle(x + side / 2.0, rect.center().y() + 1.0);
        const std::array points{middle + QPointF(-4, -tip), middle + QPointF(0, tip),
                                middle + QPointF(4, -tip)};
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(
            QPen(activeThemeTokens().textMuted, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPolyline(points.data(), static_cast<int>(points.size()));
        painter->restore();
    }
};

// One rounded shape for a whole row, an icon for the kind of file, no cell borders.
class RowDelegate final : public QStyledItemDelegate {
  public:
    explicit RowDelegate(QTableView *view) : QStyledItemDelegate(view), view_(view) {
        view->setMouseTracking(true);
        view->viewport()->installEventFilter(this);
        view->installEventFilter(this); // for its keys
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override {
        const ThemeTokens &tokens = activeThemeTokens();
        const bool selected = (option.state & QStyle::State_Selected) != 0;
        const bool current =
            keyboard_ && view_->hasFocus() && view_->currentIndex().row() == index.row();
        painter->save();
        painter->setClipRect(option.rect);
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF row(0.5, option.rect.top() + 1.5, view_->viewport()->width() - 1.0,
                         option.rect.height() - 3.0);
        if (selected || index.row() == hovered_) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(selected ? tokens.bgSelected : tokens.bgHover);
            painter->drawRoundedRect(row, 8, 8);
        }
        if (current) {
            painter->setPen(QPen(tokens.accentFg, 1));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(row, 8, 8);
        }

        QRect cell = option.rect.adjusted(kCellPadding, 0, -kCellPadding, 0);
        const bool name = index.column() == ArchiveBrowserModel::ColumnName;
        const QString text = index.data(Qt::DisplayRole).toString();
        if (name) {
            const bool folder = index.data(ArchiveBrowserModel::RoleIsDirectory).toBool();
            const QRect box(cell.left(), cell.center().y() - kFileIcon / 2, kFileIcon, kFileIcon);
            makeIcon(folder ? IconKind::Folder : fileIcon(text),
                     folder ? folderIconColor(tokens) : tokens.iconMuted, kFileIcon)
                .paint(painter, box);
            cell.setLeft(box.right() + kCellPadding);
        }
        painter->setFont(option.font);
        painter->setPen(name ? tokens.text : tokens.textMuted);
        const auto align = static_cast<Qt::Alignment>(index.data(Qt::TextAlignmentRole).toInt()) |
                           Qt::AlignVCenter;
        painter->drawText(cell, static_cast<int>(align) | Qt::TextSingleLine | Qt::TextDontClip,
                          option.fontMetrics.elidedText(text, Qt::ElideMiddle, cell.width()));
        painter->restore();
    }

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const override {
        const QString text = index.data(Qt::DisplayRole).toString();
        return {option.fontMetrics.horizontalAdvance(text) + 2 * kCellPadding + 2, kRowHeight};
    }

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == view_) {
            // The outline of the current row is for those who move by keys.
            if (event->type() == QEvent::KeyPress ||
                (event->type() == QEvent::FocusIn &&
                 static_cast<QFocusEvent *>(event)->reason() == Qt::TabFocusReason)) {
                keyboard_ = true;
                view_->viewport()->update();
            }
            return false;
        }
        if (event->type() == QEvent::MouseButtonPress) {
            keyboard_ = false;
        }
        int row = hovered_;
        if (event->type() == QEvent::MouseMove) {
            row = view_->rowAt(static_cast<QMouseEvent *>(event)->position().toPoint().y());
        } else if (event->type() == QEvent::Leave || event->type() == QEvent::Wheel) {
            row = -1;
        }
        if (row != hovered_) {
            hovered_ = row;
            view_->viewport()->update();
        }
        return QStyledItemDelegate::eventFilter(watched, event);
    }

  private:
    QTableView *view_;
    int hovered_ = -1;
    bool keyboard_ = false;
};

} // namespace seedarc::gui
