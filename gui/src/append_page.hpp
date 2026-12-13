// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "operation_runner.hpp"
#include "pack_queue_model.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"
#include "theme.hpp"

#include <QString>
#include <QStringList>
#include <QWidget>

#include <cstdint>
#include <optional>

class QComboBox;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDropEvent;
class QEvent;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTableView;

namespace seedarc::gui {

class CollapsibleSection;
class CompressionStrategyWidget;

class AppendPage : public QWidget {
    Q_OBJECT

  public:
    explicit AppendPage(QWidget *parent = nullptr);

    void initializeDefaults(const AppSettings &defaults);
    void syncDefaults(const AppSettings &previousDefaults, const AppSettings &newDefaults);

    void setSourceArchivePath(const QString &archivePath, bool triggerDescribe = true);
    void setSourceArchiveDescription(const QString &archivePath,
                                     const seedarc::experimental::ArchiveDescription &description);
    void clearSourceArchiveDescription(const QString &errorHint = {});

    void setRunning(bool running);
    void applyThemeColors(const ThemeTokens &tokens);
    void showAppendResult(const QString &outputArchivePath,
                          const seedarc::experimental::AppendSummary &summary);

    [[nodiscard]] QString sourceArchivePath() const;
    [[nodiscard]] RuntimeConfig currentRuntimeConfig() const;
    [[nodiscard]] CompressionResolution currentCompressionResolution() const;
    [[nodiscard]] bool isInheritingLastGeneration() const noexcept;

  signals:
    void describeArchiveRequested(const QString &archivePath);
    void appendRequested(const seedarc::gui::AppendRequest &request);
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
    void addInputPaths(const QStringList &paths);
    void maybeSuggestOutputPath();

    void updateRuntimeToggleVisual();
    void updateQueueVisuals();
    void updateActionStates();
    void setQueueDragActive(bool active);
    void setSourceDragActive(bool active);

    void onBrowseSourceClicked();
    void onSourcePathCommitted();
    void onBrowseOutputClicked();
    void onAddFilesClicked();
    void onAddFolderClicked();
    void onRemoveSelectedClicked();
    void onClearQueueClicked();
    void onStartAppendClicked();

    [[nodiscard]] std::optional<std::uint64_t> parsedMaxFiles() const;

    PackQueueModel *queueModel_ = nullptr;
    ThemeTokens tokens_;

    CompressionConfig defaultCompression_;
    RuntimeConfig defaultRuntime_;

    bool running_ = false;
    bool runtimeExpanded_ = false;
    bool updatingUi_ = false;
    bool queueDragActive_ = false;
    bool sourceDragActive_ = false;
    bool sourceLoaded_ = false;
    qreal runtimeChevronProgress_ = 0.0;

    QString sourceArchivePath_;
    QString lastAutoSuggestedOutput_;
    QString lastOutputArchivePath_;
    QString queueNotice_;

    // Left fixed header
    QWidget *ctrlTop_ = nullptr;
    QLineEdit *sourceArchiveEdit_ = nullptr;
    QPushButton *browseSourceButton_ = nullptr;
    QLineEdit *outputPathEdit_ = nullptr;
    QPushButton *browseOutputButton_ = nullptr;
    QPushButton *startAppendButton_ = nullptr;

    // Left scroll cards
    QFrame *sourceSummaryCard_ = nullptr;
    QLabel *sourceStatusBadge_ = nullptr;
    QLabel *sourceGenerationsValue_ = nullptr;
    QLabel *sourceFilesValue_ = nullptr;
    QLabel *sourceArchiveBytesValue_ = nullptr;
    QLabel *sourceLastSeedValue_ = nullptr;
    QLabel *sourceLastRecipeLabel_ = nullptr;
    QLabel *sourceErrorLabel_ = nullptr;

    QFrame *strategyCard_ = nullptr;
    CompressionStrategyWidget *strategyWidget_ = nullptr;

    QFrame *runtimeCard_ = nullptr;
    QPushButton *runtimeFoldButton_ = nullptr;
    QLabel *runtimeTitleLabel_ = nullptr;
    QLabel *runtimeCollapsedHint_ = nullptr;
    CollapsibleSection *runtimeSection_ = nullptr;
    QWidget *runtimeBody_ = nullptr;
    QComboBox *packJobsCombo_ = nullptr;
    QComboBox *memBudgetCombo_ = nullptr;
    QLineEdit *maxFilesEdit_ = nullptr;
    QLabel *maxFilesHintLabel_ = nullptr;

    // Append completion result card
    QFrame *resultCard_ = nullptr;
    QLabel *resultGenBadge_ = nullptr;
    QLabel *resultPathValue_ = nullptr;
    QLabel *resultGenValue_ = nullptr;
    QLabel *resultCountsValue_ = nullptr;
    QLabel *resultSeedValue_ = nullptr;
    QLabel *resultRecipeLabel_ = nullptr;
    QLabel *resultSizeValue_ = nullptr;
    QPushButton *openOutputButton_ = nullptr;

    // Right canvas
    QLabel *queueCountBadge_ = nullptr;
    QPushButton *addFilesButton_ = nullptr;
    QPushButton *addFolderButton_ = nullptr;
    QFrame *queueActionSep_ = nullptr;
    QPushButton *removeSelectedButton_ = nullptr;
    QPushButton *clearQueueButton_ = nullptr;

    QStackedWidget *canvasStack_ = nullptr;
    QFrame *dropFrame_ = nullptr;
    QLabel *emptyDropIconLabel_ = nullptr;
    QLabel *emptyDropTitle_ = nullptr;
    QPushButton *emptyAddFilesButton_ = nullptr;
    QPushButton *emptyAddFolderButton_ = nullptr;
    QTableView *queueTable_ = nullptr;
    QWidget *queueSummaryBar_ = nullptr;
    QLabel *queueRuleLabel_ = nullptr;
    QLabel *queueTotalLabel_ = nullptr;
};

} // namespace seedarc::gui
