// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// One cell for each time files were added to a .sarc: to stand at one of them, or to tick some.

#include "seedarc/solid_archive.hpp"

#include <QListWidget>

#include <cstdint>
#include <span>
#include <vector>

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

class StepCells final : public QListWidget {
    Q_OBJECT

  public:
    enum class Kind : std::uint8_t {
        upToOne, // one row; everything up to the current cell is tinted
        ticked,  // as many rows as it takes; each cell has a check box
    };
    StepCells(Kind kind, QWidget *parent);

    void setSteps(std::vector<HistoryStep> steps); // none ticked, none current
    void setUtcTimes(bool utc);
    [[nodiscard]] int lastStep() const { return static_cast<int>(steps_.size()) - 1; }
    [[nodiscard]] QList<std::uint32_t> ticked() const;

  private:
    void showTimes();

    std::vector<HistoryStep> steps_;
    bool utc_ = false;
};

} // namespace seedarc::gui
