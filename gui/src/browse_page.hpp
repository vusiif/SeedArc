// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "archive_browser_model.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"
#include "theme.hpp"

#include <QColor>
#include <QIdentityProxyModel>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <cstddef>
#include <cstdint>
#include <optional>

class QComboBox;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDropEvent;
class QEvent;
class QFrame;
class QHBoxLayout;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QModelIndex;
class QPoint;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTableView;
class QTimer;
class QVBoxLayout;

namespace seedarc::gui {

class CollapsibleSection;
class ExplorerSortProxyModel;

class GenerationDisplayProxyModel final : public QIdentityProxyModel {
    Q_OBJECT

  public:
    explicit GenerationDisplayProxyModel(QObject *parent = nullptr);

    void setThemeVisuals(const QColor &accentFg);
    void setActiveGeneration(std::optional<std::uint32_t> generation);

    void checkAllGenerations();
    void clearCheckedGenerations();
    void toggleRowChecked(int row);

    [[nodiscard]] int checkedCount() const noexcept {
        return static_cast<int>(checkedGenerations_.size());
    }
    [[nodiscard]] QList<std::uint32_t> checkedGenerationsSorted() const;

    void clearCheckboxToggledFlag() noexcept { checkboxToggledFlag_ = false; }
    [[nodiscard]] bool takeCheckboxToggledFlag() noexcept {
        const bool toggled = checkboxToggledFlag_;
        checkboxToggledFlag_ = false;
        return toggled;
    }

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex &proxyIndex) const override;
    [[nodiscard]] QVariant data(const QModelIndex &proxyIndex,
                                int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;
    bool setData(const QModelIndex &proxyIndex, const QVariant &value,
                 int role = Qt::EditRole) override;

  signals:
    void checkedGenerationsChanged();

  private:
    void emitVisualsChanged();
    void emitCheckStatesChanged();

    QColor accentFg_;
    std::optional<std::uint32_t> activeGeneration_;
    QSet<std::uint32_t> checkedGenerations_;
    bool checkboxToggledFlag_ = false;
};

class BrowsePage : public QWidget {
    Q_OBJECT

  public:
    explicit BrowsePage(QWidget *parent = nullptr);

    void openArchivePath(const QString &archivePath, bool triggerInspect = true);
    void setArchiveData(const QString &archivePath,
                        const seedarc::experimental::ArchiveDescription &description,
                        const seedarc::experimental::ArchiveListing &listing);
    // ADR-0023 / ADR-0024: an archive of another program. Shown read-only in the same file table;
    // it can only be extracted whole.
    // `nameEncoding`: what the listing was asked to read zip names in (the page shows it, and
    // offers the choice when the archive has names not marked as Unicode).
    void setForeignArchiveData(const QString &archivePath,
                               const seedarc::experimental::ForeignListing &listing,
                               std::uint64_t archiveBytes,
                               seedarc::experimental::ForeignNameEncoding nameEncoding =
                                   seedarc::experimental::ForeignNameEncoding::automatic);
    void clearArchiveView();

    void setRunning(bool running);
    void setLoadingState(bool loading, const QString &archivePath = {});
    void setRecentArchives(const QStringList &paths);
    void setRuntimeSummary(const RuntimeConfig &runtime);
    // Modification times in UTC or local time (Settings > 外观).
    void setUtcTimes(bool utc);
    void applyThemeColors(const ThemeTokens &tokens);

    [[nodiscard]] bool hasLoadedArchive() const noexcept { return archiveLoaded_; }
    [[nodiscard]] QString loadedArchivePath() const { return loadedArchivePath_; }
    [[nodiscard]] std::uint64_t loadedFileCount() const noexcept { return loadedFileCount_; }
    [[nodiscard]] bool isForeignLoaded() const noexcept { return archiveLoaded_ && foreign_; }

  signals:
    void inspectRequested(const QString &archivePath);
    void verifyRequested(const QString &archivePath);
    void extractRequested(const QString &archivePath, const QStringList &selectedArchivePaths);
    void removePathsRequested(const QString &archivePath, const QStringList &selectedArchivePaths);
    void appendToArchiveRequested(const QString &archivePath);
    void consolidateArchiveRequested(const QString &archivePath);
    // The user picked another encoding for a zip's legacy names: list the archive again with it.
    void foreignNameEncodingChosen(const QString &archivePath,
                                   seedarc::experimental::ForeignNameEncoding encoding);
    void splitGenerationsRequested(const QString &archivePath,
                                   const QList<std::uint32_t> &generations,
                                   std::uint32_t totalGenerations);
    void archiveStateChanged();
    void clearRecentArchivesRequested();
    void openSettingsRequested();

  protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    void setupUi();
    QWidget *createLeftControlPane();
    QWidget *createRightCanvasPane();

    void onBrowseArchiveClicked();
    void onArchivePathEdited();
    void onRefreshClicked();
    void onVerifyClicked();
    void onExtractAllClicked();
    void onExtractSelectedClicked();
    void onRemoveSelectedClicked();
    void onCopySelectedPathsClicked();
    void onFileTableContextMenu(const QPoint &viewportPos);
    void onAppendJumpClicked();
    void onConsolidateJumpClicked();
    void onCopySeedClicked();
    void onFilterTextChanged(const QString &text);
    void onTableSelectionChanged();
    void onRowActivated(const QModelIndex &proxyIndex);
    void onUpClicked();
    void onNavigationChanged();
    void onToggleGenHistoryClicked(bool checked);
    void onGenerationRowClicked(const QModelIndex &proxyIndex);
    void onShowAllGenerationsClicked();
    void onSelectAllGenerationsClicked();
    void onClearCheckedGenerationsClicked();
    void onSplitGenerationsClicked();
    void onCheckedGenerationsChanged();

    [[nodiscard]] bool isPointOnGenCheckbox(const QModelIndex &proxyIndex,
                                            const QPoint &viewportPos) const;
    void cancelPendingSearchAndClearEdit();
    void rebuildBreadcrumbs();
    void rebuildRecentList();
    void resetCopySeedFeedback();
    void setDragActive(bool active);
    void syncArchiveChromeVisibility();
    void syncGenerationFilterUi();
    void syncGenerationSplitUi();
    void updateGenerationTableHeight();
    void updateUpButtonVisual();
    void updateEmptyDirVisuals();
    void updateLoadingVisuals(const QString &archivePath = {});
    void updateActionStates();
    void updateSelectionCountLabel();
    void syncTableStack();
    void syncForeignUi();

    [[nodiscard]] int selectedRowCount() const;
    [[nodiscard]] QStringList selectedArchivePaths() const;

    ArchiveBrowserModel *browserModel_ = nullptr;
    ExplorerSortProxyModel *proxyModel_ = nullptr;
    ArchiveGenerationsModel *genModel_ = nullptr;
    GenerationDisplayProxyModel *genProxyModel_ = nullptr;
    QTimer *filterDebounceTimer_ = nullptr;
    QTimer *copyFeedbackTimer_ = nullptr;
    ThemeTokens tokens_;

    bool running_ = false;
    bool loading_ = false;
    bool archiveLoaded_ = false;
    bool copyFeedbackActive_ = false;
    bool dragActive_ = false;
    bool suppressNextGenRowClick_ = false;
    bool foreign_ = false; // the loaded archive is not a SeedArc archive
    QString loadedArchivePath_;
    QString loadedSeedHex_;
    QStringList recentArchivePaths_;
    std::uint64_t loadedFileCount_ = 0;

    // Left fixed header
    QLabel *formatVersionValue_ = nullptr;
    QLineEdit *archivePathEdit_ = nullptr;
    QPushButton *browseButton_ = nullptr;
    QPushButton *refreshButton_ = nullptr;
    QWidget *actionButtonsWidget_ = nullptr;
    QPushButton *extractAllButton_ = nullptr;
    QPushButton *extractSelectedButton_ = nullptr;
    QPushButton *removeSelectedButton_ = nullptr;
    QPushButton *verifyButton_ = nullptr;
    QPushButton *appendJumpButton_ = nullptr;
    QPushButton *consolidateJumpButton_ = nullptr;

    // Left scroll cards
    QFrame *ratioCard_ = nullptr;
    QLabel *ratioBadge_ = nullptr;
    QLabel *sizeRatioValue_ = nullptr;
    QProgressBar *ratioBar_ = nullptr;

    QFrame *seedCard_ = nullptr;
    QLabel *seedBadge_ = nullptr;
    QPushButton *copySeedButton_ = nullptr;
    QLabel *tierValue_ = nullptr;
    QLabel *countsValue_ = nullptr;
    QLabel *genFramesValue_ = nullptr;
    QLabel *decodeMemValue_ = nullptr;
    QLabel *recipeLineLabel_ = nullptr;
    QLabel *strategyFeaturesLabel_ = nullptr;

    QFrame *foreignCard_ = nullptr;
    QLabel *foreignFormatValue_ = nullptr;
    QLabel *foreignCountsValue_ = nullptr;
    QLabel *foreignNoteLabel_ = nullptr;
    QWidget *foreignNameRow_ = nullptr;
    QComboBox *foreignNameCombo_ = nullptr;

    QFrame *recentCard_ = nullptr;
    QPushButton *clearRecentButton_ = nullptr;
    QWidget *recentListContainer_ = nullptr;
    QVBoxLayout *recentListLayout_ = nullptr;
    QLabel *recentEmptyLabel_ = nullptr;

    QFrame *extractRuntimeCard_ = nullptr;
    QPushButton *openSettingsButton_ = nullptr;
    QLabel *runtimeJobsValue_ = nullptr;
    QLabel *runtimeMemValue_ = nullptr;
    QLabel *runtimeMaxOutValue_ = nullptr;
    QLabel *runtimeRecheckValue_ = nullptr;

    // Right canvas
    QLineEdit *filterEdit_ = nullptr;
    QPushButton *genHistoryToggleBtn_ = nullptr;
    QLabel *selectionCountLabel_ = nullptr;
    CollapsibleSection *genHistorySection_ = nullptr;
    std::size_t loadedGenerationCount_ = 0;
    QLabel *genCountBadge_ = nullptr;
    QPushButton *allGenerationsBtn_ = nullptr;
    QPushButton *selectAllGensBtn_ = nullptr;
    QPushButton *clearCheckedGensBtn_ = nullptr;
    QPushButton *splitCheckedGensBtn_ = nullptr;
    QTableView *genTableView_ = nullptr;
    QWidget *navBar_ = nullptr;
    QPushButton *upButton_ = nullptr;
    QWidget *breadcrumbContainer_ = nullptr;
    QHBoxLayout *breadcrumbLayout_ = nullptr;
    QLabel *dirSummaryLabel_ = nullptr;
    QStackedWidget *tableStack_ = nullptr;
    QFrame *emptyFrame_ = nullptr;
    QLabel *emptyIconLabel_ = nullptr;
    QLabel *emptyTitleLabel_ = nullptr;
    QPushButton *emptyOpenButton_ = nullptr;
    QLabel *emptyDirIconLabel_ = nullptr;
    QLabel *emptyDirTitleLabel_ = nullptr;
    QLabel *emptyDirSubLabel_ = nullptr;
    QPushButton *emptyDirUpButton_ = nullptr;
    QLabel *loadingIconLabel_ = nullptr;
    QLabel *loadingSubLabel_ = nullptr;
    QProgressBar *loadingProgressBar_ = nullptr;
    QTableView *fileTableView_ = nullptr;
};

} // namespace seedarc::gui
