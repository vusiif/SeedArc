// SPDX-License-Identifier: GPL-3.0-or-later
#include "space_map.hpp"

#include "archive_browser_model.hpp"
#include "path_utils.hpp"
#include "preview_pane.hpp"
#include "space_map_layout.hpp"
#include "ui_helpers.hpp"

#include <QApplication>
#include <QContextMenuEvent>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QToolTip>

#include <algorithm>
#include <limits>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr double kGap = 1.5; // on each side of a block
constexpr double kPadding = 9;
constexpr double kNameFrom = 44;         // a narrower block has no text
constexpr QSizeF kInsideFrom(90, 44);    // room below the text for what is in a folder
constexpr QSizeF kInsideNameFrom(56, 0); // of a block in there
constexpr std::size_t kInsideMost = 24;

SpaceKind kindOf(const QString &name, bool folder) {
    if (folder) {
        return SpaceKind::Folder;
    }
    switch (fileIcon(name)) {
    case IconKind::Image:
        return SpaceKind::Image;
    case IconKind::Video:
        return SpaceKind::Video;
    case IconKind::Audio:
        return SpaceKind::Audio;
    case IconKind::Document:
        return SpaceKind::Document;
    default:
        return SpaceKind::Other;
    }
}

QFont nameFont() {
    QFont font = uiFont();
    font.setWeight(QFont::DemiBold);
    return font;
}

// From the edge of `from` to `to` in the direction of `key`; the way aside counts double.
double wayTo(const QRectF &from, const QRectF &to, int key) {
    constexpr double none = std::numeric_limits<double>::infinity();
    const bool sideways = key == Qt::Key_Left || key == Qt::Key_Right;
    const double ahead = key == Qt::Key_Left    ? from.left() - to.right()
                         : key == Qt::Key_Right ? to.left() - from.right()
                         : key == Qt::Key_Up    ? from.top() - to.bottom()
                                                : to.top() - from.bottom();
    if (ahead < -0.5) {
        return none;
    }
    const QPointF middle = from.center();
    const double aside = sideways
                             ? std::max({0.0, to.top() - middle.y(), middle.y() - to.bottom()})
                             : std::max({0.0, to.left() - middle.x(), middle.x() - to.right()});
    return std::max(0.0, ahead) + 2 * aside;
}

} // namespace

QColor spaceColor(SpaceKind kind, bool inside) {
    switch (kind) {
    case SpaceKind::Folder:
        return QColor(inside ? 0x74643e : 0x59513f);
    case SpaceKind::Image:
        return QColor(0x28694a);
    case SpaceKind::Video:
        return QColor(0x5f4696);
    case SpaceKind::Audio:
        return QColor(0x8a365c);
    case SpaceKind::Document:
        return QColor(0x2d5689);
    case SpaceKind::Other:
        break;
    }
    return QColor(0x575d6b);
}

QString spaceKindName(SpaceKind kind) {
    switch (kind) {
    case SpaceKind::Folder:
        return QStringLiteral("文件夹");
    case SpaceKind::Image:
        return QStringLiteral("图片");
    case SpaceKind::Video:
        return QStringLiteral("视频");
    case SpaceKind::Audio:
        return QStringLiteral("音频");
    case SpaceKind::Document:
        return QStringLiteral("文档");
    case SpaceKind::Other:
        break;
    }
    return QStringLiteral("其他文件");
}

SpaceMap::SpaceMap(ArchiveBrowserModel *model, ArchiveSortProxyModel *rows,
                   QItemSelectionModel *selection, QWidget *parent)
    : QWidget(parent), model_(model), rows_(rows), selection_(selection) {
    setObjectName(QStringLiteral("SpaceMap"));
    setAccessibleName(QStringLiteral("空间图，面积表示大小"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setContentsMargins(metrics::kSpace4 - 2, 0, metrics::kSpace4 - 2, metrics::kSpace2);
    connect(rows_, &QAbstractItemModel::modelReset, this, &SpaceMap::forget);
    connect(rows_, &QAbstractItemModel::layoutChanged, this, &SpaceMap::forget);
    connect(rows_, &QAbstractItemModel::rowsInserted, this, &SpaceMap::forget);
    connect(rows_, &QAbstractItemModel::rowsRemoved, this, &SpaceMap::forget);
    connect(selection_, &QItemSelectionModel::selectionChanged, this,
            qOverload<>(&QWidget::update));
    connect(selection_, &QItemSelectionModel::currentChanged, this, [this]() {
        atRest_ = false;
        describeCurrent();
        update();
    });
}

void SpaceMap::setSizesMayBeMissing(bool may) {
    sizesMayBeMissing_ = may;
    forget();
}

QRect SpaceMap::blockOf(int row) {
    arrange();
    const auto found = std::ranges::find(blocks_, row, &Block::row);
    return row < 0 || found == blocks_.end() ? QRect() : found->box.toRect();
}

QRect SpaceMap::restBlock() {
    arrange();
    const auto found = std::ranges::find(blocks_, -1, &Block::row);
    return found == blocks_.end() ? QRect() : found->box.toRect();
}

// ---- the blocks -------------------------------------------------------------------------------

void SpaceMap::forget() {
    sizes_.reset();
    arranged_ = false;
    hovered_ = pressed_ = -1;
    atRest_ = false;
    update();
}

void SpaceMap::arrange() {
    if (std::exchange(arranged_, true)) {
        return;
    }
    if (!sizes_) {
        const int count = rows_->rowCount();
        sizes_.emplace();
        sizes_->reserve(static_cast<std::size_t>(count));
        total_ = 0;
        for (int row = 0; row < count; ++row) {
            sizes_->push_back(model_->sizeAt(rows_->mapToSource(rows_->index(row, 0)).row()));
            total_ += static_cast<double>(sizes_->back());
        }
    }
    hovered_ = pressed_ = -1;
    blocks_.clear();
    std::array<bool, kSpaceKinds> kinds{};
    for (const SpaceMapBox &at : layoutSpaceMap(*sizes_, QRectF(contentsRect()))) {
        Block block;
        block.box = at.box;
        block.row = at.item;
        if (at.item >= 0) {
            fill(block);
            kinds[static_cast<std::size_t>(block.kind)] = true;
            for (const Inside &inside : block.inside) {
                if (!inside.name.isEmpty()) {
                    kinds[static_cast<std::size_t>(inside.kind)] = true;
                }
            }
        }
        blocks_.push_back(std::move(block));
    }
    const auto own = std::ranges::count_if(blocks_, [](const Block &b) { return b.row >= 0; });
    restCount_ = static_cast<int>(sizes_->size()) - static_cast<int>(own);
    if (kinds != kinds_) {
        kinds_ = kinds;
        emit kindsChanged();
    }
}

void SpaceMap::fill(Block &block) {
    const QModelIndex index = rows_->index(block.row, 0);
    const int source = rows_->mapToSource(index).row();
    const bool folder = model_->isDirectoryAt(source);
    block.name = index.data().toString();
    block.kind = kindOf(block.name, folder);
    block.details = formatBytes((*sizes_)[static_cast<std::size_t>(block.row)]);
    if (!folder) {
        return;
    }
    block.details += QStringLiteral(" · %1 个文件").arg(model_->filesBelow(source));
    const double text = QFontMetricsF(nameFont()).height() + QFontMetricsF(uiFont()).height();
    const QRectF room = block.box.adjusted(kGap + kPadding, kGap + 2 * kPadding + text,
                                           -kGap - kPadding, -kGap - kPadding);
    if (room.width() < kInsideFrom.width() || room.height() < kInsideFrom.height()) {
        return;
    }
    const std::vector<FolderChild> children = model_->largestIn(source, kInsideMost);
    std::vector<std::uint64_t> sizes;
    std::uint64_t left = (*sizes_)[static_cast<std::size_t>(block.row)];
    for (const FolderChild &child : children) {
        sizes.push_back(child.bytes);
        left -= std::min(left, child.bytes);
    }
    if (left > 0) {
        sizes.push_back(left); // of all others
    }
    for (const SpaceMapBox &at : layoutSpaceMap(sizes, room)) {
        Inside inside;
        inside.box = at.box;
        if (at.item >= 0 && static_cast<std::size_t>(at.item) < children.size()) {
            const FolderChild &child = children[static_cast<std::size_t>(at.item)];
            inside.name = child.name;
            inside.kind = kindOf(child.name, child.folder);
        }
        block.inside.push_back(std::move(inside));
    }
}

int SpaceMap::blockAt(const QPointF &at) const {
    for (std::size_t i = 0; i < blocks_.size(); ++i) {
        if (blocks_[i].box.contains(at)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int SpaceMap::currentBlock() const {
    const int row = atRest_ ? -1 : selection_->currentIndex().row();
    if (row < 0 && !atRest_) {
        return -1;
    }
    const auto found = std::ranges::find(blocks_, row, &Block::row);
    return found == blocks_.end() ? -1 : static_cast<int>(found - blocks_.begin());
}

QString SpaceMap::tip(const Block &block) const {
    if (block.row < 0) {
        return (sizesMayBeMissing_ ? QStringLiteral("%1 项太小、是空的，或者不知道大小")
                                   : QStringLiteral("%1 项太小，或者是空的"))
                   .arg(restCount_) +
               QStringLiteral("\n点一下，用列表看");
    }
    const double share =
        100.0 * static_cast<double>((*sizes_)[static_cast<std::size_t>(block.row)]) / total_;
    return block.name + QLatin1Char('\n') + block.details +
           (share < 0.1 ? QStringLiteral(" · 不到 0.1%")
                        : QStringLiteral(" · 占 %1%").arg(share, 0, 'f', 1));
}

// ---- painting ---------------------------------------------------------------------------------

void SpaceMap::paintEvent(QPaintEvent *event) {
    arrange();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    for (std::size_t i = 0; i < blocks_.size(); ++i) {
        if (!blocks_[i].box.intersects(QRectF(event->rect()))) {
            continue;
        }
        painter.save();
        if (blocks_[i].row < 0) {
            paintRest(painter, blocks_[i], static_cast<int>(i));
        } else {
            paintBlock(painter, blocks_[i], static_cast<int>(i));
        }
        painter.restore();
    }
}

void SpaceMap::paintBlock(QPainter &painter, const Block &block, int index) const {
    const ThemeTokens &tokens = activeThemeTokens();
    const QRectF box = block.box.adjusted(kGap, kGap, -kGap, -kGap);
    if (box.width() < 1 || box.height() < 1) {
        return;
    }
    const double round = std::min({6.0, box.width() / 4, box.height() / 4});
    const QColor color = spaceColor(block.kind);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(box, round, round);
    if (index == hovered_) { // lighter around the edge, so the text stays as readable
        painter.setPen(QPen(color.lighter(170), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(box.adjusted(1, 1, -1, -1), round, round);
    }

    painter.setPen(Qt::white);
    const QRectF text = box.adjusted(kPadding, kPadding, -kPadding, 0);
    const QFontMetricsF name(nameFont());
    const QFontMetricsF small(uiFont());
    constexpr int flags = Qt::AlignLeft | Qt::AlignTop | Qt::TextSingleLine;
    if (box.width() >= kNameFrom && box.height() >= name.height() + kPadding) {
        painter.setFont(nameFont());
        painter.drawText(text, flags, name.elidedText(block.name, Qt::ElideMiddle, text.width()));
        if (box.height() >= name.height() + small.height() + 1.5 * kPadding) {
            painter.setFont(uiFont());
            painter.drawText(text.translated(0, name.height()), flags,
                             small.elidedText(block.details, Qt::ElideRight, text.width()));
        }
    }
    painter.setFont(uiFont());
    for (const Inside &inside : block.inside) {
        const QRectF part = inside.box.adjusted(1, 1, -1, -1);
        if (part.width() < 1 || part.height() < 1) {
            continue;
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(inside.name.isEmpty() ? color.lighter(115)
                                               : spaceColor(inside.kind, true));
        painter.drawRoundedRect(part, 3, 3);
        if (part.width() >= kInsideNameFrom.width() && part.height() >= small.height() + 4) {
            painter.setPen(Qt::white);
            painter.drawText(part.adjusted(6, 2, -6, 0), flags,
                             small.elidedText(inside.name, Qt::ElideMiddle, part.width() - 12));
        }
    }

    painter.setBrush(Qt::NoBrush);
    if (selection_->isSelected(rows_->index(block.row, 0))) {
        painter.setPen(QPen(tokens.bgWindow, 2));
        painter.drawRoundedRect(box.adjusted(3, 3, -3, -3), round, round);
        painter.setPen(QPen(tokens.text, 3));
        painter.drawRoundedRect(box.adjusted(1, 1, -1, -1), round, round);
    }
    if (keyboard_ && hasFocus() && index == currentBlock()) {
        painter.setPen(QPen(Qt::white, 1, Qt::DashLine));
        painter.drawRoundedRect(box.adjusted(5, 5, -5, -5), round, round);
    }
}

void SpaceMap::paintRest(QPainter &painter, const Block &block, int index) const {
    const ThemeTokens &tokens = activeThemeTokens();
    const QRectF box = block.box.adjusted(kGap + 0.5, kGap + 0.5, -kGap - 0.5, -kGap - 0.5);
    const bool current = keyboard_ && hasFocus() && atRest_;
    painter.setPen(QPen(current ? tokens.accentFg : tokens.border, current ? 2 : 1, Qt::DashLine));
    painter.setBrush(index == hovered_ ? tokens.bgHover : tokens.bgWindow);
    painter.drawRoundedRect(box, 6, 6);
    const QRectF text = box.adjusted(kPadding / 2, kPadding / 2, -kPadding / 2, -kPadding / 2);
    const QFontMetricsF small(uiFont());
    const QString count =
        (blocks_.size() > 1 ? QStringLiteral("其余 %1 项") : QStringLiteral("这 %1 项"))
            .arg(restCount_);
    QString why = count + (sizesMayBeMissing_ ? QStringLiteral("太小、是空的，或者不知道大小")
                                              : QStringLiteral("太小，或者是空的"));
    why += QStringLiteral("，用列表看");
    painter.setFont(uiFont());
    painter.setPen(tokens.textSecondary);
    constexpr int flags = Qt::AlignCenter | Qt::TextWrapAnywhere;
    const auto fits = [&](const QString &words) {
        const QRectF needs = small.boundingRect(text, flags, words);
        return needs.width() <= text.width() && needs.height() <= text.height();
    };
    for (const QString &words : {why, count, QStringLiteral("…")}) {
        if (fits(words)) {
            painter.drawText(text, flags, words);
            break;
        }
    }
}

void SpaceMap::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    arranged_ = false;
}

// ---- mouse and keys ---------------------------------------------------------------------------

void SpaceMap::hover(int block) {
    if (block == hovered_) {
        return;
    }
    for (const int changed : {std::exchange(hovered_, block), block}) {
        if (changed >= 0) {
            update(blocks_[static_cast<std::size_t>(changed)].box.toAlignedRect());
        }
    }
}

void SpaceMap::select(int block, Qt::KeyboardModifiers keys) {
    const QModelIndex index = rows_->index(blocks_[static_cast<std::size_t>(block)].row, 0);
    const QItemSelectionModel::SelectionFlags how =
        (keys & Qt::ControlModifier) != 0 ? QItemSelectionModel::Toggle
        : (keys & Qt::ShiftModifier) != 0 ? QItemSelectionModel::Select // no order to go along
                                          : QItemSelectionModel::ClearAndSelect;
    selection_->setCurrentIndex(index, how | QItemSelectionModel::Rows);
}

void SpaceMap::activate(int block) {
    const int row = blocks_[static_cast<std::size_t>(block)].row;
    if (row < 0) {
        emit restActivated();
    } else {
        emit activated(row);
    }
}

void SpaceMap::mousePressEvent(QMouseEvent *event) {
    arrange();
    keyboard_ = false;
    const int block = blockAt(event->position());
    narrowOnRelease_ = false;
    pressed_ = -1;
    if (block < 0 || (event->button() != Qt::LeftButton && event->button() != Qt::RightButton)) {
        return;
    }
    const bool left = event->button() == Qt::LeftButton;
    if (left) {
        pressed_ = block;
        pressedAt_ = event->position();
    }
    const int row = blocks_[static_cast<std::size_t>(block)].row;
    if (row < 0) {
        return;
    }
    if (event->modifiers() == Qt::NoModifier && selection_->isSelected(rows_->index(row, 0))) {
        narrowOnRelease_ = left;
    } else {
        select(block, left ? event->modifiers() : Qt::NoModifier);
    }
}

void SpaceMap::mouseMoveEvent(QMouseEvent *event) {
    arrange();
    if (pressed_ < 0 || (event->buttons() & Qt::LeftButton) == 0) {
        hover(blockAt(event->position()));
        return;
    }
    const bool far =
        QLineF(pressedAt_, event->position()).length() >= QApplication::startDragDistance();
    if (far && blocks_[static_cast<std::size_t>(pressed_)].row >= 0 && selection_->hasSelection()) {
        pressed_ = -1; // the release belongs to the drag
        narrowOnRelease_ = false;
        emit dragRequested();
    }
}

void SpaceMap::mouseReleaseEvent(QMouseEvent *event) {
    const int block = std::exchange(pressed_, -1);
    if (event->button() != Qt::LeftButton || block < 0) {
        return;
    }
    if (blocks_[static_cast<std::size_t>(block)].row < 0) {
        if (blockAt(event->position()) == block) {
            emit restActivated();
        }
    } else if (std::exchange(narrowOnRelease_, false)) {
        select(block, Qt::NoModifier);
    }
}

void SpaceMap::mouseDoubleClickEvent(QMouseEvent *event) {
    arrange();
    const int block = blockAt(event->position());
    pressed_ = -1;
    narrowOnRelease_ = false;
    if (event->button() == Qt::LeftButton && block >= 0 &&
        blocks_[static_cast<std::size_t>(block)].row >= 0 && event->modifiers() == Qt::NoModifier) {
        activate(block);
    }
}

void SpaceMap::leaveEvent(QEvent *event) {
    hover(-1);
    QWidget::leaveEvent(event);
}

void SpaceMap::contextMenuEvent(QContextMenuEvent *event) {
    arrange();
    const int block = event->reason() == QContextMenuEvent::Keyboard
                          ? currentBlock()
                          : blockAt(QPointF(event->pos()));
    if (block < 0 || blocks_[static_cast<std::size_t>(block)].row < 0 ||
        !selection_->hasSelection()) {
        return;
    }
    const Block &on = blocks_[static_cast<std::size_t>(block)];
    const QPoint at = event->reason() == QContextMenuEvent::Keyboard
                          ? mapToGlobal(on.box.center().toPoint())
                          : event->globalPos();
    emit menuRequested(on.row, at);
}

void SpaceMap::moveTo(int key, Qt::KeyboardModifiers keys) {
    if (blocks_.empty()) {
        return;
    }
    const int from = currentBlock();
    int to = 0; // the largest
    if (key == Qt::Key_End) {
        to = static_cast<int>(blocks_.size()) - 1;
    } else if (key != Qt::Key_Home && from >= 0) {
        double best = std::numeric_limits<double>::infinity();
        to = from;
        for (std::size_t i = 0; i < blocks_.size(); ++i) {
            if (static_cast<int>(i) == from) {
                continue;
            }
            const double way =
                wayTo(blocks_[static_cast<std::size_t>(from)].box, blocks_[i].box, key);
            if (way < best) {
                best = way;
                to = static_cast<int>(i);
            }
        }
    }
    if (blocks_[static_cast<std::size_t>(to)].row >= 0) {
        // Ctrl takes away on a click; with the keys it adds, as Shift does.
        select(to, keys != Qt::NoModifier ? Qt::ShiftModifier : Qt::NoModifier);
        atRest_ = false; // also when that row was the current one all along
    } else {
        atRest_ = true;
    }
    describeCurrent();
    update();
}

void SpaceMap::keyPressEvent(QKeyEvent *event) {
    arrange();
    const Qt::KeyboardModifiers keys =
        event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Home:
    case Qt::Key_End:
        if ((keys & Qt::AltModifier) == 0) {
            keyboard_ = true;
            moveTo(event->key(), keys);
            return;
        }
        break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (const int block = currentBlock(); block >= 0 && keys == Qt::NoModifier) {
            activate(block);
            return;
        }
        break;
    case Qt::Key_A:
        if (keys == Qt::ControlModifier && rows_->rowCount() > 0) {
            selection_->select(
                QItemSelection(rows_->index(0, 0),
                               rows_->index(rows_->rowCount() - 1, rows_->columnCount() - 1)),
                QItemSelectionModel::ClearAndSelect);
            return;
        }
        break;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

void SpaceMap::focusInEvent(QFocusEvent *event) {
    keyboard_ = event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason;
    describeCurrent();
    update();
    QWidget::focusInEvent(event);
}

void SpaceMap::focusOutEvent(QFocusEvent *event) {
    update();
    QWidget::focusOutEvent(event);
}

// A screen reader sees one widget; it reads this whenever it changes.
void SpaceMap::describeCurrent() {
    if (!isVisible() || !arranged_) {
        return;
    }
    const int block = currentBlock();
    setAccessibleDescription(block < 0 ? QString()
                                       : tip(blocks_[static_cast<std::size_t>(block)])
                                             .replace(QLatin1Char('\n'), QStringLiteral("，")));
}

bool SpaceMap::event(QEvent *event) {
    if (event->type() == QEvent::ToolTip) {
        arrange();
        const auto *help = static_cast<QHelpEvent *>(event);
        const int block = blockAt(QPointF(help->pos()));
        if (block >= 0) {
            const Block &on = blocks_[static_cast<std::size_t>(block)];
            QToolTip::showText(help->globalPos(), plainToolTip(tip(on)), this,
                               on.box.toAlignedRect());
        } else {
            QToolTip::hideText();
        }
        return true;
    }
    return QWidget::event(event);
}

} // namespace seedarc::gui
