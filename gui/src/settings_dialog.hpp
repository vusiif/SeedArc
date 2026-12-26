// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The settings of the new window (GUI-006): what most people change on top, the rest below
// 更多选项. Every change counts at once; text counts when the field is left. What cannot be used is
// explained below its field and not taken.

#include "settings_store.hpp"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace seedarc::gui {

class LevelField;
class LimitFields;

class SettingsDialog final : public QDialog {
    Q_OBJECT

  public:
    explicit SettingsDialog(const AppSettings &settings, QWidget *parent = nullptr);

    [[nodiscard]] const AppSettings &settings() const { return settings_; }
    void setSettings(const AppSettings &settings);
    void applyColors();
    // Whether there is a habit to forget.
    void setHabitKnown(bool known);

    // 完成 stays open, at the field, while one holds something unusable.
    void accept() override;
    void done(int result) override;

  signals:
    void settingsChanged(const seedarc::gui::AppSettings &settings);
    void resetRequested(); // confirmed
    void forgetHabitRequested();

  private:
    QWidget *createCommon(QWidget *parent);
    QWidget *createMore(QWidget *parent);
    void connectFields();
    void showMore(bool shown);
    void askReset();
    void take();        // reads the fields, reports what changed
    void updateHints(); // while typing: explains, takes nothing

    AppSettings settings_;
    bool filling_ = false;

    QScrollArea *scroll_ = nullptr;
    QComboBox *look_ = nullptr;
    QCheckBox *utc_ = nullptr;
    LevelField *level_ = nullptr;
    QCheckBox *byHabit_ = nullptr;
    QLabel *habitHint_ = nullptr;
    QPushButton *forgetHabit_ = nullptr;
    bool habitKnown_ = false;
    QComboBox *shellFormat_ = nullptr;
    QComboBox *memory_ = nullptr;
    QCheckBox *recheck_ = nullptr;

    QPushButton *moreButton_ = nullptr;
    QWidget *more_ = nullptr;
    QLineEdit *seed_ = nullptr;
    QLabel *seedHint_ = nullptr;
    QLineEdit *shellSeed_ = nullptr;
    QLabel *shellSeedHint_ = nullptr;
    LimitFields *limits_ = nullptr;
    QComboBox *packJobs_ = nullptr;
    QComboBox *extractJobs_ = nullptr;
    QLineEdit *maxFiles_ = nullptr;
    QLabel *maxFilesHint_ = nullptr;
    QLineEdit *maxOutput_ = nullptr;
    QLabel *maxOutputHint_ = nullptr;
};

} // namespace seedarc::gui
