// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "settings_store.hpp"
#include "theme.hpp"

#include <QWidget>

#include <optional>
#include <vector>

class QBoxLayout;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QResizeEvent;

namespace seedarc::gui {

class CompressionStrategyWidget;

class SettingsPage : public QWidget {
    Q_OBJECT

  public:
    explicit SettingsPage(QWidget *parent = nullptr);

    void setSettings(const AppSettings &settings);
    void setAppearanceDisplay(const AppearanceConfig &displayed,
                              const std::optional<AppearanceConfig> &persisted = std::nullopt);
    [[nodiscard]] AppSettings settings() const;
    void setControlsEnabled(bool enabled);
    void applyThemeColors(const ThemeTokens &tokens);

  signals:
    void settingsChanged(const seedarc::gui::AppSettings &settings);
    void appearanceExplicitlySelected(const seedarc::gui::AppearanceConfig &appearance);
    void resetToFactoryRequested();
    void backToPackRequested();

  protected:
    void resizeEvent(QResizeEvent *event) override;

  private:
    void setupUi();
    QWidget *createLeftControlPane();
    QWidget *createRightCanvasPane();
    void updateResponsiveColumns();
    void updatePaletteSwatchIcons();
    void populateRuntimeCombos();
    void applySettingsToWidgets(const AppSettings &settings);
    void applyAppearanceToWidgets(const AppearanceConfig &appearance);
    void updateShellSeed();
    void updateSummaryCard();
    void onUserEdited(bool fromAppearance);

    ThemeTokens tokens_;
    AppSettings currentSettings_;
    AppearanceConfig displayedAppearance_;
    std::optional<bool> twoColumnMode_;
    bool updatingUi_ = false;

    // Left pane
    QPushButton *backToPackButton_ = nullptr;
    QLabel *summaryTierValue_ = nullptr;
    QLabel *summaryExactTimesValue_ = nullptr;
    QLabel *summaryThreadsValue_ = nullptr;
    QLabel *summaryMemBudgetValue_ = nullptr;
    QLabel *summaryAppearanceValue_ = nullptr;

    // Right bar & cards
    QWidget *pageContainer_ = nullptr;
    QFrame *appearanceCard_ = nullptr;
    QWidget *columnsContainer_ = nullptr;
    QBoxLayout *columnsLayout_ = nullptr;
    QFrame *leftSettingCard_ = nullptr;
    QFrame *rightSettingCard_ = nullptr;
    QPushButton *resetFactoryButton_ = nullptr;
    CompressionStrategyWidget *strategyWidget_ = nullptr;

    QComboBox *packJobsCombo_ = nullptr;
    QComboBox *extractJobsCombo_ = nullptr;
    QComboBox *memBudgetCombo_ = nullptr;
    QLineEdit *maxFilesEdit_ = nullptr;
    QLineEdit *maxOutputEdit_ = nullptr;
    QCheckBox *recheckContentsCheck_ = nullptr;
    QLabel *runtimeValidationHint_ = nullptr;

    QButtonGroup *paletteGroup_ = nullptr;
    std::vector<QPushButton *> paletteButtons_;
    QButtonGroup *modeGroup_ = nullptr;
    QPushButton *darkModeButton_ = nullptr;
    QPushButton *lightModeButton_ = nullptr;
    QCheckBox *utcTimesCheck_ = nullptr;
    QComboBox *shellFormatCombo_ = nullptr;
    QLineEdit *shellSeedEdit_ = nullptr;
    QLabel *shellSeedHint_ = nullptr;
};

} // namespace seedarc::gui
