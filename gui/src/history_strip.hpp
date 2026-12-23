// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// One cell for each time files were added to a .sarc, to look at it as it was after that time.
// The format records no dates of these, and a removed file is gone from all of them.

#include "step_cells.hpp"

#include <QFrame>
#include <QString>

#include <vector>

class QLabel;
class QPushButton;

namespace seedarc::gui {

class HistoryStrip final : public QFrame {
    Q_OBJECT

  public:
    explicit HistoryStrip(QWidget *parent = nullptr);

    void setSteps(std::vector<HistoryStep> steps); // and stands at the last one
    void setUtcTimes(bool utc);
    void applyColors();
    void showStep(int step);
    [[nodiscard]] int step() const;
    [[nodiscard]] int lastStep() const;

  signals:
    void stepChosen(int step); // by the user

  private:
    void showHint();

    StepCells *cells_ = nullptr;
    QLabel *hint_ = nullptr;
    QPushButton *latest_ = nullptr;
};

} // namespace seedarc::gui
