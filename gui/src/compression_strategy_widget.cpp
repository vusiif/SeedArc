// SPDX-License-Identifier: GPL-3.0-or-later
#include "compression_strategy_widget.hpp"

#include "path_utils.hpp"
#include "seedarc/solid_archive.hpp"
#include "ui_helpers.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QFrame>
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
#include <QStyle>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace seedarc::gui {

namespace {

constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
constexpr std::uint64_t kGiB = 1024ULL * kMiB;

constexpr std::array<std::uint64_t, 5> kMaxExtractPresets{
    16ULL * kMiB, 32ULL * kMiB, 64ULL * kMiB, 128ULL * kMiB, 256ULL * kMiB,
};

constexpr std::array<std::uint64_t, 5> kMaxDecodeMemPresets{
    64ULL * kMiB, 128ULL * kMiB, 256ULL * kMiB, 512ULL * kMiB, 1ULL * kGiB,
};

constexpr std::array<std::uint64_t, 5> kMaxPackMemPresets{
    512ULL * kMiB, 1ULL * kGiB, 2ULL * kGiB, 4ULL * kGiB, 8ULL * kGiB,
};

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
    root->setSpacing(7);

    // 1. Preference tier row
    tierCombo_ = makeComboBox(this);
    tierCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    tierCombo_->setAccessibleName(QStringLiteral("偏好档位预设"));

    auto *tierHeader = new QHBoxLayout();
    tierHeader->setContentsMargins(0, 0, 0, 0);
    tierHeader->setSpacing(6);
    tierHeader->addWidget(makeFieldLabel(QStringLiteral("偏好档位预设"), this, tierCombo_));
    tierHeader->addStretch(1);

    presetBadge_ = new QLabel(QStringLiteral("匹配预设"), this);
    presetBadge_->setProperty("badge", QStringLiteral("neutral"));
    tierHeader->addWidget(presetBadge_);
    root->addLayout(tierHeader);
    root->addWidget(tierCombo_);

    // 2. Custom 0xSeed / canonical recipe row
    seedEdit_ = new QLineEdit(this);
    seedEdit_->setFont(monoFont());
    seedEdit_->setPlaceholderText(QStringLiteral("留空使用上方档位，或输入 0xSeed / 配方文本"));
    seedEdit_->setAccessibleName(QStringLiteral("自定义 Seed 或配方"));

    auto *seedHeader = new QHBoxLayout();
    seedHeader->setContentsMargins(0, 2, 0, 0);
    seedHeader->setSpacing(6);
    seedHeader->addWidget(makeFieldLabel(QStringLiteral("自定义 Seed 或配方"), this, seedEdit_));
    seedHeader->addStretch(1);

    clearSeedButton_ = new QPushButton(QStringLiteral("清空"), this);
    clearSeedButton_->setProperty("variant", QStringLiteral("ghost"));
    clearSeedButton_->setProperty("size", QStringLiteral("sm"));
    clearSeedButton_->setVisible(false);
    clearSeedButton_->setAccessibleName(QStringLiteral("清空自定义 Seed 或配方"));
    seedHeader->addWidget(clearSeedButton_);
    root->addLayout(seedHeader);
    root->addWidget(seedEdit_);

    // 3. Live effective recipe line + hint
    recipeLineLabel_ = makeRecipeLineLabel(this);
    root->addWidget(recipeLineLabel_);

    statusHintLabel_ = new QLabel(this);
    statusHintLabel_->setProperty("role", QStringLiteral("muted"));
    statusHintLabel_->setWordWrap(true);
    statusHintLabel_->setMinimumWidth(0);
    root->addWidget(statusHintLabel_);

    // 4. Optional collapsible toggle bar
    if (collapsible_) {
        auto *foldRow = new QHBoxLayout();
        foldRow->setContentsMargins(0, 2, 0, 0);
        foldRow->setSpacing(6);

        foldButton_ = new QPushButton(QStringLiteral("展开 / 调整约束与时间精度"), this);
        foldButton_->setProperty("variant", QStringLiteral("ghost"));
        foldButton_->setProperty("size", QStringLiteral("sm"));
        foldButton_->setIconSize(QSize(12, 12));
        foldButton_->setCursor(Qt::PointingHandCursor);

        foldSummaryLabel_ = new QLabel(this);
        foldSummaryLabel_->setProperty("role", QStringLiteral("muted"));

        foldRow->addWidget(foldButton_, 0, Qt::AlignLeft);
        foldRow->addStretch(1);
        foldRow->addWidget(foldSummaryLabel_);
        root->addLayout(foldRow);

        connect(foldButton_, &QPushButton::clicked, this, [this]() {
            detailsExpanded_ = !detailsExpanded_;
            detailsContainer_->setVisible(detailsExpanded_);
            updateDetailsToggleVisual();
        });
    }

    // 5. Details box (constraints + exact-times + reserved note)
    detailsContainer_ = new QWidget(this);
    auto *detailsLayout = new QVBoxLayout(detailsContainer_);
    detailsLayout->setContentsMargins(0, 4, 0, 0);
    detailsLayout->setSpacing(7);

    auto *sep = new QFrame(detailsContainer_);
    sep->setFrameShape(QFrame::HLine);
    sep->setObjectName(QStringLiteral("RailSeparator"));
    detailsLayout->addWidget(sep);

    fastDecodeCheck_ =
        makeCheckBox(QStringLiteral("快速解压优先 (fast-decode)"), detailsContainer_);
    fastDecodeCheck_->setToolTip(
        QStringLiteral("将常规 LZMA2 档位调整为体积最接近的 Zstandard 配方以加速解压"));
    detailsLayout->addWidget(fastDecodeCheck_);

    auto *grid = new QGridLayout();
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(7);
    grid->setVerticalSpacing(6);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);

    maxExtractCombo_ = makeComboBox(detailsContainer_);
    maxExtractCombo_->setAccessibleName(QStringLiteral("单文件解压上限"));
    auto *maxExtractLabel =
        makeFieldLabel(QStringLiteral("单文件解压上限"), detailsContainer_, maxExtractCombo_);
    maxExtractLabel->setWordWrap(true);
    maxExtractLabel->setMinimumWidth(0);
    maxExtractLabel->setToolTip(QStringLiteral("限制单文件解压字节数上限 (--max-extract-bytes)"));

    maxDecodeMemCombo_ = makeComboBox(detailsContainer_);
    maxDecodeMemCombo_->setAccessibleName(QStringLiteral("单帧解压内存上限"));
    auto *maxDecodeLabel =
        makeFieldLabel(QStringLiteral("单帧解压内存上限"), detailsContainer_, maxDecodeMemCombo_);
    maxDecodeLabel->setWordWrap(true);
    maxDecodeLabel->setMinimumWidth(0);
    maxDecodeLabel->setToolTip(QStringLiteral("限制单帧解压内存上限 (--max-decode-memory)"));

    maxPackMemCombo_ = makeComboBox(detailsContainer_);
    maxPackMemCombo_->setAccessibleName(QStringLiteral("单线程打包内存上限"));
    auto *maxPackLabel =
        makeFieldLabel(QStringLiteral("单线程打包内存上限"), detailsContainer_, maxPackMemCombo_);
    maxPackLabel->setWordWrap(true);
    maxPackLabel->setMinimumWidth(0);
    maxPackLabel->setToolTip(QStringLiteral("限制单线程打包内存上限 (--max-pack-memory)"));

    grid->addWidget(maxExtractLabel, 0, 0);
    grid->addWidget(maxDecodeLabel, 0, 1);
    grid->addWidget(maxExtractCombo_, 1, 0);
    grid->addWidget(maxDecodeMemCombo_, 1, 1);
    grid->addWidget(maxPackLabel, 2, 0, 1, 2);
    grid->addWidget(maxPackMemCombo_, 3, 0, 1, 2);
    detailsLayout->addLayout(grid);

    exactTimesCheck_ =
        makeCheckBox(QStringLiteral("保留纳秒修改时间 (--exact-times)"), detailsContainer_);
    exactTimesCheck_->setToolTip(
        QStringLiteral("默认按 100 ns（NTFS 精度）截断以保持跨平台一致；勾选后保留 1 ns 精度"));
    detailsLayout->addWidget(exactTimesCheck_);

    auto *reservedNote = new QLabel(
        QStringLiteral("提示：8 项精细参数双向编辑（算法 / 级别 / 编码器 / 字典 / 帧 / 分组 / "
                       "去重）已预留接口，待核心库公开 Recipe API "
                       "后自动启用；当前可直接输入任意合法 0xSeed 或配方文本。"),
        detailsContainer_);
    reservedNote->setProperty("role", QStringLiteral("muted"));
    reservedNote->setWordWrap(true);
    reservedNote->setMinimumWidth(0);
    detailsLayout->addWidget(reservedNote);

    detailsContainer_->setVisible(detailsExpanded_);
    root->addWidget(detailsContainer_);

    // Wire signals
    connect(tierCombo_, &QComboBox::activated, this, [this](int) {
        if (updatingUi_) {
            return;
        }
        // Picking a preset tier clears any custom seed/recipe override so the tier takes effect.
        if (!seedEdit_->text().trimmed().isEmpty()) {
            updatingUi_ = true;
            seedEdit_->clear();
            updatingUi_ = false;
        }
        onUserEdited();
    });

    connect(seedEdit_, &QLineEdit::textChanged, this, [this](const QString &) {
        if (!updatingUi_) {
            onUserEdited();
        }
    });

    connect(clearSeedButton_, &QPushButton::clicked, this, [this]() {
        if (!seedEdit_->text().isEmpty()) {
            seedEdit_->clear();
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
    int tierIdx = tierCombo_->findData(config.tierName.trimmed(), Qt::UserRole);
    if (tierIdx < 0) {
        tierIdx = tierCombo_->findData(fromArchivePath(seedarc::experimental::default_tier),
                                       Qt::UserRole);
    }
    if (tierIdx >= 0) {
        tierCombo_->setCurrentIndex(tierIdx);
    }

    seedEdit_->setText(config.customRecipeOrSeed);
    fastDecodeCheck_->setChecked(config.fastDecode);
    selectByteLimitCombo(maxExtractCombo_, config.maxExtractBytes);
    selectByteLimitCombo(maxDecodeMemCombo_, config.maxDecodeMemory);
    selectByteLimitCombo(maxPackMemCombo_, config.maxPackMemory);
    exactTimesCheck_->setChecked(config.exactTimes);
}

CompressionConfig CompressionStrategyWidget::config() const {
    CompressionConfig cfg;
    const QString tierKey = tierCombo_->currentData(Qt::UserRole).toString();
    cfg.tierName =
        tierKey.isEmpty() ? fromArchivePath(seedarc::experimental::default_tier) : tierKey;
    cfg.customRecipeOrSeed = seedEdit_->text().trimmed();
    cfg.exactTimes = exactTimesCheck_->isChecked();
    cfg.fastDecode = fastDecodeCheck_->isChecked();
    cfg.maxExtractBytes = readByteLimitCombo(maxExtractCombo_);
    cfg.maxDecodeMemory = readByteLimitCombo(maxDecodeMemCombo_);
    cfg.maxPackMemory = readByteLimitCombo(maxPackMemCombo_);
    return cfg;
}

bool CompressionStrategyWidget::isValid() const { return lastResolution_.valid; }

CompressionResolution CompressionStrategyWidget::lastResolution() const { return lastResolution_; }

void CompressionStrategyWidget::setControlsEnabled(bool enabled) {
    controlsEnabled_ = enabled;
    tierCombo_->setEnabled(enabled);
    seedEdit_->setEnabled(enabled);
    clearSeedButton_->setEnabled(enabled && !seedEdit_->text().isEmpty());
    exactTimesCheck_->setEnabled(enabled);
    if (foldButton_ != nullptr) {
        foldButton_->setEnabled(true);
    }
    updateConstraintEnablement();
}

void CompressionStrategyWidget::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    updateDetailsToggleVisual();
}

void CompressionStrategyWidget::updateConstraintEnablement() {
    const bool hasCustom = !seedEdit_->text().trimmed().isEmpty();
    const bool constraintsInteractive = controlsEnabled_ && !hasCustom;
    fastDecodeCheck_->setEnabled(constraintsInteractive);
    maxExtractCombo_->setEnabled(constraintsInteractive);
    maxDecodeMemCombo_->setEnabled(constraintsInteractive);
    maxPackMemCombo_->setEnabled(constraintsInteractive);

    const QString disabledTip =
        hasCustom ? QStringLiteral("已输入自定义 Seed / 配方，档位约束当前不生效") : QString();
    maxExtractCombo_->setToolTip(disabledTip);
    maxDecodeMemCombo_->setToolTip(disabledTip);
    maxPackMemCombo_->setToolTip(disabledTip);

    clearSeedButton_->setVisible(!seedEdit_->text().isEmpty());
    clearSeedButton_->setEnabled(controlsEnabled_ && !seedEdit_->text().isEmpty());
}

void CompressionStrategyWidget::updateResolutionDisplay() {
    const CompressionConfig cfg = config();
    lastResolution_ = resolveCompressionConfig(cfg);
    updateConstraintEnablement();

    const bool hasCustom = !cfg.customRecipeOrSeed.isEmpty();
    if (hasCustom) {
        setBadge(presetBadge_, QStringLiteral("自定义策略"), "accent");
    } else if (cfg.hasConstraints()) {
        setBadge(presetBadge_, QStringLiteral("带约束预设"), "accent");
    } else {
        setBadge(presetBadge_, QStringLiteral("匹配预设"), "neutral");
    }

    if (!lastResolution_.valid) {
        recipeLineLabel_->setText(QStringLiteral("—"));
        seedEdit_->setProperty("invalid", hasCustom);
        repolish(seedEdit_);

        statusHintLabel_->setProperty("role", QStringLiteral("errorHint"));
        repolish(statusHintLabel_);
        statusHintLabel_->setText(
            lastResolution_.errorMessage.isEmpty()
                ? QStringLiteral("当前压缩配置无效，请检查自定义 Seed / 配方或约束条件。")
                : lastResolution_.errorMessage);
        return;
    }

    seedEdit_->setProperty("invalid", false);
    repolish(seedEdit_);

    recipeLineLabel_->setText(lastResolution_.effectiveRecipe);

    QString hint;
    if (lastResolution_.packMemoryBytes.has_value() &&
        lastResolution_.decodeMemoryBytes.has_value()) {
        hint = QStringLiteral("预估压缩内存 %1 · 解压内存 %2")
                   .arg(formatBytes(*lastResolution_.packMemoryBytes),
                        formatBytes(*lastResolution_.decodeMemoryBytes));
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
}

void CompressionStrategyWidget::updateDetailsToggleVisual() {
    if (!collapsible_ || foldButton_ == nullptr || foldSummaryLabel_ == nullptr) {
        return;
    }

    foldButton_->setIcon(makeIcon(detailsExpanded_ ? IconKind::ChevronDown : IconKind::ChevronRight,
                                  tokens_.textSecondary, 12));

    const CompressionConfig cfg = config();
    int activeExtras = 0;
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
    if (cfg.exactTimes) {
        ++activeExtras;
    }

    if (detailsExpanded_) {
        foldSummaryLabel_->setText(QStringLiteral("收起"));
    } else if (activeExtras > 0) {
        foldSummaryLabel_->setText(QStringLiteral("已启 %1 项").arg(activeExtras));
    } else {
        foldSummaryLabel_->setText(QStringLiteral("展开"));
    }
}

void CompressionStrategyWidget::onUserEdited() {
    updateResolutionDisplay();
    updateDetailsToggleVisual();
    emit configChanged(config());
}

} // namespace seedarc::gui
