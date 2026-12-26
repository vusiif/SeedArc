// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The small window behind Explorer's right-click commands (SHELL-001): one compression, or one or
// more extractions, with progress and a cancel button, and no main window. It shows itself when the
// work begins, after the dialog of the commands that ask. It closes by itself when all went well
// and there is nothing to tell; otherwise it stays with the result.

#include "operation_runner.hpp"
#include "settings_store.hpp"
#include "shell_request.hpp"

#include <QElapsedTimer>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <optional>

class QCloseEvent;
class QLabel;
class QMessageBox;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTimer;

namespace seedarc::gui {

class CompressDialog;
class ProgressDetails;

class QuickWindow final : public QWidget {
    Q_OBJECT

  public:
    // `paths` as readShellList gives them (not empty). `store` only records the archive written
    // among the recent ones.
    QuickWindow(ShellAction action, const QStringList &paths, const AppSettings &settings,
                const SettingsStore &store, QWidget *parent = nullptr);
    ~QuickWindow() override;

    // Starts the work, or for the dialog actions asks first. Call once, instead of show().
    void start();

    // 0 when everything asked for was done, else 1 (failed or cancelled).
    [[nodiscard]] int exitCode() const noexcept { return succeeded_ ? 0 : 1; }

  signals:
    // Over and gone from the screen, or given up in the dialog before it ever showed.
    void closed();

  protected:
    void closeEvent(QCloseEvent *event) override;

  private:
    void createPage();
    void connectRunner();

    void present(); // on the screen and in front, if it is not there yet
    void leave();   // off the screen
    void askHow();

    void startPack();
    void askTarget();
    void startNextArchive();
    void startExtract();
    void nextArchive();
    void askPassword(bool wrong);

    void onFailed(OperationKind kind, seedarc::ErrorCode code, const QString &title,
                  const QString &message);
    void onCancelled();
    void onExpansionPrompt(quint64 promptId, quint64 outputBytes, quint64 archiveBytes);

    void showProgress(seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total);
    void showDetails(bool shown);
    void fitHeight();
    void setHeading(const QString &text);
    void cancel();
    void addProblem(const QString &text);
    void finish();
    void forgetPassword();
    void forgetPackPassword();

    ShellAction action_;
    QStringList paths_;
    AppSettings settings_;
    SettingsStore store_;
    OperationRunner *runner_ = nullptr;
    QTimer *elapsedTimer_ = nullptr;
    QElapsedTimer clock_;

    // The operation under way. `place_` and `extension_` are what a name taken in the meantime is
    // replaced from.
    PackRequest pack_;
    ExtractRequest extract_;
    OutputPlace place_;
    // ExtractDialog: the folder to extract to; without a stem, a folder of each archive's name in
    // its directory.
    std::optional<OutputPlace> chosen_;
    QString extension_;
    int renames_ = 0;
    qsizetype archiveIndex_ = 0;

    QStringList messages_;
    bool failed_ = false;
    bool cancelled_ = false;
    bool succeeded_ = false;
    bool closing_ = false;

    QPointer<CompressDialog> compressDialog_; // a window of its own, with a taskbar button
    QPointer<QMessageBox> expansionDialog_;
    QPointer<QMessageBox> closeDialog_;

    QLabel *heading_ = nullptr;
    QLabel *phase_ = nullptr;
    QLabel *elapsed_ = nullptr;
    QProgressBar *bar_ = nullptr;
    // Several archives: all of them, by the size of their files, over the bar of this one.
    QLabel *overallText_ = nullptr;
    QProgressBar *overall_ = nullptr;
    double allBytes_ = 0;  // of all archives
    double doneBytes_ = 0; // of those before archiveIndex_
    QList<quint64> archiveBytes_;
    ProgressDetails *details_ = nullptr;
    QPushButton *detailsButton_ = nullptr;
    QPlainTextEdit *result_ = nullptr;
    QPushButton *cancelButton_ = nullptr;
    QPushButton *closeButton_ = nullptr;
};

} // namespace seedarc::gui
