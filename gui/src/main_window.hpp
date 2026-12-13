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
#include <QMainWindow>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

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

class MainWindow : public QMainWindow {
    Q_OBJECT

  public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override = default;

    void selectModule(int index);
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
    void onResetToFactoryRequested();

    void onPackRequested(const seedarc::gui::PackRequest &request);
    void onAppendRequested(const seedarc::gui::AppendRequest &request);
    void onConsolidateRequested(const seedarc::gui::ConsolidateRequest &request);
    void onOpenArchiveRequested(const QString &archivePath);
    void onAppendToArchiveRequested(const QString &archivePath);
    void onConsolidateArchiveRequested(const QString &archivePath);
    void onInspectRequested(const QString &archivePath);
    void onVerifyRequested(const QString &archivePath);
    void onExtractRequested(const QString &archivePath, const QStringList &selectedArchivePaths);

    void onCancelRequested();
    void onElapsedTimerTick();

    void onRunningChanged(bool running);
    void onProgressChanged(seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total);
    void onExpansionConfirmationRequired(quint64 promptId, quint64 outputBytes,
                                         quint64 archiveBytes);

    void onPackFinished(const seedarc::experimental::PackSummary &summary);
    void onAppendFinished(const seedarc::experimental::AppendSummary &summary);
    void onConsolidateFinished(const seedarc::experimental::ConsolidateSummary &summary);
    void onExtractFinished(const seedarc::experimental::ExtractSummary &summary);
    void onVerifyFinished(const seedarc::experimental::VerifySummary &summary);
    void onInspectFinished(const seedarc::experimental::ArchiveDescription &description,
                           const seedarc::experimental::ArchiveListing &listing);
    void onDescribeFinished(const QString &archivePath,
                            const seedarc::experimental::ArchiveDescription &description);
    void onOperationCancelled(seedarc::gui::OperationKind kind);
    void onOperationFailed(seedarc::gui::OperationKind kind, seedarc::ErrorCode code,
                           const QString &title, const QString &message);

  private:
    enum class DescribeTarget : std::uint8_t {
        None,
        Append,
        Consolidate,
    };

    void requestArchiveDescribe(const QString &archivePath, DescribeTarget target);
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

    OperationRunner *runner_ = nullptr;
    QTimer *elapsedTimer_ = nullptr;
    QElapsedTimer operationClock_;

    // Shell widgets
    QButtonGroup *railGroup_ = nullptr;
    AnimatedRailIndicator *railIndicator_ = nullptr;
    QToolButton *browseRailBtn_ = nullptr;
    QToolButton *packRailBtn_ = nullptr;
    QToolButton *appendRailBtn_ = nullptr;
    QToolButton *consolidateRailBtn_ = nullptr;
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
    SettingsPage *settingsPage_ = nullptr;
    FooterBar *footerBar_ = nullptr;

    // Active operation metadata
    QString activeInspectPath_;
    QString activeExtractTargetDir_;
    QString activePackOutputPath_;
    QString activeAppendOutputPath_;
    QString activeConsolidateOutputPath_;
    QString activeDescribePath_;
    DescribeTarget activeDescribeTarget_ = DescribeTarget::None;
};

} // namespace seedarc::gui
