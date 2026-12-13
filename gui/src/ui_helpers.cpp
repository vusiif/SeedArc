// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_helpers.hpp"

#include "path_utils.hpp"
#include "theme.hpp"

#include <QComboBox>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QStyle>
#include <QVariant>
#include <QWidget>

#include <algorithm>
#include <array>
#include <filesystem>
#include <system_error>

namespace seedarc::gui {

namespace {

constexpr std::uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
constexpr std::array<unsigned, 5> kJobPresets{1U, 2U, 4U, 8U, 16U};
constexpr std::array<std::uint64_t, 5> kMemBudgetPresets{
    1ULL * kGiB, 2ULL * kGiB, 4ULL * kGiB, 8ULL * kGiB, 16ULL * kGiB,
};

} // namespace

void repolish(QWidget *widget) {
    if (widget == nullptr || widget->style() == nullptr) {
        return;
    }
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

QLabel *makeFieldLabel(const QString &text, QWidget *parent, QWidget *buddy) {
    auto *label = new QLabel(text, parent);
    label->setProperty("role", QStringLiteral("secondary"));
    QFont f = label->font();
    f.setPointSizeF(std::max(8.5, f.pointSizeF() - 0.5));
    f.setWeight(QFont::DemiBold);
    label->setFont(f);
    if (buddy != nullptr) {
        label->setBuddy(buddy);
    }
    return label;
}

QLabel *makeKvValue(QWidget *parent, bool mono) {
    auto *label = new QLabel(QStringLiteral("—"), parent);
    label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    label->setWordWrap(true);
    label->setMinimumWidth(0);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    if (mono) {
        label->setFont(monoFont());
    }
    return label;
}

QHBoxLayout *makeKvRow(const QString &keyText, QLabel *valueLabel, QWidget *parent) {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    auto *k = new QLabel(keyText, parent);
    k->setProperty("role", QStringLiteral("muted"));
    row->addWidget(k, 0, Qt::AlignTop);
    row->addWidget(valueLabel, 1);
    return row;
}

QLabel *makeRecipeLineLabel(QWidget *parent) {
    auto *label = new QLabel(QStringLiteral("—"), parent);
    label->setProperty("role", QStringLiteral("recipeLine"));
    label->setFont(monoFont(8.5));
    label->setWordWrap(true);
    label->setMinimumWidth(0);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    return label;
}

QString formatRatioPercent(std::uint64_t compressedBytes, std::uint64_t originalBytes,
                           int decimals) {
    if (originalBytes == 0) {
        return QStringLiteral("—");
    }
    const double pct =
        (static_cast<double>(compressedBytes) / static_cast<double>(originalBytes)) * 100.0;
    return QStringLiteral("%1%").arg(QString::number(pct, 'f', decimals));
}

void populateJobCombo(QComboBox *combo, const QString &autoLabel) {
    combo->clear();
    combo->addItem(autoLabel, QVariant());
    for (const unsigned jobs : kJobPresets) {
        combo->addItem(QStringLiteral("%1 线程").arg(jobs), QVariant::fromValue(jobs));
    }
}

void selectJobCombo(QComboBox *combo, std::optional<unsigned> jobs) {
    if (!jobs.has_value()) {
        combo->setCurrentIndex(0);
        return;
    }
    for (int i = 1; i < combo->count(); ++i) {
        if (combo->itemData(i, Qt::UserRole).toUInt() == *jobs) {
            combo->setCurrentIndex(i);
            return;
        }
    }
    combo->addItem(QStringLiteral("%1 线程").arg(*jobs), QVariant::fromValue(*jobs));
    combo->setCurrentIndex(combo->count() - 1);
}

void populateMemBudgetCombo(QComboBox *combo) {
    combo->clear();
    combo->addItem(QStringLiteral("按档位默认"), QVariant());
    for (const std::uint64_t bytes : kMemBudgetPresets) {
        combo->addItem(formatCompactByteLimit(bytes),
                       QVariant::fromValue(static_cast<quint64>(bytes)));
    }
}

void selectMemBudgetCombo(QComboBox *combo, std::optional<std::uint64_t> bytes) {
    if (!bytes.has_value()) {
        combo->setCurrentIndex(0);
        return;
    }
    const quint64 target = static_cast<quint64>(*bytes);
    for (int i = 1; i < combo->count(); ++i) {
        if (combo->itemData(i, Qt::UserRole).toULongLong() == target) {
            combo->setCurrentIndex(i);
            return;
        }
    }
    combo->addItem(formatCompactByteLimit(*bytes), QVariant::fromValue(target));
    combo->setCurrentIndex(combo->count() - 1);
}

bool fsPathExists(const QString &path) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(toFsPath(path), ec);
    return !ec && std::filesystem::exists(status);
}

bool fsPathIsDirectory(const QString &path) {
    std::error_code ec;
    const bool isDir = std::filesystem::is_directory(toFsPath(path), ec);
    return !ec && isDir;
}

} // namespace seedarc::gui
