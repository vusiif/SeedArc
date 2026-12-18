// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "operation_runner.hpp"
#include "seedarc/solid_archive.hpp"
#include "theme.hpp"

#include <QDialog>
#include <QString>
#include <QStringList>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QShowEvent;
class QTimer;
class QWidget;

namespace seedarc::gui {

// Read-only preflight dialog for ADR-0021 (remove selected archive paths into a new archive).
class RemoveArchiveDialog : public QDialog {
    Q_OBJECT

  public:
    RemoveArchiveDialog(const QString &archivePath, const QStringList &selectedPaths,
                        const ThemeTokens &tokens, QWidget *parent = nullptr);

    [[nodiscard]] QString outputArchivePath() const;

    void setCheckBusy(bool busy);
    void setCheckResult(const QString &archivePath, const QStringList &selectedPaths,
                        const QString &outputArchive,
                        const seedarc::experimental::RemovePlan &plan);
    void setCheckCancelled();
    void setCheckFailed(const QString &message);

  signals:
    void checkRemoveRequested(const seedarc::gui::RemoveCheckRequest &request);

  protected:
    void showEvent(QShowEvent *event) override;

  private:
    enum class ResultState : std::uint8_t {
        EmptySelection,
        WaitingPath,
        PendingDebounce,
        Busy,
        CheckedOk,
        CheckedIssues,
        Cancelled,
        Failed,
        NeedRecheck,
    };

    void setupUi();
    void onBrowseOutputClicked();
    void onOutputPathChanged();
    void onRecheckClicked();
    void onStartClicked();
    void requestPreflightCheck();
    void scheduleRecheck();

    void setOutputInvalid(bool invalid);
    void setPreflightHeader(IconKind icon, const QColor &iconColor, const QString &badgeText,
                            const char *badgeKind);
    void showEmptySelectionState();
    void showWaitingPathState();
    void showPendingCheckState();
    void showBusyState();
    void showCheckSuccessState(const seedarc::experimental::RemovePlan &plan);
    void showCheckIssuesState(const seedarc::experimental::RemovePlan &plan);
    void showCancelledState();
    void showCheckFailedState(const QString &message);
    void showIdleNeedRecheckState();
    void updateActionStates();

    QString archivePath_;
    QStringList selectedPaths_;
    ThemeTokens tokens_;

    QTimer *debounceTimer_ = nullptr;
    ResultState resultState_ = ResultState::WaitingPath;
    bool initialCheckScheduled_ = false;
    bool checking_ = false;
    bool hasMatchingValidCheck_ = false;
    bool lastCheckOk_ = false;
    QString lastCheckedOutput_;

    QLineEdit *outputEdit_ = nullptr;
    QPushButton *browseOutputButton_ = nullptr;

    QLabel *preflightIconLabel_ = nullptr;
    QLabel *preflightStatusBadge_ = nullptr;
    QPushButton *recheckButton_ = nullptr;
    QProgressBar *preflightProgressBar_ = nullptr;
    QLabel *preflightStatusLabel_ = nullptr;

    QWidget *preflightOkWidget_ = nullptr;
    QLabel *previewRemovalValue_ = nullptr;
    QLabel *previewKeptValue_ = nullptr;
    QLabel *previewGensValue_ = nullptr;
    QLabel *previewStagingValue_ = nullptr;
    QLabel *preflightScopeNote_ = nullptr;

    QWidget *preflightIssuesWidget_ = nullptr;
    QPlainTextEdit *issuesTextEdit_ = nullptr;

    QPushButton *cancelButton_ = nullptr;
    QPushButton *startButton_ = nullptr;
};

} // namespace seedarc::gui
