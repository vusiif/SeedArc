// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "archive_table_model.hpp"
#include "operation_runner.hpp"
#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QString>
#include <QStringList>

class QCloseEvent;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSortFilterProxyModel;
class QStackedWidget;
class QTabWidget;
class QTableView;
class QTimer;
class QWidget;

namespace seedarc::gui {

class MainWindow : public QMainWindow {
    Q_OBJECT

  public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override = default;

  protected:
    void closeEvent(QCloseEvent *event) override;

  private slots:
    void onBrowseArchiveClicked();
    void onArchivePathChanged();
    void onInspectClicked();
    void onVerifyClicked();
    void onExtractAllClicked();
    void onExtractSelectedClicked();
    void onFilterTextChanged(const QString &text);
    void onTableSelectionChanged();

    void onBrowseSourceDirClicked();
    void onBrowseOutputArchiveClicked();
    void onPackInputsChanged();
    void onTierSelectionChanged(int index);
    void onStartPackClicked();
    void onOpenPackedArchiveClicked();

    void onCancelClicked();
    void onElapsedTimerTick();

    void onRunningChanged(bool running);
    void onProgressChanged(seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total);
    void onExpansionConfirmationRequired(quint64 outputBytes, quint64 archiveBytes);

    void onPackFinished(const seedarc::experimental::PackSummary &summary);
    void onExtractFinished(const seedarc::experimental::ExtractSummary &summary);
    void onVerifyFinished(const seedarc::experimental::VerifySummary &summary);
    void onInspectFinished(const seedarc::experimental::ArchiveDescription &description,
                           const seedarc::experimental::ArchiveListing &listing);
    void onOperationCancelled(seedarc::gui::OperationKind kind);
    void onOperationFailed(seedarc::gui::OperationKind kind, seedarc::ErrorCode code,
                           const QString &title, const QString &message);

  private:
    enum class StatusTone : std::uint8_t {
        Neutral,
        Running,
        Success,
        Warning,
        Error,
    };

    void setupUi();
    QWidget *createBrowseTab();
    QWidget *createPackTab();
    QGroupBox *createOperationPanel();
    void connectSignals();
    void populateTiers();
    void configureTabOrder();

    void updateActionStates();
    void updateTableCountLabel();
    void updateElapsedLabel();
    void setStatusIndicator(const QString &title, const QString &phase, StatusTone tone);
    void clearArchiveView();
    void clearPackResult();

    [[nodiscard]] int selectedRowCount() const;
    [[nodiscard]] QStringList selectedArchivePaths() const;
    void startExtractionFlow(const QStringList &selectedPaths);
    [[nodiscard]] QString promptExtractTargetDir(const QString &archivePath,
                                                 const QString &dialogTitle);

    OperationRunner *runner_ = nullptr;
    ArchiveTableModel *archiveModel_ = nullptr;
    QSortFilterProxyModel *proxyModel_ = nullptr;

    QTabWidget *tabs_ = nullptr;

    // Tab 1: Browse / Extract / Verify
    QLineEdit *archivePathEdit_ = nullptr;
    QPushButton *browseArchiveButton_ = nullptr;
    QPushButton *inspectButton_ = nullptr;
    QPushButton *verifyButton_ = nullptr;
    QPushButton *extractAllButton_ = nullptr;
    QPushButton *extractSelectedButton_ = nullptr;

    QLabel *summaryRecipeLabel_ = nullptr;
    QLabel *summarySeedLabel_ = nullptr;
    QLabel *summaryVersionLabel_ = nullptr;
    QLabel *summaryCountsLabel_ = nullptr;
    QLabel *summaryGenFramesLabel_ = nullptr;
    QLabel *summarySizeRatioLabel_ = nullptr;

    QLineEdit *filterEdit_ = nullptr;
    QLabel *tableCountLabel_ = nullptr;
    QStackedWidget *tableStack_ = nullptr;
    QLabel *emptyStateLabel_ = nullptr;
    QTableView *fileTableView_ = nullptr;

    // Tab 2: Pack Directory
    QLineEdit *packSourceEdit_ = nullptr;
    QPushButton *browseSourceButton_ = nullptr;
    QLineEdit *packOutputEdit_ = nullptr;
    QPushButton *browseOutputButton_ = nullptr;
    QComboBox *tierCombo_ = nullptr;
    QLabel *tierRecipeLabel_ = nullptr;
    QPushButton *startPackButton_ = nullptr;

    QLabel *packResultPathLabel_ = nullptr;
    QLabel *packResultTierRecipeLabel_ = nullptr;
    QLabel *packResultSeedLabel_ = nullptr;
    QLabel *packResultCountsLabel_ = nullptr;
    QLabel *packResultInputSizeLabel_ = nullptr;
    QLabel *packResultArchiveSizeLabel_ = nullptr;
    QLabel *packResultRatioLabel_ = nullptr;
    QLabel *packResultWorkersLabel_ = nullptr;
    QPushButton *openPackedArchiveButton_ = nullptr;

    // Shared Bottom Operation Panel
    QLabel *statusTitleLabel_ = nullptr;
    QLabel *phaseLabel_ = nullptr;
    QLabel *progressDetailLabel_ = nullptr;
    QLabel *elapsedLabel_ = nullptr;
    QProgressBar *progressBar_ = nullptr;
    QPushButton *cancelButton_ = nullptr;
    QPlainTextEdit *detailEdit_ = nullptr;

    QTimer *elapsedTimer_ = nullptr;
    QElapsedTimer operationClock_;

    // UI state
    bool archiveLoaded_ = false;
    QString loadedArchivePath_;
    std::uint64_t loadedEmptyDirs_ = 0;

    QString activeInspectPath_;
    QString activeExtractTargetDir_;
    QString activePackTierName_;
    QString activePackOutputPath_;
    QString lastPackedArchivePath_;
};

} // namespace seedarc::gui
