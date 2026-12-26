// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// An open archive in the new window: the few actions on top, the path, the files, a status line.

#include "archive_browser_model.hpp"
#include "foreign_listing.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"

#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <cstdint>
#include <optional>
#include <vector>

class QAction;
class QComboBox;
class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QStackedWidget;
class QTableView;
class QTimer;

namespace seedarc::gui {

class ArchiveBrowserModel;
class ArchiveSortProxyModel;
class HistoryStrip;
class PreviewPane;
class SpaceMap;
class ThumbnailLoader;
class TileView;

class ArchiveView final : public QWidget {
    Q_OBJECT

  public:
    explicit ArchiveView(QWidget *parent = nullptr);

    void showArchive(const QString &archivePath, seedarc::experimental::ArchiveListing listing);
    // `chosen`: the name encoding this listing was asked for with.
    void showForeign(const QString &archivePath, const ForeignView &view,
                     const std::optional<seedarc::experimental::ForeignNameEncoding> &guessed,
                     seedarc::experimental::ForeignNameEncoding chosen);
    void clear();
    // Of an archive inside others: their names, the outermost first, and the outermost one's path.
    // Comes before showArchive() or showForeign(). Such an archive is not changed here.
    void setOuter(const QStringList &names, const QString &outermostPath);
    [[nodiscard]] seedarc::experimental::ArchiveListing listing() const;

    // While an operation runs: looking around stays possible, starting another does not.
    void setRunning(bool running);
    void setUtcTimes(bool utc);
    void applyColors();
    void setPreviewShown(bool shown);
    void setHistoryShown(bool shown); // of an own archive; hiding it goes back to the latest
    // Search results are always a list; this counts again when the search is over.
    void setFileView(FileView view);
    // Where the tiles get their pictures from. Outlives this view's use of it.
    void setThumbnails(ThumbnailLoader *thumbnails);
    [[nodiscard]] PreviewPane *preview() const { return preview_; }
    void refreshPreview(); // asks for the content once more

    // Archive paths of the selected rows; a folder stands for everything in it.
    [[nodiscard]] QStringList selectedPaths() const;
    // The archive is shown as it was after an earlier addition, so it cannot be changed now.
    [[nodiscard]] bool isPast() const { return latest_.has_value(); }
    [[nodiscard]] bool isHistoryArchive() const { return historyArchive_; }
    [[nodiscard]] int step() const; // which addition, from 0
    // What to extract for `chosen` rows (none: everything). In the past every file by itself: a
    // folder would bring along what was added later.
    [[nodiscard]] QStringList pathsToExtract(const QStringList &chosen) const;
    // Where files dropped now belong: the folder shown, or the top for search results.
    [[nodiscard]] QString currentFolder() const;
    void showFolder(const QString &path); // stays where it is when there is no such folder
    void showItem(const QString &path);   // selects it in its folder
    void setUndoable(bool undoable);
    [[nodiscard]] std::vector<SubtreeItem> selectedItems() const;

  signals:
    void homeRequested();
    void extractRequested(const QStringList &paths);   // next to the archive; empty: everything
    void extractToRequested(const QStringList &paths); // asks where to
    void openRequested(const QString &path);           // a file
    void openOutsideRequested(const QString &path);    // an archive, with its default program
    void outerRequested(int level);                    // back to that one of setOuter()
    void dragRequested(); // of the selected rows, with the mouse button still down
    void addFilesRequested();
    void addFolderRequested();
    void removeRequested(const QStringList &paths);
    void undoRequested();
    void previewToggled(bool shown);
    void historyToggled(bool shown);
    void fileViewChosen(seedarc::gui::FileView view);
    void verifyRequested();
    void infoRequested();
    void consolidateRequested();
    void spliceRequested();
    void splitRequested();
    void settingsRequested();
    void nameEncodingChosen(seedarc::experimental::ForeignNameEncoding encoding);

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

  private:
    QWidget *createTitle();
    QWidget *createTools();
    QWidget *createEncodingRow();
    QWidget *createList();
    QWidget *createViewButtons();
    void createMap();
    void createTiles();
    void createShortcuts();

    void present(const QString &archivePath, seedarc::experimental::ArchiveListing listing);
    void enterFolder(const QString &path);
    void goUp();
    void goBack();
    void selectItem(const QString &path); // when it is listed now
    [[nodiscard]] bool isFixed() const;   // cannot be changed
    void onActivated(int proxyRow);
    void onNavigated();
    void rebuildPath();
    void updateActions();
    void updateStatus();
    void updatePreview();
    void showContextMenu(int proxyRow, const QPoint &at); // global
    void showStep(int step);
    void showBody();
    void showLegend();
    void changeView(FileView view);
    void listTheRest();
    [[nodiscard]] FileView shownView() const;
    void sendImages(); // of this folder, to thumbnails_
    void sendVisibleImages();
    void showHeldBack();
    [[nodiscard]] QWidget *fileWidget() const; // that has the files now
    [[nodiscard]] int sourceRow(int proxyRow) const;

    ArchiveBrowserModel *model_ = nullptr;
    ArchiveSortProxyModel *proxy_ = nullptr;

    QPushButton *backButton_ = nullptr;
    QLabel *nameLabel_ = nullptr;
    QLineEdit *searchEdit_ = nullptr;
    QAction *searchIcon_ = nullptr;
    QTimer *searchTimer_ = nullptr;

    QPushButton *extractButton_ = nullptr;
    QPushButton *extractToButton_ = nullptr;
    QPushButton *addButton_ = nullptr;
    QPushButton *removeButton_ = nullptr;
    QPushButton *historyButton_ = nullptr;
    QPushButton *previewButton_ = nullptr;
    QPushButton *moreButton_ = nullptr;
    QMenu *moreMenu_ = nullptr;
    QAction *undoAction_ = nullptr;
    QAction *verifyAction_ = nullptr;
    QAction *infoAction_ = nullptr;
    QAction *consolidateAction_ = nullptr;
    QAction *spliceAction_ = nullptr;
    QAction *splitAction_ = nullptr;
    QAction *settingsAction_ = nullptr;

    QHBoxLayout *pathRow_ = nullptr;
    HistoryStrip *history_ = nullptr;
    QFrame *encodingRow_ = nullptr;
    QComboBox *encodingCombo_ = nullptr;

    QStackedWidget *body_ = nullptr;
    QWidget *listPage_ = nullptr;
    QTableView *table_ = nullptr;
    SpaceMap *map_ = nullptr;
    QPushButton *listButton_ = nullptr;
    QPushButton *mapButton_ = nullptr;
    QWidget *tilesPage_ = nullptr;
    TileView *tiles_ = nullptr;
    QPushButton *tilesButton_ = nullptr;
    QFrame *heldRow_ = nullptr;
    QLabel *heldLabel_ = nullptr;
    QPointer<ThumbnailLoader> thumbnails_;
    QLabel *emptyLabel_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QLabel *legendLabel_ = nullptr;
    PreviewPane *preview_ = nullptr;

    QString name_;
    QStringList outer_;
    QString outermostPath_;
    bool foreign_ = false;
    bool historyArchive_ =
        false; // ADR-0035: history archive guard before GUI at_generation support
    bool running_ = false;
    bool undoable_ = false;
    bool previewWanted_ = true;
    bool historyWanted_ = false;
    std::optional<seedarc::experimental::ArchiveListing> latest_; // while the past is shown
    FileView view_ = FileView::List;
};

} // namespace seedarc::gui
