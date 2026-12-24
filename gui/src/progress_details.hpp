// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What the button 详细信息 opens under a progress bar: how many files and bytes, how fast, about
// how long still, and the files in hand. Several files are compressed at once, so there is a line
// for each; only a large one has a bar of its own, a small one is over before a bar would tell
// anything.

#include "operation_runner.hpp"

#include <QElapsedTimer>
#include <QList>
#include <QString>
#include <QWidget>

#include <optional>

class QLabel;
class QProgressBar;
class QTimer;

namespace seedarc::gui {

// Bytes per second over the last seconds, for one phase.
class RateMeter {
  public:
    void reset();
    void add(qint64 atMs, quint64 done);
    // Nothing until there is enough to go by.
    [[nodiscard]] std::optional<double> rate() const;

  private:
    struct Sample {
        qint64 atMs = 0;
        quint64 done = 0;
    };
    QList<Sample> samples_;
};

// 大约还剩 ..., in steps a guess deserves.
[[nodiscard]] QString remainingText(double seconds);

class ProgressDetails final : public QWidget {
    Q_OBJECT

  public:
    explicit ProgressDetails(QWidget *parent = nullptr);

    // An operation begins: nothing known yet.
    void reset();
    // Shown a few times a second at most, whatever comes in.
    void setProgress(const OperationProgress &progress);

  signals:
    void heightChanged(); // the number of lines grew

  protected:
    void resizeEvent(QResizeEvent *event) override;

  private:
    struct Row {
        QWidget *box = nullptr;
        QLabel *name = nullptr;
        QLabel *share = nullptr;
        QProgressBar *bar = nullptr;
    };
    void apply();
    void applyRow(const Row &row, const WorkingFile &file);

    OperationProgress latest_;
    RateMeter rate_;
    QElapsedTimer clock_;
    QTimer *timer_ = nullptr;
    QLabel *files_ = nullptr;
    QLabel *bytes_ = nullptr;
    QLabel *speed_ = nullptr;
    QLabel *remaining_ = nullptr;
    QLabel *more_ = nullptr;
    QList<Row> rows_;
    qsizetype shownRows_ = 0; // never fewer than before in one operation: the window would jump
};

} // namespace seedarc::gui
