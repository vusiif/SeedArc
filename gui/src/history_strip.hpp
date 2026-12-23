// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// One cell for each time files were added to a .sarc, to look at it as it was after that time.
// The format records no dates of these, and a removed file is gone from all of them.

#include "seedarc/solid_archive.hpp"

#include <QFrame>
#include <QString>

#include <cstdint>
#include <span>
#include <vector>

class QLabel;
class QListWidget;
class QPushButton;

namespace seedarc::gui {

// What one generation added, as far as it is still there.
struct HistoryStep {
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::int64_t latest = 0; // ListedFile::modified; counts only with files
};
// One for each generation up to the last that has a file; at least one.
[[nodiscard]] std::vector<HistoryStep>
historySteps(std::span<const seedarc::experimental::ListedFile> files);

class HistoryStrip final : public QFrame {
    Q_OBJECT

  public:
    explicit HistoryStrip(QWidget *parent = nullptr);

    void setSteps(std::vector<HistoryStep> steps); // and stands at the last one
    void setUtcTimes(bool utc);
    void applyColors();
    void showStep(int step);
    [[nodiscard]] int step() const;
    [[nodiscard]] int lastStep() const { return static_cast<int>(steps_.size()) - 1; }

  signals:
    void stepChosen(int step); // by the user

  private:
    void showTimes();
    void showHint();

    std::vector<HistoryStep> steps_;
    bool utc_ = false;
    QListWidget *cells_ = nullptr;
    QLabel *hint_ = nullptr;
    QPushButton *latest_ = nullptr;
};

} // namespace seedarc::gui
