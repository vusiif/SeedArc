// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Some of the additions to a .sarc into a new one (ADR-0020: split).

#include "tool_window.hpp"

#include <QString>

class QLabel;

namespace seedarc::gui {

class StepCells;

class SplitWindow final : public ToolWindow {
    Q_OBJECT

  public:
    SplitWindow(const AppSettings &settings, const SettingsStore &store, QWidget *parent = nullptr);

    void takeArchive(const QString &path) override;
    void applyColors() override;

  protected:
    [[nodiscard]] QString missing() const override;
    [[nodiscard]] bool mustRead() const override { return load_ == Load::wanted; }
    void read(const QString &output) override;
    void write(const QString &output) override;
    void showIssues(const seedarc::experimental::GenerationsCheck *check) override;
    void readFailed(const QString &why) override;
    void setInputsEnabled(bool enabled) override;

  private:
    enum class Load : std::uint8_t { wanted, done, failed };

    QString archive_;
    Load load_ = Load::wanted;
    QLabel *title_ = nullptr;
    QLabel *lead_ = nullptr;
    StepCells *cells_ = nullptr;
    QLabel *issues_ = nullptr;
};

} // namespace seedarc::gui
