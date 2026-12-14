// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "settings_store.hpp"
#include "theme.hpp"

#include <QString>
#include <QWidget>

#include <cstdint>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace seedarc::gui {

class CollapsibleSection;

class CompressionStrategyWidget : public QWidget {
    Q_OBJECT

  public:
    explicit CompressionStrategyWidget(bool collapsible, QWidget *parent = nullptr);

    void setConfig(const CompressionConfig &config);
    [[nodiscard]] CompressionConfig config() const;
    [[nodiscard]] bool isValid() const;
    [[nodiscard]] CompressionResolution lastResolution() const;
    void setControlsEnabled(bool enabled);
    void applyThemeColors(const ThemeTokens &tokens);

    void setInheritModeEnabled(bool enabled,
                               const QString &checkboxText = QStringLiteral("沿用上一代压缩策略"));
    void setInheritLastGeneration(bool inherit);
    [[nodiscard]] bool isInheritingLastGeneration() const noexcept;
    void setInheritedRecipePreview(
        const QString &canonicalRecipe, std::optional<std::uint32_t> canonicalSeed,
        const QString &emptyHint = QStringLiteral("请先选择源归档以查看上一代配方"));
    void setExactTimesVisible(bool visible);

  signals:
    void configChanged(const seedarc::gui::CompressionConfig &config);
    void inheritLastGenerationChanged(bool inherit);

  private:
    void setupUi();
    void populateTierCombo();
    void populateConstraintCombos();
    void applyConfigToWidgets(const CompressionConfig &config);
    void updateResolutionDisplay();
    void updateDetailsToggleVisual();
    void updateConstraintEnablement();
    void onUserEdited();
    [[nodiscard]] bool isCustomMode() const;

    bool collapsible_ = true;
    bool detailsExpanded_ = false;
    bool controlsEnabled_ = true;
    bool updatingUi_ = false;
    bool inheritModeEnabled_ = false;
    bool inheritLastGeneration_ = false;
    bool exactTimesVisible_ = true;
    bool showingInheritedInSeedEdit_ = false;
    qreal chevronProgress_ = 0.0;

    QString lastPresetTierName_;
    QString savedCustomSeed_;
    QString inheritBadgeText_ = QStringLiteral("沿用上一代");
    QString inheritedRecipe_;
    std::optional<std::uint32_t> inheritedCanonicalSeed_;
    QString inheritedEmptyHint_ = QStringLiteral("请先选择源归档以查看上一代配方");
    ThemeTokens tokens_;
    CompressionResolution lastResolution_;

    QCheckBox *inheritCheck_ = nullptr;
    QLabel *presetBadge_ = nullptr;
    QComboBox *tierCombo_ = nullptr;
    QLineEdit *seedEdit_ = nullptr;
    QPushButton *clearSeedButton_ = nullptr;
    QLineEdit *canonicalSeedEdit_ = nullptr;
    QLabel *canonicalChangedBadge_ = nullptr;
    QLabel *recipeLineLabel_ = nullptr;
    QLabel *statusHintLabel_ = nullptr;

    QPushButton *foldButton_ = nullptr;
    QLabel *foldSummaryLabel_ = nullptr;
    CollapsibleSection *detailsSection_ = nullptr;
    QWidget *detailsContainer_ = nullptr;

    QCheckBox *fastDecodeCheck_ = nullptr;
    QComboBox *maxExtractCombo_ = nullptr;
    QComboBox *maxDecodeMemCombo_ = nullptr;
    QComboBox *maxPackMemCombo_ = nullptr;
    QCheckBox *exactTimesCheck_ = nullptr;
};

} // namespace seedarc::gui
