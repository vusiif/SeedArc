// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "operation_runner.hpp"
#include "seedarc/solid_archive.hpp"
#include "theme.hpp"

#include <QDialog>
#include <QList>
#include <QString>

#include <cstdint>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QShowEvent;
class QTimer;
class QWidget;

namespace seedarc::gui {

class SplitArchiveDialog : public QDialog {
    Q_OBJECT

  public:
    SplitArchiveDialog(const QString &archivePath, const QList<std::uint32_t> &generations,
                       std::uint32_t totalGenerations, const ThemeTokens &tokens,
                       QWidget *parent = nullptr);

    [[nodiscard]] QString outputArchivePath() const;

    void setCheckBusy(bool busy);
    void setCheckResult(const QString &archivePath, const QList<std::uint32_t> &generations,
                        const QString &outputArchive,
                        const seedarc::experimental::GenerationsCheck &check);
    void setCheckCancelled();
    void setCheckFailed(const QString &message);

  signals:
    void checkSplitRequested(const seedarc::gui::SplitCheckRequest &request);

  protected:
    void showEvent(QShowEvent *event) override;

  private:
    enum class ResultState : std::uint8_t {
        EmptyGenerations,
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
    void showEmptyGenerationsState();
    void showWaitingPathState();
    void showPendingCheckState();
    void showBusyState();
    void showCheckSuccessState(const seedarc::experimental::GenerationsCheck &check);
    void showCheckIssuesState(const seedarc::experimental::GenerationsCheck &check);
    void showCancelledState();
    void showCheckFailedState(const QString &message);
    void showIdleNeedRecheckState();
    void updateActionStates();
    void growToFit(); // the texts of a result need more room than those before it

    QString archivePath_;
    QList<std::uint32_t> generations_;
    std::uint32_t totalGenerations_ = 0;
    ThemeTokens tokens_;

    QTimer *debounceTimer_ = nullptr;
    ResultState resultState_ = ResultState::WaitingPath;
    bool initialCheckScheduled_ = false;
    bool checking_ = false;
    bool recheckQueued_ = false;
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
    QLabel *previewCountsValue_ = nullptr;
    QLabel *previewSizeValue_ = nullptr;
    QLabel *preflightScopeNote_ = nullptr;

    QWidget *preflightIssuesWidget_ = nullptr;
    QLabel *conflictTotalLabel_ = nullptr;
    QPlainTextEdit *issuesTextEdit_ = nullptr;

    QPushButton *cancelButton_ = nullptr;
    QPushButton *startButton_ = nullptr;
};

} // namespace seedarc::gui
