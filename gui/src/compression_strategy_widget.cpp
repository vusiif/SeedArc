// SPDX-License-Identifier: GPL-3.0-or-later
#include "compression_strategy_widget.hpp"

#include "motion.hpp"
#include "path_utils.hpp"
#include "seedarc/solid_archive.hpp"
#include "ui_helpers.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLatin1StringView>
#include <QLineEdit>
#include <QPushButton>
#include <QSize>
#include <QSizePolicy>
#include <QString>
#include <QStringList>
#include <QVBoxLayout>
#include <QVariant>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace seedarc::gui {

namespace {

constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
constexpr std::uint64_t kGiB = 1024ULL * kMiB;
constexpr QLatin1StringView kCustomTierKey("__custom__");

constexpr std::array<std::uint64_t, 5> kMaxExtractPresets{
    16ULL * kMiB, 32ULL * kMiB, 64ULL * kMiB, 128ULL * kMiB, 256ULL * kMiB,
};

constexpr std::array<std::uint64_t, 5> kMaxDecodeMemPresets{
    64ULL * kMiB, 128ULL * kMiB, 256ULL * kMiB, 512ULL * kMiB, 1ULL * kGiB,
};

constexpr std::array<std::uint64_t, 5> kMaxPackMemPresets{
    512ULL * kMiB, 1ULL * kGiB, 2ULL * kGiB, 4ULL * kGiB, 8ULL * kGiB,
};

// A byte count whose number and unit never wrap apart ("97.06 MiB" stays on one line).
QString unbrokenBytes(std::uint64_t bytes) {
    return formatBytes(bytes).replace(QLatin1Char(' '), QChar(0x00A0));
}

void setBadge(QLabel *label, const QString &text, const char *badgeKind) {
    if (label == nullptr) {
        return;
    }
    label->setText(text);
    label->setProperty("badge", QLatin1StringView(badgeKind));
    repolish(label);
}

template <std::size_t N>
void populateByteLimitCombo(QComboBox *combo, const std::array<std::uint64_t, N> &presets) {
    combo->clear();
    combo->addItem(QStringLiteral("不限"), QVariant());
    for (const std::uint64_t bytes : presets) {
        combo->addItem(formatCompactByteLimit(bytes),
                       QVariant::fromValue(static_cast<quint64>(bytes)));
    }
}

void selectByteLimitCombo(QComboBox *combo, std::optional<std::uint64_t> value) {
    if (!value.has_value()) {
        combo->setCurrentIndex(0);
        return;
    }
    const quint64 target = static_cast<quint64>(*value);
    for (int i = 1; i < combo->count(); ++i) {
        const QVariant data = combo->itemData(i, Qt::UserRole);
        if (data.isValid() && data.toULongLong() == target) {
            combo->setCurrentIndex(i);
            return;
        }
    }
    combo->addItem(formatCompactByteLimit(*value), QVariant::fromValue(target));
    combo->setCurrentIndex(combo->count() - 1);
}

[[nodiscard]] std::optional<std::uint64_t> readByteLimitCombo(const QComboBox *combo) {
    if (combo == nullptr || combo->currentIndex() <= 0) {
        return std::nullopt;
    }
    const QVariant data = combo->currentData(Qt::UserRole);
    if (!data.isValid()) {
        return std::nullopt;
    }
    bool ok = false;
    const quint64 val = data.toULongLong(&ok);
    if (!ok) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(val);
}

} // namespace

CompressionStrategyWidget::CompressionStrategyWidget(bool collapsible, QWidget *parent)
    : QWidget(parent), collapsible_(collapsible), detailsExpanded_(!collapsible),
      chevronProgress_(collapsible ? 0.0 : 1.0),
      lastPresetTierName_(fromArchivePath(seedarc::experimental::default_tier)),
      tokens_(themeTokens(PaletteId::Cobalt, true)) {
    setupUi();
    populateTierCombo();
    populateConstraintCombos();
    applyConfigToWidgets(CompressionConfig{});
    updateResolutionDisplay();
    updateDetailsToggleVisual();
}

void CompressionStrategyWidget::setupUi() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(metrics::kSpace3);

    // 0. Optional inherit-last-generation checkbox (hidden by default for Pack/Settings)
    inheritCheck_ = makeCheckBox(QStringLiteral("沿用上一代压缩策略"), this);
    QFont inheritFont = uiFont();
    inheritFont.setWeight(QFont::DemiBold);
    inheritCheck_->setFont(inheritFont);
    inheritCheck_->setAccessibleName(QStringLiteral("沿用上一代压缩策略"));
    inheritCheck_->setVisible(false);
    root->addWidget(inheritCheck_);

    // 1. Preference tier group (inner = 4px, outer = 12px)
    tierCombo_ = makeComboBox(this);
    tierCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    tierCombo_->setMinimumWidth(0);
    tierCombo_->setAccessibleName(QStringLiteral("偏好档位"));

    auto *tierGroup = new QVBoxLayout();
    tierGroup->setContentsMargins(0, 0, 0, 0);
    tierGroup->setSpacing(metrics::kSpace1);

    auto *tierHeader = new QHBoxLayout();
    tierHeader->setContentsMargins(0, 0, 0, 0);
    tierHeader->setSpacing(metrics::kSpace2);
    tierHeader->addWidget(makeFieldLabel(QStringLiteral("偏好档位"), this, tierCombo_));
    tierHeader->addStretch(1);

    // Shown only when the strategy departs from a plain preset (custom Seed, constraints,
    // inherited); a plain preset needs no label.
    presetBadge_ = new QLabel(QStringLiteral("匹配预设"), this);
    presetBadge_->setProperty("badge", QStringLiteral("neutral"));
    presetBadge_->setVisible(false);
    tierHeader->addWidget(presetBadge_);
    tierGroup->addLayout(tierHeader);
    tierGroup->addWidget(tierCombo_);
    root->addLayout(tierGroup);

    // 2. Active Seed / canonical recipe group (auto-synced with preset tier, editable for custom)
    seedEdit_ = new QLineEdit(this);
    seedEdit_->setFont(monoFont());
    seedEdit_->setPlaceholderText(QStringLiteral("输入 Seed（0x 可省略）或配方文本"));
    seedEdit_->setAccessibleName(QStringLiteral("压缩种子 (Seed / 配方)"));

    auto *seedGroup = new QVBoxLayout();
    seedGroup->setContentsMargins(0, 0, 0, 0);
    seedGroup->setSpacing(metrics::kSpace1);

    auto *seedHeader = new QHBoxLayout();
    seedHeader->setContentsMargins(0, 0, 0, 0);
    seedHeader->setSpacing(metrics::kSpace2);
    seedHeader->addWidget(
        makeFieldLabel(QStringLiteral("压缩种子 (Seed / 配方)"), this, seedEdit_));
    seedHeader->addStretch(1);

    clearSeedButton_ = new QPushButton(QStringLiteral("恢复预设"), this);
    clearSeedButton_->setProperty("variant", QStringLiteral("ghost"));
    clearSeedButton_->setProperty("size", QStringLiteral("sm"));
    clearSeedButton_->setVisible(false);
    clearSeedButton_->setAccessibleName(QStringLiteral("恢复为偏好档位预设种子"));
    seedHeader->addWidget(clearSeedButton_);
    seedGroup->addLayout(seedHeader);
    seedGroup->addWidget(seedEdit_);

    // 3. Read-only canonical Seed field (shows normalized 0xSeed recorded by archive)
    const QString canonicalTip =
        QStringLiteral("同一配方对应多个等价 Seed，归档与复现统一记录最小规范 Seed。");
    canonicalSeedEdit_ = new QLineEdit(this);
    canonicalSeedEdit_->setFont(monoFont());
    canonicalSeedEdit_->setReadOnly(true);
    canonicalSeedEdit_->setFocusPolicy(Qt::ClickFocus);
    canonicalSeedEdit_->setToolTip(canonicalTip);
    canonicalSeedEdit_->setAccessibleName(QStringLiteral("规范化种子"));

    auto *canonicalGroup = new QVBoxLayout();
    canonicalGroup->setContentsMargins(0, 0, 0, 0);
    canonicalGroup->setSpacing(metrics::kSpace1);

    auto *canonicalHeader = new QHBoxLayout();
    canonicalHeader->setContentsMargins(0, 0, 0, 0);
    canonicalHeader->setSpacing(metrics::kSpace2);
    auto *canonicalLabel = makeFieldLabel(QStringLiteral("规范化种子"), this, canonicalSeedEdit_);
    canonicalLabel->setToolTip(canonicalTip);
    canonicalHeader->addWidget(canonicalLabel);
    canonicalHeader->addStretch(1);

    canonicalChangedBadge_ = new QLabel(QStringLiteral("已规范化"), this);
    canonicalChangedBadge_->setProperty("badge", QStringLiteral("accent"));
    canonicalChangedBadge_->setVisible(false);
    canonicalHeader->addWidget(canonicalChangedBadge_);
    canonicalGroup->addLayout(canonicalHeader);
    canonicalGroup->addWidget(canonicalSeedEdit_);

    // 4. Live effective recipe line + memory/constraint hint
    auto *previewGroup = new QVBoxLayout();
    previewGroup->setContentsMargins(0, 0, 0, 0);
    previewGroup->setSpacing(metrics::kSpace1);

    recipeLineLabel_ = makeRecipeLineLabel(this);

    statusHintLabel_ = new QLabel(this);
    statusHintLabel_->setTextFormat(Qt::PlainText);
    statusHintLabel_->setProperty("role", QStringLiteral("muted"));
    statusHintLabel_->setWordWrap(true);
    statusHintLabel_->setToolTip(
        QStringLiteral("内存为按档位配方估算的压缩与解压峰值，实际随输入变化"));
    statusHintLabel_->setMinimumWidth(0);

    // Where the Seed fields go: in the always-open form (Settings) they follow the tier in
    // full; in the collapsible form (task pages) only the tier and a one-line summary stay
    // above the fold, and the Seed, canonical Seed and recipe move into 「高级」.
    if (collapsible_) {
        previewGroup->addWidget(statusHintLabel_);
        root->addLayout(previewGroup);
    } else {
        root->addLayout(seedGroup);
        root->addLayout(canonicalGroup);
        previewGroup->addWidget(recipeLineLabel_);
        previewGroup->addWidget(statusHintLabel_);
        root->addLayout(previewGroup);
    }

    // 4. Optional collapsible toggle bar
    QVBoxLayout *foldGroup = nullptr;
    if (collapsible_) {
        foldGroup = new QVBoxLayout();
        foldGroup->setContentsMargins(0, 0, 0, 0);
        foldGroup->setSpacing(0);

        auto *foldRow = new QHBoxLayout();
        foldRow->setContentsMargins(0, 0, 0, 0);
        foldRow->setSpacing(metrics::kSpace2);

        foldButton_ = new QPushButton(QStringLiteral("高级：Seed、约束与时间精度"), this);
        foldButton_->setProperty("variant", QStringLiteral("ghost"));
        foldButton_->setProperty("size", QStringLiteral("sm"));
        foldButton_->setIconSize(QSize(12, 12));
        foldButton_->setCursor(Qt::PointingHandCursor);
        foldButton_->setAccessibleName(QStringLiteral("展开或收起高级选项"));

        foldSummaryLabel_ = new QLabel(this);
        foldSummaryLabel_->setTextFormat(Qt::PlainText);
        foldSummaryLabel_->setProperty("role", QStringLiteral("muted"));
        foldSummaryLabel_->setFont(uiFont());
        foldSummaryLabel_->setVisible(false);

        foldRow->addWidget(foldButton_, 0, Qt::AlignLeft);
        foldRow->addStretch(1);
        foldRow->addWidget(foldSummaryLabel_);
        foldGroup->addLayout(foldRow);
        root->addLayout(foldGroup);

        connect(foldButton_, &QPushButton::clicked, this, [this]() {
            detailsExpanded_ = !detailsExpanded_;
            if (detailsSection_ != nullptr) {
                detailsSection_->setExpanded(detailsExpanded_);
            }
            updateDetailsToggleVisual();
        });
    }

    // 5. Details box (constraints + exact-times, no inner hairline separator)
    detailsContainer_ = new QWidget(this);
    auto *detailsLayout = new QVBoxLayout(detailsContainer_);
    detailsLayout->setContentsMargins(0, collapsible_ ? metrics::kSpace3 : 0, 0, 0);
    detailsLayout->setSpacing(metrics::kSpace3);
    if (collapsible_) {
        detailsLayout->addLayout(seedGroup);
        detailsLayout->addLayout(canonicalGroup);
        detailsLayout->addWidget(recipeLineLabel_);
    }

    fastDecodeCheck_ =
        makeCheckBox(QStringLiteral("快速解压优先 (fast-decode)"), detailsContainer_);
    fastDecodeCheck_->setToolTip(
        QStringLiteral("将常规 LZMA2 档位调整为体积最接近的 Zstandard 配方以加速解压"));
    detailsLayout->addWidget(fastDecodeCheck_);

    auto *limitsGrid = new QGridLayout();
    limitsGrid->setContentsMargins(0, 0, 0, 0);
    limitsGrid->setHorizontalSpacing(metrics::kSpace2);
    limitsGrid->setVerticalSpacing(metrics::kSpace1);
    limitsGrid->setColumnStretch(0, 1);
    limitsGrid->setColumnStretch(1, 1);

    maxExtractCombo_ = makeComboBox(detailsContainer_);
    maxExtractCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    maxExtractCombo_->setMinimumWidth(0);
    maxExtractCombo_->setAccessibleName(QStringLiteral("单文件解压上限"));
    auto *maxExtractLabel =
        makeFieldLabel(QStringLiteral("单文件解压上限"), detailsContainer_, maxExtractCombo_);
    maxExtractLabel->setWordWrap(true);
    maxExtractLabel->setMinimumWidth(0);
    maxExtractLabel->setAlignment(Qt::AlignLeft | Qt::AlignBottom);
    maxExtractLabel->setToolTip(QStringLiteral("限制单文件解压字节数上限 (--max-extract-bytes)"));

    maxDecodeMemCombo_ = makeComboBox(detailsContainer_);
    maxDecodeMemCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    maxDecodeMemCombo_->setMinimumWidth(0);
    maxDecodeMemCombo_->setAccessibleName(QStringLiteral("单帧解压内存上限"));
    auto *maxDecodeLabel =
        makeFieldLabel(QStringLiteral("单帧解压内存上限"), detailsContainer_, maxDecodeMemCombo_);
    maxDecodeLabel->setWordWrap(true);
    maxDecodeLabel->setMinimumWidth(0);
    maxDecodeLabel->setAlignment(Qt::AlignLeft | Qt::AlignBottom);
    maxDecodeLabel->setToolTip(QStringLiteral("限制单帧解压内存上限 (--max-decode-memory)"));

    limitsGrid->addWidget(maxExtractLabel, 0, 0);
    limitsGrid->addWidget(maxDecodeLabel, 0, 1);
    limitsGrid->addWidget(maxExtractCombo_, 1, 0);
    limitsGrid->addWidget(maxDecodeMemCombo_, 1, 1);
    detailsLayout->addLayout(limitsGrid);

    maxPackMemCombo_ = makeComboBox(detailsContainer_);
    maxPackMemCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    maxPackMemCombo_->setMinimumWidth(0);
    maxPackMemCombo_->setAccessibleName(QStringLiteral("单线程打包内存上限"));
    auto *maxPackGroup =
        makeFieldGroup(QStringLiteral("单线程打包内存上限"), maxPackMemCombo_, detailsContainer_,
                       QStringLiteral("限制单线程打包内存上限 (--max-pack-memory)"));
    detailsLayout->addLayout(maxPackGroup);

    exactTimesCheck_ =
        makeCheckBox(QStringLiteral("保留纳秒修改时间 (--exact-times)"), detailsContainer_);
    exactTimesCheck_->setToolTip(
        QStringLiteral("默认按 100 ns（NTFS 精度）截断以保持跨平台一致；勾选后保留 1 ns 精度"));
    detailsLayout->addWidget(exactTimesCheck_);

    if (collapsible_) {
        detailsSection_ = new CollapsibleSection(detailsContainer_, this);
        connect(detailsSection_, &CollapsibleSection::progressChanged, this,
                [this](qreal progress) {
                    chevronProgress_ = progress;
                    if (foldButton_ != nullptr) {
                        foldButton_->setIcon(
                            makeRotatedChevronIcon(chevronProgress_, tokens_.iconMuted, 12));
                    }
                });
        detailsSection_->setExpandedImmediate(detailsExpanded_);
        foldGroup->addWidget(detailsSection_);
    } else {
        detailsContainer_->setVisible(true);
        root->addWidget(detailsContainer_);
    }

    // Wire signals
    connect(inheritCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        if (updatingUi_) {
            return;
        }
        inheritLastGeneration_ = checked;
        updateResolutionDisplay();
        updateDetailsToggleVisual();
        emit inheritLastGenerationChanged(isInheritingLastGeneration());
        emit configChanged(config());
    });

    connect(tierCombo_, &QComboBox::activated, this, [this](int index) {
        if (updatingUi_) {
            return;
        }
        const QString selectedKey = tierCombo_->itemData(index, Qt::UserRole).toString();
        if (selectedKey == kCustomTierKey) {
            // Keep the currently displayed canonical Seed ready for editing; the Seed field
            // lives in 「高级」 on task pages, so open it.
            savedCustomSeed_ = seedEdit_->text();
            if (detailsSection_ != nullptr && !detailsExpanded_) {
                detailsExpanded_ = true;
                detailsSection_->setExpanded(true);
                updateDetailsToggleVisual();
            }
            onUserEdited();
            seedEdit_->setFocus(Qt::OtherFocusReason);
            seedEdit_->selectAll();
            return;
        }
        if (!selectedKey.isEmpty()) {
            lastPresetTierName_ = selectedKey;
        }
        onUserEdited();
    });

    connect(seedEdit_, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (updatingUi_) {
            return;
        }
        savedCustomSeed_ = text;
        if (!isCustomMode()) {
            const int customIdx = tierCombo_->findData(QString(kCustomTierKey), Qt::UserRole);
            if (customIdx >= 0) {
                updatingUi_ = true;
                tierCombo_->setCurrentIndex(customIdx);
                updatingUi_ = false;
            }
        }
        onUserEdited();
    });

    connect(clearSeedButton_, &QPushButton::clicked, this, [this]() {
        int presetIdx = tierCombo_->findData(lastPresetTierName_, Qt::UserRole);
        if (presetIdx < 0) {
            presetIdx = tierCombo_->findData(fromArchivePath(seedarc::experimental::default_tier),
                                             Qt::UserRole);
        }
        if (presetIdx >= 0) {
            savedCustomSeed_.clear();
            updatingUi_ = true;
            tierCombo_->setCurrentIndex(presetIdx);
            updatingUi_ = false;
            onUserEdited();
        }
    });

    connect(fastDecodeCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (!updatingUi_) {
            onUserEdited();
        }
    });
    connect(maxExtractCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_) {
            onUserEdited();
        }
    });
    connect(maxDecodeMemCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_) {
            onUserEdited();
        }
    });
    connect(maxPackMemCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_) {
            onUserEdited();
        }
    });
    connect(exactTimesCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (!updatingUi_) {
            onUserEdited();
        }
    });
}

void CompressionStrategyWidget::populateTierCombo() {
    tierCombo_->clear();
    const auto allTiers = seedarc::experimental::tiers();
    for (std::size_t i = 0; i < allTiers.size(); ++i) {
        const auto &tier = allTiers[i];
        const QString key = fromArchivePath(tier.name);
        tierCombo_->addItem(tierLabel(tier.name), key);
        const QString tip = QStringLiteral("配方：%1\n自动并发内存预算：%2%")
                                .arg(fromArchivePath(tier.recipe))
                                .arg(tier.memory_budget_percent);
        tierCombo_->setItemData(static_cast<int>(i), tip, Qt::ToolTipRole);
    }
    const int customIdx = tierCombo_->count();
    tierCombo_->addItem(QStringLiteral("自定义 (custom)"), QString(kCustomTierKey));
    tierCombo_->setItemData(customIdx,
                            QStringLiteral("手动输入任意合法 Seed（0x 可省略）或规范配方文本"),
                            Qt::ToolTipRole);
}

bool CompressionStrategyWidget::isCustomMode() const {
    return tierCombo_ != nullptr &&
           tierCombo_->currentData(Qt::UserRole).toString() == kCustomTierKey;
}

void CompressionStrategyWidget::populateConstraintCombos() {
    populateByteLimitCombo(maxExtractCombo_, kMaxExtractPresets);
    populateByteLimitCombo(maxDecodeMemCombo_, kMaxDecodeMemPresets);
    populateByteLimitCombo(maxPackMemCombo_, kMaxPackMemPresets);
}

void CompressionStrategyWidget::setConfig(const CompressionConfig &config) {
    updatingUi_ = true;
    applyConfigToWidgets(config);
    updatingUi_ = false;
    updateResolutionDisplay();
    updateDetailsToggleVisual();
}

void CompressionStrategyWidget::applyConfigToWidgets(const CompressionConfig &config) {
    int presetIdx = tierCombo_->findData(config.tierName.trimmed(), Qt::UserRole);
    if (presetIdx < 0) {
        presetIdx = tierCombo_->findData(fromArchivePath(seedarc::experimental::default_tier),
                                         Qt::UserRole);
    }
    if (presetIdx >= 0) {
        lastPresetTierName_ = tierCombo_->itemData(presetIdx, Qt::UserRole).toString();
    } else {
        lastPresetTierName_ = fromArchivePath(seedarc::experimental::default_tier);
    }

    const QString custom = config.customRecipeOrSeed.trimmed();
    savedCustomSeed_ = custom;
    showingInheritedInSeedEdit_ = false;
    if (!custom.isEmpty()) {
        const int customIdx = tierCombo_->findData(QString(kCustomTierKey), Qt::UserRole);
        if (customIdx >= 0) {
            tierCombo_->setCurrentIndex(customIdx);
        }
        seedEdit_->setText(custom);
    } else {
        if (presetIdx >= 0) {
            tierCombo_->setCurrentIndex(presetIdx);
        }
        seedEdit_->clear();
    }

    fastDecodeCheck_->setChecked(config.fastDecode);
    selectByteLimitCombo(maxExtractCombo_, config.maxExtractBytes);
    selectByteLimitCombo(maxDecodeMemCombo_, config.maxDecodeMemory);
    selectByteLimitCombo(maxPackMemCombo_, config.maxPackMemory);
    exactTimesCheck_->setChecked(config.exactTimes);
}

CompressionConfig CompressionStrategyWidget::config() const {
    CompressionConfig cfg;
    const QString fallbackTier = fromArchivePath(seedarc::experimental::default_tier);
    if (isCustomMode()) {
        cfg.tierName = lastPresetTierName_.isEmpty() ? fallbackTier : lastPresetTierName_;
        cfg.customRecipeOrSeed =
            (isInheritingLastGeneration() ? savedCustomSeed_ : seedEdit_->text()).trimmed();
    } else {
        const QString tierKey = tierCombo_->currentData(Qt::UserRole).toString();
        cfg.tierName = tierKey.isEmpty() ? fallbackTier : tierKey;
        cfg.customRecipeOrSeed.clear();
    }
    cfg.exactTimes = exactTimesCheck_->isChecked();
    cfg.fastDecode = fastDecodeCheck_->isChecked();
    cfg.maxExtractBytes = readByteLimitCombo(maxExtractCombo_);
    cfg.maxDecodeMemory = readByteLimitCombo(maxDecodeMemCombo_);
    cfg.maxPackMemory = readByteLimitCombo(maxPackMemCombo_);
    return cfg;
}

bool CompressionStrategyWidget::isValid() const {
    return isInheritingLastGeneration() || lastResolution_.valid;
}

CompressionResolution CompressionStrategyWidget::lastResolution() const { return lastResolution_; }

void CompressionStrategyWidget::setControlsEnabled(bool enabled) {
    controlsEnabled_ = enabled;
    updateConstraintEnablement();
}

void CompressionStrategyWidget::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    updateDetailsToggleVisual();
}

void CompressionStrategyWidget::setInheritModeEnabled(bool enabled, const QString &checkboxText) {
    inheritModeEnabled_ = enabled;
    const QString label =
        checkboxText.isEmpty() ? QStringLiteral("沿用上一代压缩策略") : checkboxText;
    inheritBadgeText_ = label.contains(QStringLiteral("最后一代")) ? QStringLiteral("沿用最后一代")
                                                                   : QStringLiteral("沿用上一代");
    if (inheritCheck_ != nullptr) {
        inheritCheck_->setText(label);
        inheritCheck_->setAccessibleName(label);
        inheritCheck_->setVisible(enabled);
    }
    updateResolutionDisplay();
    updateDetailsToggleVisual();
}

void CompressionStrategyWidget::setInheritLastGeneration(bool inherit) {
    inheritLastGeneration_ = inherit;
    if (inheritCheck_ != nullptr) {
        updatingUi_ = true;
        inheritCheck_->setChecked(inherit);
        updatingUi_ = false;
    }
    updateResolutionDisplay();
    updateDetailsToggleVisual();
}

bool CompressionStrategyWidget::isInheritingLastGeneration() const noexcept {
    return inheritModeEnabled_ && inheritLastGeneration_;
}

void CompressionStrategyWidget::setInheritedRecipePreview(
    const QString &canonicalRecipe, std::optional<std::uint32_t> canonicalSeed,
    const QString &emptyHint) {
    inheritedRecipe_ = canonicalRecipe.trimmed();
    inheritedCanonicalSeed_ = canonicalSeed;
    inheritedEmptyHint_ = emptyHint;
    if (isInheritingLastGeneration()) {
        updateResolutionDisplay();
    }
}

void CompressionStrategyWidget::setExactTimesVisible(bool visible) {
    exactTimesVisible_ = visible;
    if (exactTimesCheck_ != nullptr) {
        exactTimesCheck_->setVisible(visible);
    }
    if (foldButton_ != nullptr) {
        if (visible) {
            foldButton_->setText(QStringLiteral("高级：Seed、约束与时间精度"));
            foldButton_->setAccessibleName(QStringLiteral("展开或收起高级选项"));
        } else {
            foldButton_->setText(QStringLiteral("高级：Seed 与档位约束"));
            foldButton_->setAccessibleName(QStringLiteral("展开或收起高级选项"));
        }
    }
    updateDetailsToggleVisual();
}

void CompressionStrategyWidget::updateConstraintEnablement() {
    const bool inheriting = isInheritingLastGeneration();
    const bool customMode = isCustomMode();
    const bool strategyInteractive = controlsEnabled_ && !inheriting;
    const bool constraintsInteractive = strategyInteractive && !customMode;

    if (inheritCheck_ != nullptr) {
        inheritCheck_->setEnabled(controlsEnabled_);
    }
    tierCombo_->setEnabled(strategyInteractive);
    seedEdit_->setEnabled(strategyInteractive);
    exactTimesCheck_->setEnabled(controlsEnabled_);
    if (foldButton_ != nullptr) {
        foldButton_->setEnabled(true);
    }

    fastDecodeCheck_->setEnabled(constraintsInteractive);
    maxExtractCombo_->setEnabled(constraintsInteractive);
    maxDecodeMemCombo_->setEnabled(constraintsInteractive);
    maxPackMemCombo_->setEnabled(constraintsInteractive);

    QString disabledTip;
    if (inheriting) {
        disabledTip = QStringLiteral("当前沿用原归档配方，档位约束不生效");
    } else if (customMode) {
        disabledTip = QStringLiteral("当前为自定义种子模式，档位约束不生效");
    }
    maxExtractCombo_->setToolTip(disabledTip);
    maxDecodeMemCombo_->setToolTip(disabledTip);
    maxPackMemCombo_->setToolTip(disabledTip);

    clearSeedButton_->setVisible(customMode && !inheriting);
    clearSeedButton_->setEnabled(strategyInteractive && customMode);
}

void CompressionStrategyWidget::updateResolutionDisplay() {
    if (isInheritingLastGeneration()) {
        lastResolution_ = CompressionResolution{};
        lastResolution_.valid = true;
        lastResolution_.isCustomRecipe = false;
        lastResolution_.effectiveRecipe = inheritedRecipe_;
        lastResolution_.canonicalSeed = inheritedCanonicalSeed_;

        updateConstraintEnablement();
        setBadge(presetBadge_, inheritBadgeText_, "neutral");
        presetBadge_->setVisible(true);
        canonicalChangedBadge_->setVisible(false);
        seedEdit_->setProperty("invalid", false);
        repolish(seedEdit_);

        if (inheritedRecipe_.isEmpty()) {
            const QString inheritedHex = inheritedCanonicalSeed_.has_value()
                                             ? formatSeedHex(*inheritedCanonicalSeed_)
                                             : QStringLiteral("—");
            showingInheritedInSeedEdit_ = true;
            if (seedEdit_->text() != inheritedHex) {
                updatingUi_ = true;
                seedEdit_->setText(inheritedHex);
                updatingUi_ = false;
            }
            canonicalSeedEdit_->setText(inheritedHex);
            recipeLineLabel_->setText(inheritedEmptyHint_.isEmpty() ? QStringLiteral("—")
                                                                    : inheritedEmptyHint_);
            statusHintLabel_->setProperty("role", QStringLiteral("muted"));
            repolish(statusHintLabel_);
            statusHintLabel_->clear();
            statusHintLabel_->setVisible(false);
            return;
        }

        const std::string recipeUtf8 = inheritedRecipe_.toUtf8().toStdString();
        if (!lastResolution_.canonicalSeed.has_value()) {
            if (const auto resolved = seedarc::experimental::resolve_recipe(recipeUtf8);
                resolved.has_value()) {
                lastResolution_.canonicalSeed = resolved->recipe_seed;
            }
        }
        if (const auto packMem = seedarc::experimental::recipe_pack_memory(recipeUtf8);
            packMem.has_value()) {
            lastResolution_.packMemoryBytes = *packMem;
        }
        if (const auto decodeMem = seedarc::experimental::recipe_decode_memory(recipeUtf8);
            decodeMem.has_value()) {
            lastResolution_.decodeMemoryBytes = *decodeMem;
        }

        const QString inheritedHex = lastResolution_.canonicalSeed.has_value()
                                         ? formatSeedHex(*lastResolution_.canonicalSeed)
                                         : QStringLiteral("—");
        showingInheritedInSeedEdit_ = true;
        if (seedEdit_->text() != inheritedHex) {
            updatingUi_ = true;
            seedEdit_->setText(inheritedHex);
            updatingUi_ = false;
        }
        canonicalSeedEdit_->setText(inheritedHex);
        recipeLineLabel_->setText(inheritedRecipe_);

        QString hint = formatRecipeFeatures(recipeUtf8);
        if (lastResolution_.packMemoryBytes.has_value() &&
            lastResolution_.decodeMemoryBytes.has_value()) {
            if (!hint.isEmpty()) {
                hint.append(QLatin1Char('\n'));
            }
            hint.append(QStringLiteral("内存：压缩 %1 · 解压 %2")
                            .arg(unbrokenBytes(*lastResolution_.packMemoryBytes),
                                 unbrokenBytes(*lastResolution_.decodeMemoryBytes)));
        }

        statusHintLabel_->setProperty("role", QStringLiteral("muted"));
        repolish(statusHintLabel_);
        statusHintLabel_->setText(hint);
        statusHintLabel_->setVisible(!hint.isEmpty());
        return;
    }

    const bool customMode = isCustomMode();
    if (showingInheritedInSeedEdit_) {
        showingInheritedInSeedEdit_ = false;
        if (customMode && seedEdit_->text() != savedCustomSeed_) {
            updatingUi_ = true;
            seedEdit_->setText(savedCustomSeed_);
            updatingUi_ = false;
        }
    }
    const CompressionConfig cfg = config();

    if (customMode && cfg.customRecipeOrSeed.isEmpty()) {
        lastResolution_ = CompressionResolution{};
        lastResolution_.valid = false;
        lastResolution_.isCustomRecipe = true;
        lastResolution_.errorMessage = QStringLiteral(
            "自定义模式下请输入 Seed（0x 可省略）或配方文本，或切换回上方偏好档位。");
    } else {
        lastResolution_ = resolveCompressionConfig(cfg);
    }
    updateConstraintEnablement();

    if (customMode) {
        setBadge(presetBadge_, QStringLiteral("自定义种子"), "accent");
        presetBadge_->setVisible(true);
    } else if (cfg.hasConstraints()) {
        setBadge(presetBadge_, QStringLiteral("带约束"), "accent");
        presetBadge_->setVisible(true);
    } else {
        setBadge(presetBadge_, QStringLiteral("匹配预设"), "neutral");
        presetBadge_->setVisible(false);
    }

    if (!lastResolution_.valid) {
        if (!customMode && seedEdit_->text() != QStringLiteral("—")) {
            updatingUi_ = true;
            seedEdit_->setText(QStringLiteral("—"));
            updatingUi_ = false;
        }
        recipeLineLabel_->setText(QStringLiteral("—"));
        canonicalSeedEdit_->setText(QStringLiteral("—"));
        canonicalChangedBadge_->setVisible(false);
        seedEdit_->setProperty("invalid", customMode);
        repolish(seedEdit_);

        statusHintLabel_->setProperty("role", QStringLiteral("errorHint"));
        repolish(statusHintLabel_);
        statusHintLabel_->setText(
            lastResolution_.errorMessage.isEmpty()
                ? QStringLiteral("当前压缩配置无效，请检查种子 / 配方或约束条件。")
                : lastResolution_.errorMessage);
        statusHintLabel_->setVisible(true);
        return;
    }

    const QString canonicalHex = lastResolution_.canonicalSeed.has_value()
                                     ? formatSeedHex(*lastResolution_.canonicalSeed)
                                     : QStringLiteral("—");

    // In preset mode, keep the Seed input box synced with the preset's canonical 0xSeed.
    if (!customMode && lastResolution_.canonicalSeed.has_value()) {
        if (seedEdit_->text() != canonicalHex) {
            updatingUi_ = true;
            seedEdit_->setText(canonicalHex);
            updatingUi_ = false;
        }
    }

    canonicalSeedEdit_->setText(canonicalHex);
    const bool normalizedFromCustom =
        customMode && lastResolution_.canonicalSeed.has_value() &&
        (!lastResolution_.givenSeed.has_value() ||
         *lastResolution_.givenSeed != *lastResolution_.canonicalSeed);
    canonicalChangedBadge_->setVisible(normalizedFromCustom);

    seedEdit_->setProperty("invalid", false);
    repolish(seedEdit_);

    recipeLineLabel_->setText(lastResolution_.effectiveRecipe);

    QString hint = formatRecipeFeatures(lastResolution_.effectiveRecipe.toUtf8().toStdString());
    if (lastResolution_.packMemoryBytes.has_value() &&
        lastResolution_.decodeMemoryBytes.has_value()) {
        if (!hint.isEmpty()) {
            hint.append(QLatin1Char('\n'));
        }
        hint.append(QStringLiteral("内存：压缩 %1 · 解压 %2")
                        .arg(unbrokenBytes(*lastResolution_.packMemoryBytes),
                             unbrokenBytes(*lastResolution_.decodeMemoryBytes)));
    }

    if (!lastResolution_.constraintChanges.empty()) {
        QStringList parts;
        parts.reserve(static_cast<qsizetype>(lastResolution_.constraintChanges.size()));
        for (const auto &ch : lastResolution_.constraintChanges) {
            parts.push_back(QStringLiteral("%1 (%2: %3 → %4)")
                                .arg(fromArchivePath(ch.constraint), fromArchivePath(ch.field),
                                     fromArchivePath(ch.from), fromArchivePath(ch.to)));
        }
        if (!hint.isEmpty()) {
            hint.append(QLatin1Char('\n'));
        }
        hint.append(QStringLiteral("约束调整：%1").arg(parts.join(QStringLiteral("；"))));
    }

    statusHintLabel_->setProperty("role", QStringLiteral("muted"));
    repolish(statusHintLabel_);
    statusHintLabel_->setText(hint);
    statusHintLabel_->setVisible(!hint.isEmpty());
}

void CompressionStrategyWidget::updateDetailsToggleVisual() {
    if (!collapsible_ || foldButton_ == nullptr || foldSummaryLabel_ == nullptr) {
        return;
    }

    foldButton_->setIcon(makeRotatedChevronIcon(chevronProgress_, tokens_.iconMuted, 12));

    const CompressionConfig cfg = config();
    const bool inheriting = isInheritingLastGeneration();
    int activeExtras = 0;
    if (!inheriting && !isCustomMode()) {
        if (cfg.fastDecode) {
            ++activeExtras;
        }
        if (cfg.maxExtractBytes.has_value()) {
            ++activeExtras;
        }
        if (cfg.maxDecodeMemory.has_value()) {
            ++activeExtras;
        }
        if (cfg.maxPackMemory.has_value()) {
            ++activeExtras;
        }
    }
    if (exactTimesVisible_ && cfg.exactTimes) {
        ++activeExtras;
    }

    if (activeExtras > 0) {
        foldSummaryLabel_->setText(QStringLiteral("已启 %1 项").arg(activeExtras));
        foldSummaryLabel_->setVisible(true);
    } else {
        foldSummaryLabel_->clear();
        foldSummaryLabel_->setVisible(false);
    }
}

void CompressionStrategyWidget::onUserEdited() {
    updateResolutionDisplay();
    updateDetailsToggleVisual();
    emit configChanged(config());
}

} // namespace seedarc::gui
