// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The open folder as tiles: a small picture for what is an image, an icon for everything else.
// Another look at the file list's rows, with the same selection.

#include <QImage>
#include <QListView>
#include <QString>

#include <functional>

class QItemSelectionModel;
class QTimer;

namespace seedarc::gui {

class TileView final : public QListView {
    Q_OBJECT

  public:
    // `picture`: the image for a row of `rows`, or null.
    TileView(QAbstractItemModel *rows, QItemSelectionModel *selection,
             std::function<const QImage *(int)> picture, QWidget *parent = nullptr);

    // Only then it follows the rows: laying out a large folder nobody sees takes time.
    void setActive(bool active);

    // How large a picture can get, in real pixels.
    [[nodiscard]] int pictureSide() const;
    // Rows on screen, from the top.
    [[nodiscard]] QList<int> visibleRows() const;

  signals:
    void visibleRowsChanged(); // shortly after it settles
    void dragRequested();

  protected:
    void updateGeometries() override;
    void scrollContentsBy(int dx, int dy) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void startDrag(Qt::DropActions actions) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

  private:
    class Delegate;

    void arrange();

    QAbstractItemModel *rows_;
    QItemSelectionModel *selection_;
    std::function<const QImage *(int)> picture_;
    QTimer *settled_;
    bool keyboard_ = false;
    bool ending_ = false; // the next release belongs to a drag
};

} // namespace seedarc::gui
