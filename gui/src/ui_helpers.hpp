// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include <cstdint>
#include <optional>

class QComboBox;
class QHBoxLayout;
class QLabel;
class QWidget;

namespace seedarc::gui {

void repolish(QWidget *widget);

[[nodiscard]] QLabel *makeFieldLabel(const QString &text, QWidget *parent,
                                     QWidget *buddy = nullptr);
[[nodiscard]] QLabel *makeKvValue(QWidget *parent, bool mono = false);
[[nodiscard]] QHBoxLayout *makeKvRow(const QString &keyText, QLabel *valueLabel, QWidget *parent);
[[nodiscard]] QLabel *makeRecipeLineLabel(QWidget *parent);

[[nodiscard]] QString formatRatioPercent(std::uint64_t compressedBytes, std::uint64_t originalBytes,
                                         int decimals = 1);

void populateJobCombo(QComboBox *combo, const QString &autoLabel);
void selectJobCombo(QComboBox *combo, std::optional<unsigned> jobs);

void populateMemBudgetCombo(QComboBox *combo);
void selectMemBudgetCombo(QComboBox *combo, std::optional<std::uint64_t> bytes);

[[nodiscard]] bool fsPathExists(const QString &path);
[[nodiscard]] bool fsPathIsDirectory(const QString &path);

} // namespace seedarc::gui
