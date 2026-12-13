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

class PackPage : public QWidget {
    Q_OBJECT

  public:
    explicit PackPage(QWidget *parent = nullptr);

    void initializeDefaults(const AppSettings &defaults);
    void syncDefaults(const AppSettings &previousDefaults, const AppSettings &newDefaults);
    void resetJobToDefaults();

    void setRunning(bool running);
    void applyThemeColors(const ThemeTokens &tokens);
    void showPackResult(const QString &outputArchivePath,
                        const seedarc::experimental::PackSummary &summary);

    [[nodiscard]] CompressionConfig currentCompressionConfig() const;
    [[nodiscard]] RuntimeConfig currentRuntimeConfig() const;
    [[nodiscard]] CompressionResolution currentCompressionResolution() const;
    [[nodiscard]] bool isCompressionOverridden() const;
    [[nodiscard]] bool isRuntimeOverridden() const;
    [[nodiscard]] bool isAnyOverridden() const;

  signals:
    void packRequested(const seedarc::gui::PackRequest &request);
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

    void updateOverrideVisuals();
    void updateRuntimeToggleVisual();
    void updateQueueVisuals();
    void updateActionStates();
    void setDragActive(bool active);

    void onBrowseOutputClicked();
    void onAddFilesClicked();
    void onAddFolderClicked();
    void onRemoveSelectedClicked();
    void onClearQueueClicked();
    void onStartPackClicked();

    [[nodiscard]] std::optional<std::uint64_t> parsedMaxFiles() const;

    PackQueueModel *queueModel_ = nullptr;
    ThemeTokens tokens_;

    CompressionConfig defaultCompression_;
    RuntimeConfig defaultRuntime_;

    bool running_ = false;
    bool runtimeExpanded_ = false;
    bool updatingUi_ = false;
    bool dragActive_ = false;
    qreal runtimeChevronProgress_ = 0.0;
    QString lastPackedArchivePath_;
    QString queueNotice_;

    // Left fixed header
    QLabel *overrideBadge_ = nullptr;
    QPushButton *resetJobButton_ = nullptr;
    QLineEdit *outputPathEdit_ = nullptr;
    QPushButton *browseOutputButton_ = nullptr;
    QPushButton *startPackButton_ = nullptr;

    // Left scroll cards
    QFrame *strategyCard_ = nullptr;
    QLabel *strategyOverrideBadge_ = nullptr;
    CompressionStrategyWidget *strategyWidget_ = nullptr;

    QFrame *runtimeCard_ = nullptr;
    QPushButton *runtimeFoldButton_ = nullptr;
    QLabel *runtimeTitleLabel_ = nullptr;
    QLabel *runtimeOverrideBadge_ = nullptr;
    QLabel *runtimeCollapsedHint_ = nullptr;
    CollapsibleSection *runtimeSection_ = nullptr;
    QWidget *runtimeBody_ = nullptr;
    QComboBox *packJobsCombo_ = nullptr;
    QComboBox *memBudgetCombo_ = nullptr;
    QLineEdit *maxFilesEdit_ = nullptr;
    QLabel *maxFilesHintLabel_ = nullptr;

    // Compact last-pack result card
    QFrame *resultCard_ = nullptr;
    QLabel *resultRatioBadge_ = nullptr;
    QLabel *resultPathValue_ = nullptr;
    QLabel *resultSeedValue_ = nullptr;
    QLabel *resultCountsValue_ = nullptr;
    QLabel *resultSizeValue_ = nullptr;
    QLabel *resultWorkersValue_ = nullptr;
    QPushButton *openPackedButton_ = nullptr;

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
