// SPDX-License-Identifier: GPL-3.0-or-later
#include "tool_window.hpp"

#include "path_utils.hpp"
#include "task_banner.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kDelayMs = 250; // while a name is being typed

QString fileNameOf(const QString &path) { return fromFsPath(toFsPath(path).filename()); }

} // namespace

ToolWindow::ToolWindow(const QString &title, const QString &name, const QString &doing,
                       const AppSettings &settings, const SettingsStore &store, QWidget *parent)
    : QWidget(parent, Qt::Window), runner_(new OperationRunner(this)), name_(name), doing_(doing),
      settings_(settings), store_(store), checker_(new OperationRunner(this)),
      delay_(new QTimer(this)) {
    setObjectName(QStringLiteral("ToolWindow"));
    setAttribute(Qt::WA_StyledBackground, true);
    setWindowTitle(title);

    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(metrics::kSpace6, metrics::kSpace4, metrics::kSpace6,
                             metrics::kSpace4);
    page->setSpacing(metrics::kSpace3);
    column_ = new QVBoxLayout();
    column_->setSpacing(metrics::kSpace3);
    page->addLayout(column_, 1);
    output_ = new OutputFields(this);
    page->addWidget(output_);
    auto *bottom = new QHBoxLayout();
    bottom->setSpacing(metrics::kSpace4);
    hint_ = new QLabel(this);
    hint_->setTextFormat(Qt::PlainText);
    hint_->setWordWrap(true);
    start_ = new QPushButton(QStringLiteral("开始") + name, this);
    start_->setProperty("variant", QStringLiteral("primary"));
    bottom->addWidget(hint_, 1);
    bottom->addWidget(start_, 0, Qt::AlignBottom);
    page->addLayout(bottom);

    banner_ = new TaskBanner(this);
    connect(banner_, &TaskBanner::cancelRequested, runner_, &OperationRunner::cancel);
    banner_->setDetailsShown(store_.loadProgressDetails());
    connect(banner_, &TaskBanner::detailsToggled, this,
            [this](bool shown) { store_.recordProgressDetails(shown); });
    connect(start_, &QPushButton::clicked, this, &ToolWindow::start);
    connect(output_, &OutputFields::changed, this, &ToolWindow::restart);
    delay_->setSingleShot(true);
    delay_->setInterval(kDelayMs);
    connect(delay_, &QTimer::timeout, this, &ToolWindow::readNow);
    connectRunner();
    connect(checker_, &OperationRunner::operationCancelled, this, [this]() { (void)isCurrent(); });
    connect(checker_, &OperationRunner::operationFailed, this,
            [this](OperationKind kind, seedarc::ErrorCode code, const QString &title,
                   const QString &message) {
                if (!isCurrent()) {
                    return;
                }
                state_ = State::bad;
                result_.clear();
                const auto plain =
                    archiveProblem(code, message, kind == OperationKind::Inspect, false);
                readFailed(plain ? *plain : message.isEmpty() ? title : message);
                refresh();
            });
}

// ---- checking -----------------------------------------------------------------------------------

void ToolWindow::restart() {
    if (closing_ || runner_->isRunning()) {
        return;
    }
    state_ = State::idle;
    if (missing().isEmpty() || mustRead()) {
        state_ = State::reading;
        delay_->start();
    } else {
        delay_->stop();
    }
    if (checker_->isRunning()) {
        again_ = true;
        checker_->cancel();
    }
    showIssues(nullptr);
    refresh();
}

void ToolWindow::readNow() {
    if (closing_ || runner_->isRunning() || state_ != State::reading || checker_->isRunning()) {
        return; // the checker that ends starts the next one
    }
    if (mustRead() || output_->check().text.isEmpty()) {
        read(output_->path());
    }
}

bool ToolWindow::isCurrent() {
    if (closing_) {
        return false;
    }
    if (std::exchange(again_, false)) {
        if (!delay_->isActive()) {
            readNow();
        }
        return false;
    }
    return true;
}

void ToolWindow::setChecked(const seedarc::experimental::GenerationsCheck &check) {
    state_ = check.ok() ? State::good : State::bad;
    result_ = QStringLiteral("新的包有 %1 个文件，至少 %2")
                  .arg(check.files)
                  .arg(formatBytes(check.bytes_before_trailer));
    showIssues(check.ok() ? nullptr : &check);
    refresh();
}

void ToolWindow::refresh() {
    const bool running = runner_->isRunning();
    setInputsEnabled(!running);
    output_->setEnabled(!running);
    FormProblem problem{missing()};
    if (problem.text.isEmpty()) {
        problem = output_->check();
    }
    QString text = problem.text;
    if (text.isEmpty()) {
        const QString note = output_->note();
        text = state_ == State::good      ? result_ + (note.isEmpty() ? QString() : u'。' + note)
               : state_ == State::reading ? QStringLiteral("正在检查…")
                                          : QString();
    }
    setHint(hint_, text, problem.wrong);
    hint_->show(); // keeps the button where it is
    start_->setEnabled(problem.text.isEmpty() && state_ == State::good && !running);
}

// ---- writing ------------------------------------------------------------------------------------

void ToolWindow::start() {
    output_->invalidateProbe();
    refresh(); // the folder may have changed since
    if (start_->isEnabled() && !closing_) {
        written_ = output_->path();
        write(written_);
    }
}

void ToolWindow::connectRunner() {
    connect(runner_, &OperationRunner::runningChanged, this, &ToolWindow::onRunningChanged);
    connect(runner_, &OperationRunner::progressChanged, this,
            [this](seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total) {
                using seedarc::experimental::ProgressPhase;
                banner_->setProgress(phase == ProgressPhase::preparing ? QStringLiteral("准备中…")
                                     : phase == ProgressPhase::checking
                                         ? QStringLiteral("检查新的压缩包…")
                                         : QStringLiteral("核对并复制…"),
                                     done, total);
            });
    connect(runner_, &OperationRunner::progressDetailed, banner_, &TaskBanner::setDetails);
    connect(runner_, &OperationRunner::spliceFinished, this, &ToolWindow::onWritten);
    connect(runner_, &OperationRunner::splitFinished, this, &ToolWindow::onWritten);
    connect(runner_, &OperationRunner::operationCancelled, this, [this]() {
        if (!closing_) {
            banner_->showResult(QStringLiteral("已取消，没有留下文件"));
        }
    });
    connect(runner_, &OperationRunner::operationFailed, this,
            [this](OperationKind, seedarc::ErrorCode code, const QString &title,
                   const QString &message) {
                const auto plain = archiveProblem(code, message, false, false);
                onFailed(title, plain ? *plain : message);
            });
}

void ToolWindow::onRunningChanged(bool running) {
    if (running) {
        delay_->stop();
        refresh();
        banner_->startTask(doing_ + fileNameOf(written_));
        return;
    }
    banner_->endTask();
    if (closeBox_ != nullptr) {
        closeBox_->close(); // nothing left to ask about
    }
    if (closing_) {
        QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
        return;
    }
    output_->invalidateProbe();
    restart(); // the name is taken now
}

void ToolWindow::onWritten(const seedarc::experimental::GenerationsSummary &summary) {
    store_.recordRecentArchive(written_);
    emit archiveWritten();
    if (!closing_) {
        banner_->showResult(QStringLiteral("%1好了：%2，%3 个文件，%4")
                                .arg(name_, fileNameOf(written_))
                                .arg(summary.files)
                                .arg(formatBytes(summary.archive_bytes)),
                            QStringLiteral("打开"),
                            [this, output = written_]() { emit openRequested(output); });
    }
}

void ToolWindow::onFailed(const QString &title, const QString &message) {
    if (closing_) {
        return;
    }
    auto *box =
        new QMessageBox(QMessageBox::Warning, QStringLiteral("没有%1").arg(name_),
                        message.isEmpty() ? title : title + QStringLiteral("\n\n") + message,
                        QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    QPushButton *ok = box->addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    styleThemedMessageBox(box, ok);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    box->open();
}

void ToolWindow::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    banner_->place();
}

void ToolWindow::closeEvent(QCloseEvent *event) {
    if (!runner_->isRunning()) {
        closing_ = true;
        delay_->stop();
        checker_->cancel();
        event->accept();
        return;
    }
    event->ignore();
    if (closing_) {
        return;
    }
    if (closeBox_ != nullptr) {
        closeBox_->raise();
        closeBox_->activateWindow();
        return;
    }
    auto *box = new QMessageBox(
        QMessageBox::Question, QStringLiteral("还没有做完"),
        QStringLiteral("现在关闭会取消%1，已写出的部分会清理掉，原来的压缩包不受影响。").arg(name_),
        QMessageBox::NoButton, this);
    QPushButton *quit = box->addButton(QStringLiteral("取消并关闭"), QMessageBox::DestructiveRole);
    QPushButton *stay = box->addButton(QStringLiteral("继续做完"), QMessageBox::RejectRole);
    box->setDefaultButton(stay);
    box->setEscapeButton(stay);
    styleThemedMessageBox(box, nullptr, quit);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    closeBox_ = box;
    connect(box, &QMessageBox::finished, this, [this, box, quit]() {
        if (box->clickedButton() == quit && runner_->isRunning()) {
            closing_ = true;
            runner_->cancel();
        }
    });
    box->open();
}

} // namespace seedarc::gui
