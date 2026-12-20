// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "footer_bar.hpp"
#include "operation_runner.hpp"
#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"
#include "theme.hpp"

#include <QElapsedTimer>
#include <QList>
#include <QMainWindow>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <variant>

class QButtonGroup;
class QCloseEvent;
class QEvent;
class QLabel;
class QMessageBox;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QStackedWidget;
class QTimer;
class QToolButton;

namespace seedarc::gui {

class AnimatedRailIndicator;
class AppendPage;
class BrowsePage;
class ConsolidatePage;
class PackPage;
class SettingsPage;
class SplicePage;
class SplitArchiveDialog;
class RemoveArchiveDialog;

class MainWindow : public QMainWindow {
    Q_OBJECT

  public:
    enum class ModuleIndex : int {
        Browse = 0,
        Pack = 1,
        Append = 2,
        Consolidate = 3,
        Splice = 4,
        Settings = 5,
    };

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override = default;

    void selectModule(ModuleIndex module);
    void applyStartupThemeOverride(const QString &paletteKey, std::optional<bool> darkMode);
    void openArchiveInBrowse(const QString &archivePath);

  protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
#ifdef _WIN32
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
#endif

  private slots:
    void onModuleSelected(int index);

    void onSettingsChanged(const seedarc::gui::AppSettings &newSettings);
    void onAppearanceExplicitlySelected(const seedarc::gui::AppearanceConfig &appearance);
    void onResetToFactoryRequested();

    void onPackRequested(const seedarc::gui::PackRequest &request);
    void onAppendRequested(const seedarc::gui::AppendRequest &request);
    void onConsolidateRequested(const seedarc::gui::ConsolidateRequest &request);
    void onCheckSpliceRequested(const seedarc::gui::SpliceCheckRequest &request);
    void onSpliceRequested(const seedarc::gui::SpliceRequest &request);
    void onSplitGenerationsRequested(const QString &archivePath,
                                     const QList<std::uint32_t> &generations,
                                     std::uint32_t totalGenerations);
    void onCheckSplitRequested(const seedarc::gui::SplitCheckRequest &request);
    void onRemovePathsRequested(const QString &archivePath,
                                const QStringList &selectedArchivePaths);
    void onCheckRemoveRequested(const seedarc::gui::RemoveCheckRequest &request);
    void onOpenArchiveRequested(const QString &archivePath);
    void onAppendToArchiveRequested(const QString &archivePath);
    void onConsolidateArchiveRequested(const QString &archivePath);
    void onInspectRequested(const QString &archivePath);
    void onVerifyRequested(const QString &archivePath);
    void onExtractRequested(const QString &archivePath, const QStringList &selectedArchivePaths);
    void onForeignNameEncodingChosen(const QString &archivePath,
                                     seedarc::experimental::ForeignNameEncoding encoding);

    void onCancelRequested();
    void onElapsedTimerTick();

    void onRunningChanged(bool running);
    void onProgressChanged(seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total);
    void onExpansionConfirmationRequired(quint64 promptId, quint64 outputBytes,
                                         quint64 archiveBytes);

    void onPackFinished(const seedarc::experimental::PackSummary &summary);
    void onAppendFinished(const seedarc::experimental::AppendSummary &summary);
    void onConsolidateFinished(const seedarc::experimental::ConsolidateSummary &summary);
    void onSpliceCheckFinished(const QStringList &archivePaths, const QString &outputArchive,
                               const seedarc::experimental::GenerationsCheck &check);
    void onSpliceFinished(const seedarc::experimental::SpliceSummary &summary);
    void onSplitCheckFinished(const QString &archivePath, const QList<std::uint32_t> &generations,
                              const QString &outputArchive,
                              const seedarc::experimental::GenerationsCheck &check);
    void onSplitFinished(const seedarc::experimental::SplitSummary &summary);
    void onRemoveCheckFinished(const QString &archivePath, const QStringList &selectedArchivePaths,
                               const QString &outputArchive,
                               const seedarc::experimental::RemovePlan &plan);
    void onRemoveFinished(const seedarc::experimental::RemoveSummary &summary);
    void onExtractFinished(const seedarc::experimental::ExtractSummary &summary);
    void onVerifyFinished(const seedarc::experimental::VerifySummary &summary);
    void onInspectFinished(const seedarc::experimental::ArchiveDescription &description,
                           const seedarc::experimental::ArchiveListing &listing);
    void onForeignInspectFinished(const seedarc::experimental::ForeignListing &listing,
                                  quint64 archiveBytes);
    void onForeignExtractFinished(const seedarc::experimental::ForeignExtractSummary &summary);
    void onForeignPackFinished(const seedarc::experimental::ForeignCreateSummary &summary);
    void onDescribeFinished(const QString &archivePath,
                            const seedarc::experimental::ArchiveDescription &description);
    void onOperationCancelled(seedarc::gui::OperationKind kind);
    void onOperationFailed(seedarc::gui::OperationKind kind, seedarc::ErrorCode code,
                           const QString &title, const QString &message);
    void onPreflightCancelled(seedarc::gui::OperationKind kind);
    void onPreflightFailed(seedarc::gui::OperationKind kind, seedarc::ErrorCode code,
                           const QString &title, const QString &message);

  private:
    enum class DescribeTarget : std::uint8_t {
        None,
        Append,
        Consolidate,
    };

    struct PendingDescribeRequest {
        QString archivePath;
        DescribeTarget target = DescribeTarget::None;
    };
    using PendingPreflightRequest =
        std::variant<std::monostate, PendingDescribeRequest, SpliceCheckRequest, SplitCheckRequest,
                     RemoveCheckRequest>;

    void requestArchiveDescribe(const QString &archivePath, DescribeTarget target);
    void cancelSplicePreflight();
    void cancelSplitPreflight();
    void cancelRemovePreflight();
    bool drainPendingPreflight();
    void setupUi();
    QWidget *createModuleRail();
    void createWindowCaptionControls(QWidget *parent);
    void positionWindowCaptionControls();
    void updateWindowCaptionIcons(const ThemeTokens &tokens);
    void applyNativeWindowFrame();
    void connectSignals();
    void applyCurrentTheme();
    void updateRailIcons(const ThemeTokens &tokens);
    void updateWindowTitle();
    void updateFooterIdleSummary(bool forceReset = false);
    void dismissActiveExpansionDialog();

    [[nodiscard]] QString promptExtractTargetDir(const QString &archivePath,
                                                 const QString &dialogTitle);
    void reportOperationFailure(OperationKind kind, seedarc::ErrorCode code, const QString &title,
                                const QString &message);
    // ADR-0023 / ADR-0024: asks for the password of a foreign archive after the core said one is
    // needed or wrong, then repeats the inspect or extract; false when this failure is not about
    // a password the page can ask for.
    bool retryForeignWithPassword(OperationKind kind, seedarc::ErrorCode code,
                                  const QString &message);
    void forgetForeignPassword();

    SettingsStore settingsStore_;
    AppSettings settings_;
    PaletteId activePalette_ = PaletteId::Cobalt;
    bool activeDarkMode_ = true;
    bool startupPaletteOverridden_ = false;
    bool startupDarkOverridden_ = false;
    bool closing_ = false;
    bool hasStickyFooterOutcome_ = false;
    bool initialRailSynced_ = false;
    bool nativeFrameApplied_ = false;
    std::uint64_t activeExpansionPromptId_ = 0;

    QPointer<QMessageBox> activeCloseDialog_;
    QPointer<QMessageBox> activeExpansionDialog_;
    QPointer<QMessageBox> activeErrorDialog_;
    QPointer<SplitArchiveDialog> activeSplitDialog_;
    QPointer<RemoveArchiveDialog> activeRemoveDialog_;

    OperationRunner *runner_ = nullptr;
    OperationRunner *preflightRunner_ = nullptr;
    QTimer *elapsedTimer_ = nullptr;
    QElapsedTimer operationClock_;

    // Shell widgets
    QButtonGroup *railGroup_ = nullptr;
    AnimatedRailIndicator *railIndicator_ = nullptr;
    QToolButton *browseRailBtn_ = nullptr;
    QToolButton *packRailBtn_ = nullptr;
    QToolButton *appendRailBtn_ = nullptr;
    QToolButton *consolidateRailBtn_ = nullptr;
    QToolButton *spliceRailBtn_ = nullptr;
    QToolButton *settingsRailBtn_ = nullptr;
    QLabel *railBrandIcon_ = nullptr;

    QWidget *captionControls_ = nullptr;
    QPushButton *captionMinBtn_ = nullptr;
    QPushButton *captionMaxBtn_ = nullptr;
    QPushButton *captionCloseBtn_ = nullptr;

    QStackedWidget *pageStack_ = nullptr;
    BrowsePage *browsePage_ = nullptr;
    PackPage *packPage_ = nullptr;
    AppendPage *appendPage_ = nullptr;
    ConsolidatePage *consolidatePage_ = nullptr;
    SplicePage *splicePage_ = nullptr;
    SettingsPage *settingsPage_ = nullptr;
    FooterBar *footerBar_ = nullptr;

    // Active operation metadata
    QString activeInspectPath_;
    QString activeExtractTargetDir_;
    // The password of the foreign archive open in the browse page: typed by the user, kept only in
    // memory while that archive stays open, never stored or logged.
    QString foreignPasswordArchive_;
    std::optional<QString> foreignPassword_;
    // FMT-001: the encoding chosen for the legacy zip names of foreignNameEncodingArchive_.
    QString foreignNameEncodingArchive_;
    seedarc::experimental::ForeignNameEncoding foreignNameEncoding_ =
        seedarc::experimental::ForeignNameEncoding::automatic;
    std::optional<ExtractRequest> activeForeignExtract_;
    QString activePackOutputPath_;
    QString activeAppendOutputPath_;
    QString activeConsolidateOutputPath_;
    QStringList activeSpliceInputPaths_;
    QString activeSpliceOutputPath_;
    QString activeSplitSourcePath_;
    QString activeSplitOutputPath_;
    QString activeRemoveSourcePath_;
    QString activeRemoveOutputPath_;
    QString activeDescribePath_;
    DescribeTarget activeDescribeTarget_ = DescribeTarget::None;
    PendingPreflightRequest pendingPreflight_;
};

} // namespace seedarc::gui
