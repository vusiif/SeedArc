// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "operation_runner.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"
#include "theme.hpp"

#include <QString>
#include <QStringList>
#include <QWidget>

#include <cstdint>
#include <optional>
#include <vector>

class QComboBox;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDropEvent;
class QEvent;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QTimer;

namespace seedarc::gui {

class CollapsibleSection;

class SplicePage : public QWidget {
    Q_OBJECT

  public:
    explicit SplicePage(QWidget *parent = nullptr);

    void initializeDefaults(const AppSettings &defaults);
    void syncDefaults(const AppSettings &previousDefaults, const AppSettings &newDefaults);
    void setRunning(bool running);
    void applyThemeColors(const ThemeTokens &tokens);
    void setSpliceCheckResult(const QStringList &archivePaths, const QString &outputArchive,
                              const seedarc::experimental::GenerationsCheck &check);
    void setSpliceCheckCancelled();
    void setSpliceCheckFailed(const QString &message);
    void cancelPendingPreflight();
    void showSpliceResult(const QStringList &inputArchives, const QString &outputArchivePath,
                          const seedarc::experimental::SpliceSummary &summary);

    [[nodiscard]] QStringList inputArchivePaths() const;
    [[nodiscard]] QString outputArchivePath() const;
    [[nodiscard]] RuntimeConfig currentRuntimeConfig() const;

  signals:
    void checkSpliceRequested(const seedarc::gui::SpliceCheckRequest &request);
    void cancelSpliceCheckRequested();
    void spliceRequested(const seedarc::gui::SpliceRequest &request);
    void openArchiveRequested(const QString &archivePath);
    void jobStateChanged();

  protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    void setupUi();
    QWidget *createLeftControlPane();
    QWidget *createRightCanvasPane();
    void populateRuntimeCombos();
    void applyRuntimeToWidgets(const RuntimeConfig &runtime);
    void addArchivePaths(const QStringList &paths);
    void rebuildInputTable(int selectRow = -1);
    void maybeSuggestOutputPath();

    void invalidatePreflightAndMaybeSchedule();
    void triggerPreflightCheck(bool allowSingleInput);
    void updatePreflightCard();
    void updateRuntimeToggleVisual();
    void updateActionStates();
    void setDragActive(bool active);

    void onBrowseOutputClicked();
    void onAddArchivesClicked();
    void onMoveUpClicked();
    void onMoveDownClicked();
    void onRemoveSelectedClicked();
    void onClearListClicked();
    void onRecheckClicked();
    void onStartSpliceClicked();

    [[nodiscard]] int singleSelectedInputRow() const;
    [[nodiscard]] bool matchesCurrentSelection(const QStringList &archivePaths,
                                               const QString &outputArchive) const;

    enum class PreflightState : std::uint8_t {
        Idle,
        Checking,
        Ready,
        Cancelled,
        Failed,
    };

    struct SpliceInputEntry {
        QString path;
        QString fileName;
        std::optional<std::uint64_t> fileSize;
    };

    ThemeTokens tokens_;
    RuntimeConfig defaultRuntime_;
    QTimer *preflightDebounceTimer_ = nullptr;

    bool running_ = false;
    bool runtimeExpanded_ = false;
    bool updatingUi_ = false;
    bool dragActive_ = false;
    PreflightState preflightState_ = PreflightState::Idle;
    qreal runtimeChevronProgress_ = 0.0;

    std::vector<SpliceInputEntry> inputEntries_;
    QStringList checkedArchivePaths_;
    QString checkedOutputArchive_;
    QString preflightErrorMessage_;
    seedarc::experimental::GenerationsCheck lastCheck_;
    QString lastAutoSuggestedOutput_;
    QString lastOutputArchivePath_;

    // Left fixed header
    QLineEdit *outputPathEdit_ = nullptr;
    QPushButton *browseOutputButton_ = nullptr;
    QPushButton *startSpliceButton_ = nullptr;
    QPushButton *recheckButton_ = nullptr;

    // Left scrollable cards
    QFrame *rulesCard_ = nullptr;
    QLabel *rulesIconLabel_ = nullptr;

    QFrame *runtimeCard_ = nullptr;
    QPushButton *runtimeFoldButton_ = nullptr;
    QLabel *runtimeTitleLabel_ = nullptr;
    QLabel *runtimeCollapsedHint_ = nullptr;
    CollapsibleSection *runtimeSection_ = nullptr;
    QWidget *runtimeBody_ = nullptr;
    QComboBox *extractJobsCombo_ = nullptr;
    QComboBox *memBudgetCombo_ = nullptr;

    QFrame *resultCard_ = nullptr;
    QLabel *resultPathValue_ = nullptr;
    QLabel *resultGenFramesValue_ = nullptr;
    QLabel *resultCountsValue_ = nullptr;
    QLabel *resultSizeValue_ = nullptr;
    QPushButton *openOutputButton_ = nullptr;
    QTableWidget *resultSourcesTable_ = nullptr;

    // Right canvas top bar
    QPushButton *addArchivesButton_ = nullptr;
    QPushButton *moveUpButton_ = nullptr;
    QPushButton *moveDownButton_ = nullptr;
    QPushButton *removeSelectedButton_ = nullptr;
    QPushButton *clearListButton_ = nullptr;
    QLabel *inputCountBadge_ = nullptr;

    // Right canvas input list
    QStackedWidget *listStack_ = nullptr;
    QFrame *listCard_ = nullptr;
    QWidget *listHeaderRow_ = nullptr;
    QFrame *dropFrame_ = nullptr;
    QLabel *emptyDropIconLabel_ = nullptr;
    QLabel *emptyDropTitle_ = nullptr;
    QPushButton *emptyAddButton_ = nullptr;
    QTableWidget *inputTable_ = nullptr;

    // Right canvas preflight result card
    QFrame *preflightCard_ = nullptr;
    QLabel *preflightBadge_ = nullptr;
    QStackedWidget *preflightStack_ = nullptr;
    QLabel *preflightHintLabel_ = nullptr;

    // Preflight error page
    QFrame *conflictBanner_ = nullptr;
    QLabel *conflictIconLabel_ = nullptr;
    QLabel *conflictCountLabel_ = nullptr;
    QPlainTextEdit *issuesTextEdit_ = nullptr;

    // Preflight OK page
    QLabel *statGenValue_ = nullptr;
    QLabel *statFilesValue_ = nullptr;
    QLabel *statEmptyDirsValue_ = nullptr;
    QLabel *statFramesValue_ = nullptr;
    QLabel *statSizeValue_ = nullptr;
    QLabel *preflightSizeDetailLabel_ = nullptr;
    QFrame *preflightDisclaimerBanner_ = nullptr;
    QLabel *preflightDisclaimerIcon_ = nullptr;
    QLabel *preflightDisclaimerLabel_ = nullptr;
};

} // namespace seedarc::gui
