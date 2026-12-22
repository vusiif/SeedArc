// SPDX-License-Identifier: GPL-3.0-or-later
#include "form_fields.hpp"

#include "path_utils.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

#include <initializer_list>

namespace seedarc::gui {

namespace {

constexpr std::uint64_t kMiB = 1ULL << 20;
constexpr std::uint64_t kGiB = 1ULL << 30;

QComboBox *makeLimitCombo(std::initializer_list<std::uint64_t> presets, QWidget *parent) {
    QComboBox *combo = makeComboBox(parent);
    combo->addItem(QStringLiteral("不限"));
    for (const std::uint64_t bytes : presets) {
        combo->addItem(formatCompactByteLimit(bytes), QVariant::fromValue<quint64>(bytes));
    }
    return combo;
}

void selectLimit(QComboBox *combo, std::optional<std::uint64_t> bytes) {
    if (!bytes) {
        combo->setCurrentIndex(0);
        return;
    }
    const QVariant wanted = QVariant::fromValue<quint64>(*bytes);
    if (combo->findData(wanted) < 0) {
        combo->addItem(formatCompactByteLimit(*bytes), wanted);
    }
    combo->setCurrentIndex(combo->findData(wanted));
}

} // namespace

void addSection(QVBoxLayout *column, const QString &title, QWidget *parent) {
    auto *label = new QLabel(title, parent);
    label->setProperty("role", QStringLiteral("cardTitle"));
    if (column->count() > 0) {
        column->addSpacing(metrics::kSpace3);
    }
    column->addWidget(label);
}

void addRow(QVBoxLayout *column, const QString &name, QWidget *field, QWidget *parent) {
    auto *row = new QHBoxLayout();
    row->setSpacing(metrics::kSpace4);
    auto *label = new QLabel(name, parent);
    label->setBuddy(field);
    field->setAccessibleName(name);
    field->setFixedWidth(field->fontMetrics().averageCharWidth() * 34);
    row->addWidget(label, 1);
    row->addWidget(field);
    column->addLayout(row);
}

QLabel *addHint(QVBoxLayout *column, QWidget *parent) {
    auto *label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->hide();
    column->addWidget(label);
    return label;
}

void setHint(QLabel *label, const QString &text, bool problem) {
    label->setProperty("role", problem ? QStringLiteral("errorHint") : QStringLiteral("muted"));
    repolish(label);
    label->setText(text);
    label->setVisible(!text.isEmpty());
}

void markInvalid(QWidget *field, bool invalid) {
    field->setProperty("invalid", invalid);
    repolish(field);
}

bool isInvalid(const QWidget *field) { return field->property("invalid").toBool(); }

std::optional<std::uint64_t> numberOf(const QComboBox *combo) {
    if (combo->currentIndex() <= 0) {
        return std::nullopt;
    }
    return combo->currentData().toULongLong();
}

CompressionResolution resolveSeed(const QString &text) {
    return resolveCompressionConfig({.tierName = {}, .customRecipeOrSeed = text});
}

QString seedMeaning(const CompressionResolution &resolved) {
    return resolved.canonicalSeed
               ? QStringLiteral("规范 Seed %1 · %2")
                     .arg(formatSeedHex(*resolved.canonicalSeed), resolved.effectiveRecipe)
               : resolved.effectiveRecipe;
}

LimitFields::LimitFields(QWidget *parent) : QWidget(parent) {
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace3);
    fastDecode_ = makeCheckBox(QStringLiteral("解压更快，压缩包会大一些"), this);
    column->addWidget(fastDecode_);
    maxExtract_ = makeLimitCombo({16 * kMiB, 32 * kMiB, 64 * kMiB, 128 * kMiB, 256 * kMiB}, this);
    addRow(column, QStringLiteral("取一个文件最多要解多少数据"), maxExtract_, this);
    maxDecodeMemory_ = makeLimitCombo({64 * kMiB, 128 * kMiB, 256 * kMiB, 512 * kMiB, kGiB}, this);
    addRow(column, QStringLiteral("解压时每块最多用多少内存"), maxDecodeMemory_, this);
    maxPackMemory_ = makeLimitCombo({512 * kMiB, kGiB, 2 * kGiB, 4 * kGiB, 8 * kGiB}, this);
    addRow(column, QStringLiteral("压缩时每个线程最多用多少内存"), maxPackMemory_, this);
    hint_ = addHint(column, this);
    exactTimes_ = makeCheckBox(QStringLiteral("修改时间保留到 1 纳秒（平时是 100 纳秒）"), this);
    column->addWidget(exactTimes_);
    setFocusProxy(maxExtract_);

    for (QComboBox *combo : {maxExtract_, maxDecodeMemory_, maxPackMemory_}) {
        connect(combo, &QComboBox::currentIndexChanged, this, &LimitFields::changed);
    }
    for (QCheckBox *check : {fastDecode_, exactTimes_}) {
        connect(check, &QCheckBox::toggled, this, &LimitFields::changed);
    }
}

void LimitFields::setConfig(const CompressionConfig &config) {
    fastDecode_->setChecked(config.fastDecode);
    selectLimit(maxExtract_, config.maxExtractBytes);
    selectLimit(maxDecodeMemory_, config.maxDecodeMemory);
    selectLimit(maxPackMemory_, config.maxPackMemory);
    exactTimes_->setChecked(config.exactTimes);
}

void LimitFields::setLimitsEnabled(bool enabled) {
    for (QWidget *field : std::initializer_list<QWidget *>{fastDecode_, maxExtract_,
                                                           maxDecodeMemory_, maxPackMemory_}) {
        field->setEnabled(enabled);
    }
}

void LimitFields::check(const QString &tier, const QString &lead) {
    QString problem;
    if (!tier.isEmpty()) {
        CompressionConfig wanted;
        wanted.tierName = tier;
        readLimits(wanted);
        if (const auto result = resolveCompressionConfig(wanted); !result.valid) {
            problem = lead + result.errorMessage;
        }
    }
    setHint(hint_, problem, true);
}

bool LimitFields::areValid() const { return hint_->text().isEmpty(); }

void LimitFields::readLimits(CompressionConfig &config) const {
    config.fastDecode = fastDecode_->isChecked();
    config.maxExtractBytes = numberOf(maxExtract_);
    config.maxDecodeMemory = numberOf(maxDecodeMemory_);
    config.maxPackMemory = numberOf(maxPackMemory_);
}

bool LimitFields::exactTimes() const { return exactTimes_->isChecked(); }

} // namespace seedarc::gui
