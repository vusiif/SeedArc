// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The strip near the bottom of the new window: progress and cancel while something runs, then for
// a few seconds what came of it. It lies over the content and moves nothing.

#include <QFrame>
#include <QString>

#include <cstdint>
#include <functional>

class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;
class QVariantAnimation;

namespace seedarc::gui {

class ProgressDetails;
struct OperationProgress;

class TaskBanner final : public QFrame {
    Q_OBJECT

  public:
    explicit TaskBanner(QWidget *parent);

    // Shows after a moment, so that a quick operation does not flash.
    void startTask(const QString &text);
    // `total` 0: not known, the bar only moves.
    void setProgress(const QString &phase, std::uint64_t done, std::uint64_t total);
    // For the details; the button for them is there from the first of these in a task.
    void setDetails(const OperationProgress &progress);
    void setDetailsShown(bool shown);
    // The task is over; a result shown in the meantime stays.
    void endTask();
    // `action`, when named, is offered as a button; the banner closes when it is clicked.
    void showResult(const QString &text, const QString &actionName = {},
                    std::function<void()> action = {});
    void dismiss();

    // Bottom centre of the parent; call when the parent's size changes.
    void place();

    [[nodiscard]] QString text() const;

  signals:
    void cancelRequested();
    void detailsToggled(bool shown); // by the user

  private:
    void appear(); // rises from the bottom edge
    void vanish(); // fades

    enum class State : std::uint8_t { idle, running, result };

    QLabel *text_ = nullptr;
    QLabel *percent_ = nullptr;
    QPushButton *button_ = nullptr;
    QPushButton *closeButton_ = nullptr;
    QPushButton *detailsButton_ = nullptr;
    ProgressDetails *details_ = nullptr;
    bool detailsShown_ = false;
    QProgressBar *bar_ = nullptr;
    QTimer *showTimer_ = nullptr;
    QTimer *hideTimer_ = nullptr;
    QVariantAnimation *rise_ = nullptr; // the share of the way still to go
    std::function<void()> action_;
    State state_ = State::idle;
};

} // namespace seedarc::gui
