// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "archive_browser_model.hpp"
#include "operation_runner.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"
#include "theme.hpp"

#include <QString>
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

class ConsolidatePage : public QWidget {
    Q_OBJECT

  public:
    explicit ConsolidatePage(QWidget *parent = nullptr);

    void initializeDefaults(const AppSettings &defaults);
    void syncDefaults(const AppSettings &previousDefaults, const AppSettings &newDefaults);

    void setSourceArchivePath(const QString &archivePath, bool triggerDescribe = true);
    void setSourceArchiveDescription(const QString &archivePath,
                                     const seedarc::experimental::ArchiveDescription &description);
    void clearSourceArchiveDescription(const QString &errorHint = {});

    void setRunning(bool running);
    void applyThemeColors(const ThemeTokens &tokens);
    void showConsolidateResult(const QString &outputArchivePath,
                               const seedarc::experimental::ConsolidateSummary &summary);

    [[nodiscard]] QString sourceArchivePath() const;
    [[nodiscard]] RuntimeConfig currentRuntimeConfig() const;
    [[nodiscard]] CompressionResolution currentCompressionResolution() const;
    [[nodiscard]] bool isInheritingLastGeneration() const noexcept;

  signals:
    void describeArchiveRequested(const QString &archivePath);
    void consolidateRequested(const seedarc::gui::ConsolidateRequest &request);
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
    void maybeSuggestOutputPath();

    void updateRuntimeToggleVisual();
    void updateActionStates();
    void setDragActive(bool active);

    void onBrowseSourceClicked();
    void onSourcePathCommitted();
    void onBrowseOutputClicked();
    void onStartConsolidateClicked();

    [[nodiscard]] std::optional<std::uint64_t> parsedMaxFiles() const;

    ArchiveGenerationsModel *generationsModel_ = nullptr;
    ThemeTokens tokens_;

    CompressionConfig defaultCompression_;
    RuntimeConfig defaultRuntime_;

    bool running_ = false;
    bool runtimeExpanded_ = false;
    bool updatingUi_ = false;
    bool dragActive_ = false;
    bool sourceLoaded_ = false;
    qreal runtimeChevronProgress_ = 0.0;

    QString sourceArchivePath_;
    QString lastAutoSuggestedOutput_;
    QString lastOutputArchivePath_;

    // Left fixed header
    QLineEdit *sourceArchiveEdit_ = nullptr;
    QPushButton *browseSourceButton_ = nullptr;
    QLineEdit *outputPathEdit_ = nullptr;
    QPushButton *browseOutputButton_ = nullptr;
    QPushButton *startConsolidateButton_ = nullptr;

    // Left scroll cards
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

    // Right canvas header
    QLabel *canvasArchiveLabel_ = nullptr;
    QLabel *canvasGenCountBadge_ = nullptr;

    // Right canvas: pre-flight warning card (always visible)
    QFrame *preflightCard_ = nullptr;
    QLabel *preflightIconLabel_ = nullptr;
    QLabel *stagingSpaceLabel_ = nullptr;
    QLabel *recompressCostLabel_ = nullptr;

    // Right canvas: source archive generations table card
    QFrame *generationsCard_ = nullptr;
    QLabel *singleGenBadge_ = nullptr;
    QWidget *statsRowWidget_ = nullptr;
    QLabel *statGenerationsValue_ = nullptr;
    QLabel *statFilesValue_ = nullptr;
    QLabel *statRawBytesValue_ = nullptr;
    QLabel *statExpandedBytesValue_ = nullptr;
    QLabel *statArchiveBytesValue_ = nullptr;

    QStackedWidget *generationsStack_ = nullptr;
    QFrame *dropFrame_ = nullptr;
    QLabel *emptyDropIconLabel_ = nullptr;
    QLabel *emptyDropTitle_ = nullptr;
    QPushButton *emptySelectButton_ = nullptr;
    QLabel *sourceErrorLabel_ = nullptr;
    QTableView *generationsTable_ = nullptr;

    // Right canvas: consolidation result card (hidden until completion)
    QFrame *resultCard_ = nullptr;
    QLabel *resultStatusBadge_ = nullptr;
    QLabel *resultPathValue_ = nullptr;
    QLabel *resultGenDeltaValue_ = nullptr;
    QLabel *resultSizeDeltaValue_ = nullptr;
    QLabel *resultCountsValue_ = nullptr;
    QLabel *resultSeedValue_ = nullptr;
    QLabel *resultRecipeLabel_ = nullptr;

    QFrame *leftoverBanner_ = nullptr;
    QLabel *leftoverIconLabel_ = nullptr;
    QLabel *leftoverTextLabel_ = nullptr;
    QPushButton *openOutputButton_ = nullptr;
};

} // namespace seedarc::gui
