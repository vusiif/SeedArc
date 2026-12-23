// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What the windows for merging and for splitting .sarc files share (GUI-006): the name and place of
// the new archive, a check that runs by itself after every change, progress, and the question
// before closing. The archives they read are never changed.

#include "form_fields.hpp"
#include "operation_runner.hpp"
#include "settings_store.hpp"

#include <QPointer>
#include <QString>
#include <QWidget>

#include <cstdint>

class QCloseEvent;
class QLabel;
class QMessageBox;
class QPushButton;
class QResizeEvent;
class QTimer;
class QVBoxLayout;

namespace seedarc::gui {

class TaskBanner;

class ToolWindow : public QWidget {
    Q_OBJECT

  public:
    // The archive to work on, or one more of them. Nothing while something runs.
    virtual void takeArchive(const QString &path) = 0;
    virtual void applyColors() {}
    [[nodiscard]] bool isBusy() const { return runner_->isRunning(); }

  signals:
    void openRequested(const QString &archivePath);
    void archiveWritten(); // and recorded among the recent ones

  protected:
    // `name`: "合并"; `doing`: "正在合并成 ".
    ToolWindow(const QString &title, const QString &name, const QString &doing,
               const AppSettings &settings, const SettingsStore &store, QWidget *parent);

    [[nodiscard]] QVBoxLayout *column() { return column_; } // above the name
    [[nodiscard]] OutputFields *output() { return output_; }
    [[nodiscard]] OperationRunner *checker() { return checker_; } // what only reads
    [[nodiscard]] TaskBanner *banner() { return banner_; }
    [[nodiscard]] const AppSettings &settings() const { return settings_; }

    // To call after any change: reads again, soon.
    void restart();
    // First in each handler of the checker: false when what it read counts no more.
    [[nodiscard]] bool isCurrent();
    void setChecked(const seedarc::experimental::GenerationsCheck &check);

    // What the user still has to choose; empty: nothing.
    [[nodiscard]] virtual QString missing() const = 0;
    // Whether read() has something to do even while something is missing.
    [[nodiscard]] virtual bool mustRead() const { return false; }
    virtual void read(const QString &output) = 0;  // starts the checker
    virtual void write(const QString &output) = 0; // starts `runner`
    // The problems a check found, or a null pointer: none, or not known yet.
    virtual void showIssues(const seedarc::experimental::GenerationsCheck *check) = 0;
    virtual void readFailed(const QString &why) = 0;
    virtual void setInputsEnabled(bool enabled) = 0;

    void closeEvent(QCloseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

    OperationRunner *runner_ = nullptr; // what writes

  private:
    enum class State : std::uint8_t { idle, reading, good, bad };

    void readNow();
    void refresh();
    void start();
    void connectRunner();
    void onRunningChanged(bool running);
    void onWritten(const seedarc::experimental::GenerationsSummary &summary);
    void onFailed(const QString &title, const QString &message);

    QString name_;
    QString doing_;
    AppSettings settings_;
    SettingsStore store_;
    OperationRunner *checker_ = nullptr;
    QTimer *delay_ = nullptr;
    State state_ = State::idle;
    bool again_ = false; // the checker is being stopped to begin anew
    QString result_;     // of the check
    QString written_;

    QVBoxLayout *column_ = nullptr;
    OutputFields *output_ = nullptr;
    QLabel *hint_ = nullptr;
    QPushButton *start_ = nullptr;
    TaskBanner *banner_ = nullptr;
    QPointer<QMessageBox> closeBox_;
    bool closing_ = false;
};

} // namespace seedarc::gui
