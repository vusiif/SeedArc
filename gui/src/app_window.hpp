// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The redesigned main window (GUI-006, docs/gui-redesign-plan.md): the home view, or one open
// archive. It owns the one operation that can run at a time and everything asked along the way.

#include "archive_change.hpp"
#include "archive_info_dialog.hpp"
#include "operation_runner.hpp"
#include "settings_store.hpp"
#include "shell_request.hpp"
#include "window_frame.hpp"

#include <QPointer>
#include <QString>
#include <QStringList>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QAction;
class QLabel;
class QMenu;
class QMessageBox;
class QStackedWidget;

namespace seedarc::gui {

class ArchiveView;
class DragOut;
class HomeView;
class ItemFetcher;
struct FetchRequest;
struct Taken;
class CompressDialog;
class RecompressDialog;
class SettingsDialog;
class ThumbnailLoader;
class TaskBanner;
class ToolWindow;
struct TakeRequest;

class AppWindow final : public FramelessWindow {
    Q_OBJECT

  public:
    // `darkOverride`: for this run only, not saved (--theme).
    explicit AppWindow(const SettingsStore &store, std::optional<bool> darkOverride = {},
                       QWidget *parent = nullptr);
    ~AppWindow() override;

    void openArchive(const QString &path);
    // Extracts into a new folder in `directory` (empty: next to the archive); `paths` empty: all.
    void extract(const QStringList &paths, const QString &directory = {});

    // Opens a file of the open archive: an archive in this window, anything else as below.
    void openItem(const QString &path);
    // Takes it out and hands it to its default program; asks first when that would run code.
    void openOutside(const QString &path);
    // For tests: opens the local file instead of the default program.
    void setOpener(std::function<bool(const QString &)> opener) { opener_ = std::move(opener); }

    // Drags the selected files and folders out of the window.
    void dragOut();
    // For tests: takes the place of the system's drag, which follows the mouse.
    void setDragger(std::function<void(const std::shared_ptr<DragOut> &)> dragger) {
        dragger_ = std::move(dragger);
    }

    // For tests: takes the place of what replaces and recycles files.
    void setChangeSystem(ChangeSystem system) { runner_->setChangeSystem(std::move(system)); }

    [[nodiscard]] bool isBusy() const { return runner_->isRunning(); }
    // Of an archive inside another one: its temporary file.
    [[nodiscard]] QString openedArchive() const { return archivePath_; }

  protected:
    void closeEvent(QCloseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

  private:
    void connectViews();
    void connectRunner();
    void connectFetcher();

    void applyAppearance();
    void showSettings();
    // Windows of their own; the open archive joins the list of the first.
    void showMerge();
    void showSplit();
    void showTool(ToolWindow *window);
    void openFromTool(const QString &path);
    void showRecent();
    void applySettings(const AppSettings &settings);

    void showHome();
    void showArchiveView();
    void hideDropHint();
    void chooseArchive();
    void chooseFilesToCompress();
    void chooseFolderToCompress();
    void compress(const QStringList &paths); // asks first
    void startPack(const PackRequest &request);
    [[nodiscard]] bool packUnderNextName();
    void onPacked(quint64 inputBytes, quint64 archiveBytes);
    void forgetPackPassword();
    void takeDropped(const QStringList &paths, const QString &into);
    void placeDropHint();
    // Into the open archive, below its folder `into`.
    void addToOpen(const QStringList &paths, const QString &into);
    void removeFromOpen(const QStringList &paths);
    [[nodiscard]] bool beginChange(); // resets change_; false when nothing can be changed now
    [[nodiscard]] bool isCurrentChange(quint64 sequence) const;
    void recompress(); // asks how
    void askWaiting(const ChangeOutcome &outcome);
    void askRemove(const seedarc::experimental::RemovePlan &plan,
                   const ChangeConfirmation &confirmation);
    void startOrAsk(); // about the recycle bin first, if need be
    void startChange();
    void askWithoutRecycleBin();
    void askSameNames(const ChangeConfirmation &confirmation);
    void onChanged(const ChangeOutcome &outcome);
    void undoLastChange();
    // Reads the open archive again, stays in `folder` and then says `text`.
    void reload(const QString &folder, const QString &text);
    QMessageBox *question(const QString &what, const QString &why);

    void inspect(const QString &path, seedarc::experimental::ForeignNameEncoding encoding);
    void startExtract();
    // For single files; `then` runs once there is a password.
    void askFilePassword(bool wrong, std::function<void()> then);
    void onDragTaken(const QString &archive, const Taken &taken, bool cancelled);
    [[nodiscard]] FetchRequest fetchRequest(const QString &path) const;
    void takeOutAndOpen(const QString &path, bool inside);

    // An archive inside the open one, taken out into a temporary file and opened from there.
    void enterInner(const QString &localPath);
    void abandonInner();             // it did not open; the outer one stays
    void leaveTo(std::size_t level); // back to that one of outer_
    void settleOpened();             // pendingPath_ has been read and is the one on screen now
    void dropOuter();
    void showOuterNames();
    void removeInner(const QStringList &directories);
    [[nodiscard]] bool isChangeable() const { return !foreign_ && outer_.empty(); }
    // Also not while an earlier state of it is looked at.
    [[nodiscard]] bool canChange() const;
    // Next to the file the user opened, also for an archive inside it.
    [[nodiscard]] QString placeBeside() const;
    void stopOpening(bool resumePreview = true);
    void fetchPreview();
    [[nodiscard]] TakeRequest thumbnailSource() const;
    void onFetched(quint64 id, const QString &localPath, const QVariant &prepared);
    void onFetchFailed(quint64 id, const QString &message, const QString &details);
    void verify();
    void onRunningChanged(bool running);
    void onExtracted(quint64 files, const QStringList &notes);
    void onFailed(OperationKind kind, seedarc::ErrorCode code, const QString &title,
                  const QString &message);
    void onExpansionPrompt(quint64 promptId, quint64 outputBytes, quint64 archiveBytes);
    void askPassword(OperationKind kind, bool wrong);
    void forgetPassword();
    void showProblem(const QString &what, const QString &why, const QString &details = {});
    void showNotes(const QStringList &notes);

    static constexpr int kMaxRenames = 100;

    SettingsStore store_;
    AppSettings settings_;
    std::optional<bool> darkOverride_;
    OperationRunner *runner_ = nullptr;
    ItemFetcher *fetcher_ = nullptr;
    ThumbnailLoader *thumbnails_ = nullptr;
    std::function<bool(const QString &)> opener_;
    std::function<void(const std::shared_ptr<DragOut> &)> dragger_;
    std::weak_ptr<DragOut> drag_; // the last one; the receiving program keeps it alive
    bool dragShown_ = false;      // the banner speaks of it

    QStackedWidget *stack_ = nullptr;
    HomeView *home_ = nullptr;
    ArchiveView *archive_ = nullptr;
    TaskBanner *banner_ = nullptr;

    // The archive on screen.
    QString archivePath_;
    bool foreign_ = false;
    seedarc::experimental::ForeignNameEncoding nameEncoding_ =
        seedarc::experimental::ForeignNameEncoding::automatic;
    std::optional<seedarc::experimental::ForeignNameEncoding> guessedEncoding_;
    ArchiveInfo info_;
    QString innerDirectory_; // the temporary one it lies in; empty: a file of the user's

    // The archives around it, the outermost first, as they were left.
    struct Outer {
        QString path;
        QString directory; // as innerDirectory_
        QString item;      // in it: the archive entered
        bool foreign = false;
        seedarc::experimental::ForeignNameEncoding nameEncoding =
            seedarc::experimental::ForeignNameEncoding::automatic;
        std::optional<seedarc::experimental::ForeignNameEncoding> guessedEncoding;
        ArchiveInfo info;
        seedarc::experimental::ArchiveListing listing;
        std::optional<QString> password;
    };
    std::vector<Outer> outer_;
    struct Inner {
        QString path;
        QString directory;
        QString item;
        std::optional<QString> outerPassword;
    };
    std::optional<Inner> entering_; // being read

    // The archive being read; becomes the one on screen only when that works.
    QString pendingPath_;
    seedarc::experimental::ForeignNameEncoding pendingEncoding_ =
        seedarc::experimental::ForeignNameEncoding::automatic;
    std::optional<QString> password_; // of passwordPath_, in memory only
    QString passwordPath_;

    // One file at a time comes out: one to open goes before one to look at.
    quint64 openId_ = 0;
    QString openPath_;
    bool openInside_ = false; // an archive, to go into
    quint64 previewId_ = 0;
    QString previewPath_; // wanted by the pane; empty: nothing

    ChangeRequest change_;
    quint64 changeSequence_ = 0;
    std::optional<ChangeUndo> undo_; // the last change, of whichever archive
    bool undoing_ = false;
    struct Reload {
        QString folder;
        QString text;
    };
    std::optional<Reload> reload_; // what follows once the archive has been read again
    QLabel *dropHint_ = nullptr;

    PackRequest pack_;
    ExtractRequest extract_;
    OutputPlace extractPlace_;
    int renames_ = 0;

    QPointer<QMessageBox> expansionBox_;
    QPointer<QMessageBox> closeBox_;
    QPointer<SettingsDialog> settingsDialog_;
    QPointer<CompressDialog> compressDialog_;
    QPointer<RecompressDialog> recompressDialog_;
    std::array<QPointer<ToolWindow>, 2> tools_; // merging, splitting
    bool closing_ = false;
};

} // namespace seedarc::gui
