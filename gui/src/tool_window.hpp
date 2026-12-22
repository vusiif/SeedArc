// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// 整理, 拼包 and 拆包 for the redesigned window (GUI-006): until they are designed anew, the pages
// of the old window each live in a window of their own.

#include "operation_runner.hpp"
#include "settings_store.hpp"

#include <QList>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <cstdint>
#include <functional>

class QCloseEvent;
class QLabel;
class QMessageBox;
class QPushButton;
class QResizeEvent;
class QTableWidget;

namespace seedarc::gui {

class ConsolidatePage;
class SplicePage;
class SplitArchiveDialog;
class TaskBanner;

enum class Tool : std::uint8_t { Consolidate, Splice, Split };

class ToolWindow final : public QWidget {
    Q_OBJECT

  public:
    ToolWindow(Tool tool, const AppSettings &settings, const SettingsStore &store,
               QWidget *parent = nullptr);

    // The archive to work on; for 拼包 one more of them. Nothing while something runs.
    void setArchive(const QString &path);
    void applyColors();
    [[nodiscard]] bool isBusy() const { return runner_->isRunning(); }

  signals:
    void openRequested(const QString &archivePath);
    void archiveWritten(); // and recorded among the recent ones

  protected:
    void closeEvent(QCloseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

  private:
    QWidget *createConsolidate();
    QWidget *createSplice();
    QWidget *createSplit();
    void connectRunner();
    void connectChecker();

    void describe(const QString &path);
    void onDescribed(const QString &path,
                     const seedarc::experimental::ArchiveDescription &description);
    void onDescribeFailed(const QString &why);
    // Reading runs beside the page, one at a time: a newer one takes the place of the last.
    void check(std::function<void()> start);
    [[nodiscard]] bool startPending();

    [[nodiscard]] QList<std::uint32_t> checkedGenerations() const;
    void updateSplitActions();
    void askSplit();

    void onRunningChanged(bool running);
    void onWritten(const QString &output, const QString &text);
    void onFailed(const QString &title, const QString &message);
    void onExpansionPrompt(quint64 promptId, quint64 outputBytes, quint64 archiveBytes);
    void cancel();

    Tool tool_;
    AppSettings settings_;
    SettingsStore store_;
    OperationRunner *runner_ = nullptr;  // what writes
    OperationRunner *checker_ = nullptr; // what only reads
    std::function<void()> pending_;
    TaskBanner *banner_ = nullptr;

    // One of these three.
    ConsolidatePage *consolidate_ = nullptr;
    SplicePage *splice_ = nullptr;
    QTableWidget *generations_ = nullptr;

    QString archive_; // 拆包
    QLabel *splitTitle_ = nullptr;
    QLabel *splitHint_ = nullptr;
    QPushButton *splitButton_ = nullptr;
    QPointer<SplitArchiveDialog> splitDialog_;

    ConsolidateRequest consolidateRequest_;
    SpliceRequest spliceRequest_;
    SplitRequest splitRequest_;

    QPointer<QMessageBox> expansionBox_;
    QPointer<QMessageBox> closeBox_;
    bool closing_ = false;
};

} // namespace seedarc::gui
