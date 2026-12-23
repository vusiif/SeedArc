// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The open folder as blocks as large as its files and folders: what takes the space is seen at
// once. Another look at the file list's rows, with the same selection.

#include "theme.hpp"

#include <QRect>
#include <QRectF>
#include <QString>
#include <QWidget>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

class QItemSelectionModel;

namespace seedarc::gui {

class ArchiveBrowserModel;
class ArchiveSortProxyModel;

enum class SpaceKind : std::uint8_t { Folder, Image, Video, Audio, Document, Other };
inline constexpr std::size_t kSpaceKinds = 6;

// The same in both modes; white is written on them. `inside`: of what lies in a folder's block.
[[nodiscard]] QColor spaceColor(SpaceKind kind, bool inside = false);
[[nodiscard]] QString spaceKindName(SpaceKind kind);

class SpaceMap final : public QWidget {
    Q_OBJECT

  public:
    // Rows are those of `rows`; every selection is of whole rows, as the list makes them.
    SpaceMap(ArchiveBrowserModel *model, ArchiveSortProxyModel *rows,
             QItemSelectionModel *selection, QWidget *parent = nullptr);

    // The archive does not tell every size: what has none is among the rest, which says so.
    void setSizesMayBeMissing(bool may);

    // Which kinds have a block, for the legend. Of the last kindsChanged().
    [[nodiscard]] std::array<bool, kSpaceKinds> kinds() const { return kinds_; }

    // For tests. Null: that row has no block of its own; there is no such block.
    [[nodiscard]] QRect blockOf(int row);
    [[nodiscard]] QRect restBlock();

  signals:
    void activated(int row);
    void restActivated();                          // what has no block of its own
    void menuRequested(int row, const QPoint &at); // global
    void dragRequested();
    void kindsChanged();

  protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

  private:
    struct Inside {
        QRectF box;
        QString name; // empty: the rest of the folder
        SpaceKind kind = SpaceKind::Other;
    };
    struct Block {
        QRectF box;
        int row = -1; // the rest
        SpaceKind kind = SpaceKind::Other;
        QString name;
        QString details;
        std::vector<Inside> inside;
    };

    void forget(); // the rows changed
    void arrange();
    void fill(Block &block);
    void paintBlock(QPainter &painter, const Block &block, int index) const;
    void paintRest(QPainter &painter, const Block &block, int index) const;
    [[nodiscard]] int blockAt(const QPointF &at) const; // -1: none
    [[nodiscard]] int currentBlock() const;
    void hover(int block);
    void select(int block, Qt::KeyboardModifiers keys);
    void moveTo(int key, Qt::KeyboardModifiers keys);
    void activate(int block);
    void describeCurrent();
    [[nodiscard]] QString tip(const Block &block) const;

    ArchiveBrowserModel *model_;
    ArchiveSortProxyModel *rows_;
    QItemSelectionModel *selection_;
    std::optional<std::vector<std::uint64_t>> sizes_; // by row; empty: to be read
    double total_ = 0;
    std::vector<Block> blocks_;
    int restCount_ = 0;
    bool arranged_ = false;
    std::array<bool, kSpaceKinds> kinds_{};
    bool sizesMayBeMissing_ = false;

    int hovered_ = -1;
    int pressed_ = -1; // the left button is down on it
    QPointF pressedAt_;
    bool narrowOnRelease_ = false; // it was selected already: maybe the start of a drag
    bool atRest_ = false;          // the keys are on the rest, which is no row
    bool keyboard_ = false;
};

} // namespace seedarc::gui
