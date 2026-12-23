// SPDX-License-Identifier: GPL-3.0-or-later
#include "tile_view.hpp"

#include "archive_browser_model.hpp"
#include "preview_pane.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QEvent>
#include <QFontMetrics>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kGap = 4;     // around a tile
constexpr int kPadding = 8; // within it
constexpr int kIcon = 36;
constexpr int kSettledMs = 60;

// From the font, so that names have the same room at every text size.
struct Sizes {
    int line = QFontMetrics(uiFont()).height();
    int picture = 5 * line;
    int least = 8 * line; // the width of a cell; wider when the row leaves room
    int height = 2 * kGap + 3 * kPadding + picture + 2 * line;
};

} // namespace

class TileView::Delegate final : public QStyledItemDelegate {
  public:
    explicit Delegate(TileView *view) : QStyledItemDelegate(view), view_(view) {}

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override {
        const ThemeTokens &tokens = activeThemeTokens();
        const Sizes sizes;
        const bool selected = (option.state & QStyle::State_Selected) != 0;
        painter->save();
        painter->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QRectF tile = QRectF(option.rect).adjusted(kGap, kGap, -kGap, -kGap);
        if (selected || (option.state & QStyle::State_MouseOver) != 0) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(selected ? tokens.bgSelected : tokens.bgHover);
            painter->drawRoundedRect(tile, 10, 10);
        }
        if (view_->keyboard_ && view_->hasFocus() && view_->currentIndex() == index) {
            painter->setPen(QPen(tokens.accentFg, 1));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(tile.adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        }

        const QString name = index.data(Qt::DisplayRole).toString().section(QLatin1Char('/'), -1);
        const bool folder = index.data(ArchiveBrowserModel::RoleIsDirectory).toBool();
        const QRectF box(tile.left() + kPadding, tile.top() + kPadding, tile.width() - 2 * kPadding,
                         sizes.picture);
        if (const QImage *picture = view_->picture_(index.row()); picture != nullptr) {
            QSizeF size = QSizeF(picture->size()) / view_->devicePixelRatioF();
            if (size.width() > box.width() || size.height() > box.height()) {
                size.scale(box.size(), Qt::KeepAspectRatio);
            }
            const QRectF at(box.center() - QPointF(size.width() / 2, size.height() / 2), size);
            QPainterPath round;
            round.addRoundedRect(at, 4, 4);
            painter->setClipPath(round, Qt::IntersectClip);
            painter->drawImage(at, *picture);
            painter->setClipping(false);
        } else {
            const QRectF at(box.center() - QPointF(kIcon / 2.0, kIcon / 2.0), QSizeF(kIcon, kIcon));
            makeIcon(folder ? IconKind::Folder : fileIcon(name),
                     folder ? folderIconColor(tokens) : tokens.iconMuted, kIcon)
                .paint(painter, at.toRect());
        }

        const QRectF text(box.left(), box.bottom() + kPadding, box.width(), sizes.line);
        painter->setFont(uiFont());
        const QFontMetrics metrics(uiFont());
        const auto write = [&](const QRectF &where, const QString &words, const QColor &color) {
            painter->setPen(color);
            painter->drawText(
                where, Qt::AlignCenter | Qt::TextSingleLine,
                metrics.elidedText(words, Qt::ElideMiddle, static_cast<int>(where.width())));
        };
        write(text, name, tokens.text);
        write(text.translated(0, sizes.line),
              index.siblingAtColumn(ArchiveBrowserModel::ColumnSize).data().toString(),
              tokens.textMuted);
        painter->restore();
    }

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override {
        return view_->gridSize();
    }

  private:
    TileView *view_;
};

TileView::TileView(QAbstractItemModel *rows, QItemSelectionModel *selection,
                   std::function<const QImage *(int)> picture, QWidget *parent)
    : QListView(parent), rows_(rows), selection_(selection), picture_(std::move(picture)),
      settled_(new QTimer(this)) {
    setObjectName(QStringLiteral("FileTiles"));
    setAccessibleName(QStringLiteral("压缩包里的文件，缩略图"));
    // Not IconMode: that one places every item by itself, and lets the user move them.
    setViewMode(QListView::ListMode);
    setFlow(QListView::LeftToRight);
    setWrapping(true);
    setResizeMode(QListView::Adjust);
    setUniformItemSizes(true);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setSelectionRectVisible(true);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragOnly);
    setContextMenuPolicy(Qt::CustomContextMenu);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn); // the columns do not depend on it then
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setMouseTracking(true);
    setItemDelegate(new Delegate(this));
    settled_->setSingleShot(true);
    settled_->setInterval(kSettledMs);
    connect(settled_, &QTimer::timeout, this, &TileView::visibleRowsChanged);
    arrange();
}

void TileView::setActive(bool active) {
    if (active == (model() == rows_)) {
        return;
    }
    setModel(active ? rows_ : nullptr);
    if (active) {
        QItemSelectionModel *own = selectionModel();
        setSelectionModel(selection_);
        delete own;
        arrange();
        if (currentIndex().isValid()) {
            scrollTo(currentIndex());
        }
    }
}

int TileView::pictureSide() const {
    return static_cast<int>(std::ceil(1.5 * Sizes{}.picture * devicePixelRatioF()));
}

QList<int> TileView::visibleRows() const {
    QList<int> rows;
    if (model() != rows_) {
        return rows;
    }
    // Rows of tiles are equally high: no search for the first.
    const QSize cell = gridSize();
    const int columns = std::max(1, (viewport()->width() - 1) / std::max(1, cell.width()));
    const int first = verticalOffset() / cell.height() * columns;
    const int last = (verticalOffset() + viewport()->height()) / cell.height() * columns + columns;
    for (int row = first; row < std::min(last, rows_->rowCount()); ++row) {
        rows += row;
    }
    return rows;
}

void TileView::arrange() {
    const Sizes sizes;
    const int width = viewport()->width() - 1; // QListView wraps a row that fills it exactly
    const int columns = std::max(1, width / sizes.least);
    const QSize cell(std::max(sizes.least, width / columns), sizes.height);
    if (cell != gridSize()) {
        setGridSize(cell);
        verticalScrollBar()->setSingleStep(sizes.height / 3);
    }
}

void TileView::updateGeometries() {
    QListView::updateGeometries();
    settled_->start();
}

void TileView::scrollContentsBy(int dx, int dy) {
    QListView::scrollContentsBy(dx, dy);
    settled_->start();
}

void TileView::resizeEvent(QResizeEvent *event) {
    arrange();
    QListView::resizeEvent(event);
    settled_->start();
}

void TileView::changeEvent(QEvent *event) {
    QListView::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        arrange();
    }
}

void TileView::startDrag(Qt::DropActions) {
    ending_ = true;
    emit dragRequested();
}

void TileView::mousePressEvent(QMouseEvent *event) {
    ending_ = false;
    keyboard_ = false;
    QListView::mousePressEvent(event);
}

void TileView::mouseReleaseEvent(QMouseEvent *event) {
    if (!std::exchange(ending_, false)) { // else a click: only one tile would stay selected
        QListView::mouseReleaseEvent(event);
    }
}

void TileView::keyPressEvent(QKeyEvent *event) {
    keyboard_ = true;
    viewport()->update();
    QListView::keyPressEvent(event);
}

} // namespace seedarc::gui
