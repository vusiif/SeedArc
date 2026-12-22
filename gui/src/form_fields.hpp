// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What the settings and the compress dialog have in common: rows, hints below a field, and the
// limits a tier can be given.

#include "settings_store.hpp"

#include <QString>
#include <QWidget>

#include <cstdint>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QVBoxLayout;

namespace seedarc::gui {

void addSection(QVBoxLayout *column, const QString &title, QWidget *parent);
// The name on the left, the field on the right; all fields added this way have one width.
void addRow(QVBoxLayout *column, const QString &name, QWidget *field, QWidget *parent);
// A line of text below a field, hidden while it is empty.
[[nodiscard]] QLabel *addHint(QVBoxLayout *column, QWidget *parent);
void setHint(QLabel *label, const QString &text, bool problem = false);
void markInvalid(QWidget *field, bool invalid);
[[nodiscard]] bool isInvalid(const QWidget *field);

// The number of a combo whose first entry stands for "not set".
[[nodiscard]] std::optional<std::uint64_t> numberOf(const QComboBox *combo);

[[nodiscard]] CompressionResolution resolveSeed(const QString &text);
[[nodiscard]] QString seedMeaning(const CompressionResolution &resolved);

// What a tier can be bound to, and the 1 ns times.
class LimitFields final : public QWidget {
    Q_OBJECT

  public:
    explicit LimitFields(QWidget *parent);

    void setConfig(const CompressionConfig &config);
    // A Seed says all of it but the times.
    void setLimitsEnabled(bool enabled);
    // Explains, after `lead`, limits that do not go together with `tier`; an empty tier: a Seed is
    // used, nothing to check.
    void check(const QString &tier, const QString &lead);
    [[nodiscard]] bool areValid() const;

    void readLimits(CompressionConfig &config) const;
    [[nodiscard]] bool exactTimes() const;

  signals:
    void changed();

  private:
    QCheckBox *fastDecode_ = nullptr;
    QComboBox *maxExtract_ = nullptr;
    QComboBox *maxDecodeMemory_ = nullptr;
    QComboBox *maxPackMemory_ = nullptr;
    QLabel *hint_ = nullptr;
    QCheckBox *exactTimes_ = nullptr;
};

} // namespace seedarc::gui
