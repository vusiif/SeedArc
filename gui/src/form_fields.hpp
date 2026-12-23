// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What the settings, the compress dialog and the tool windows have in common: rows, hints below a
// field, the level, the limits a tier can be given, and where a new archive goes.

#include "settings_store.hpp"
#include "shell_request.hpp"

#include <QString>
#include <QWidget>

#include <cstdint>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSlider;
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

// Gives `window`, which is `scroll` around `content` above `footer`, the height they need, as far
// as sensible; the rest scrolls.
void fitFormHeight(QWidget *window, QScrollArea *scroll, QWidget *content, QWidget *footer,
                   bool mayShrink);

// Why something cannot be started yet.
struct FormProblem {
    QString text;
    bool wrong = false; // else something is still missing
};

// The number of a combo whose first entry stands for "not set".
[[nodiscard]] std::optional<std::uint64_t> numberOf(const QComboBox *combo);

[[nodiscard]] CompressionResolution resolveSeed(const QString &text);
[[nodiscard]] QString invalidNameText();
[[nodiscard]] QString seedMeaning(const CompressionResolution &resolved);

// 压缩程度: the five tiers, the fastest on the left.
class LevelSlider final : public QWidget {
    Q_OBJECT

  public:
    explicit LevelSlider(QWidget *parent);

    void setTierName(const QString &name); // an unknown one: the default
    [[nodiscard]] QString tierName() const;
    // Not adjustable: `caption` tells what counts instead of the slider.
    void setAdjustable(bool adjustable, const QString &caption = {});

  signals:
    void changed();

  private:
    void showName();

    QLabel *name_ = nullptr;
    QSlider *slider_ = nullptr;
    QString caption_;
};

// The name and the folder of a new .sarc.
class OutputFields final : public QWidget {
    Q_OBJECT

  public:
    explicit OutputFields(QWidget *parent);

    // Only what the user has not typed over.
    void suggest(const OutputPlace &place);
    // Marks what is wrong with the fields, and tells it.
    [[nodiscard]] FormProblem check();
    // Free, with native separators; empty when there is none.
    [[nodiscard]] QString path() const;
    // When the name is taken: which one it will be instead.
    [[nodiscard]] QString note() const;

  signals:
    void changed();

  private:
    void chooseFolder();

    QLineEdit *name_ = nullptr;
    QLineEdit *folder_ = nullptr;
    bool folderChosen_ = false;
};

// What a tier can be bound to, and the 1 ns times.
class LimitFields final : public QWidget {
    Q_OBJECT

  public:
    // `times`: whether to offer those; recompressing keeps the ones the archive has.
    explicit LimitFields(QWidget *parent, bool times = true);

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
