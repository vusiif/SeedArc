// SPDX-License-Identifier: GPL-3.0-or-later
#include "tool_window.hpp"

#include "consolidate_page.hpp"
#include "path_utils.hpp"
#include "splice_page.hpp"
#include "split_archive_dialog.hpp"
#include "task_banner.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCloseEvent>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include <array>
#include <cstddef>
#include <utility>

namespace seedarc::gui {

namespace {

enum SplitColumn : int { ColumnOrder, ColumnFiles, ColumnSize, ColumnRecipe, ColumnCount };

QString fileNameOf(const QString &path) {
    return QFileInfo(QDir::fromNativeSeparators(path)).fileName();
}

QString toolName(Tool tool) {
    switch (tool) {
    case Tool::Consolidate:
        return QStringLiteral("整理");
    case Tool::Splice:
        return QStringLiteral("拼包");
    case Tool::Split:
        break;
    }
    return QStringLiteral("拆包");
}

} // namespace

ToolWindow::ToolWindow(Tool tool, const AppSettings &settings, const SettingsStore &store,
                       QWidget *parent)
    : QWidget(parent, Qt::Window), tool_(tool), settings_(settings), store_(store),
      runner_(new OperationRunner(this)), checker_(new OperationRunner(this)) {
    setObjectName(QStringLiteral("ToolWindow"));
    setAttribute(Qt::WA_StyledBackground, true);
    setWindowTitle(toolName(tool));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(tool == Tool::Consolidate ? createConsolidate()
                      : tool == Tool::Splice    ? createSplice()
                                                : createSplit());
    banner_ = new TaskBanner(this);
    connect(banner_, &TaskBanner::cancelRequested, this, &ToolWindow::cancel);
    connectRunner();
    connectChecker();
    applyColors();
    setFocus(); // no field is outlined before a key is pressed
    if (tool == Tool::Split) {
        resize(720, 480);
    } else {
        resize(1000, 700);
    }
}

// ---- the pages ----------------------------------------------------------------------------------

QWidget *ToolWindow::createConsolidate() {
    consolidate_ = new ConsolidatePage(this);
    consolidate_->initializeDefaults(settings_);
    connect(consolidate_, &ConsolidatePage::describeArchiveRequested, this, &ToolWindow::describe);
    connect(consolidate_, &ConsolidatePage::consolidateRequested, this,
            [this](const ConsolidateRequest &request) {
                consolidateRequest_ = request;
                runner_->startConsolidate(request);
            });
    connect(consolidate_, &ConsolidatePage::openArchiveRequested, this, &ToolWindow::openRequested);
    return consolidate_;
}

QWidget *ToolWindow::createSplice() {
    splice_ = new SplicePage(this);
    splice_->initializeDefaults(settings_);
    connect(splice_, &SplicePage::checkSpliceRequested, this,
            [this](const SpliceCheckRequest &request) {
                check([this, request]() { checker_->startCheckSplice(request); });
            });
    connect(splice_, &SplicePage::cancelSpliceCheckRequested, this, [this]() {
        pending_ = {};
        checker_->cancel();
    });
    connect(splice_, &SplicePage::spliceRequested, this, [this](const SpliceRequest &request) {
        spliceRequest_ = request;
        runner_->startSplice(request);
    });
    connect(splice_, &SplicePage::openArchiveRequested, this, &ToolWindow::openRequested);
    return splice_;
}

QWidget *ToolWindow::createSplit() {
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(metrics::kSpace6, metrics::kSpace4, metrics::kSpace6,
                               metrics::kSpace4);
    layout->setSpacing(metrics::kSpace3);

    splitTitle_ = new QLabel(page);
    splitTitle_->setTextFormat(Qt::PlainText);
    splitTitle_->setProperty("role", QStringLiteral("cardTitle"));
    layout->addWidget(splitTitle_);
    splitHint_ = new QLabel(page);
    splitHint_->setTextFormat(Qt::PlainText);
    splitHint_->setProperty("role", QStringLiteral("muted"));
    splitHint_->setWordWrap(true);
    layout->addWidget(splitHint_);

    generations_ = new QTableWidget(0, ColumnCount, page);
    generations_->setAccessibleName(QStringLiteral("压缩包里的各代"));
    generations_->setHorizontalHeaderLabels({QStringLiteral("代"), QStringLiteral("文件数"),
                                             QStringLiteral("原始大小"),
                                             QStringLiteral("压缩方式")});
    generations_->verticalHeader()->setVisible(false);
    generations_->setShowGrid(false);
    generations_->setWordWrap(false);
    generations_->setSelectionBehavior(QAbstractItemView::SelectRows);
    generations_->setSelectionMode(QAbstractItemView::SingleSelection);
    generations_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    QHeaderView *header = generations_->horizontalHeader();
    header->setHighlightSections(false);
    header->setSectionResizeMode(ColumnRecipe, QHeaderView::Stretch);
    generations_->setColumnWidth(ColumnOrder, 130);
    generations_->setColumnWidth(ColumnFiles, 100);
    generations_->setColumnWidth(ColumnSize, 120);
    installFullRowHover(generations_);
    connect(generations_, &QTableWidget::itemChanged, this, &ToolWindow::updateSplitActions);
    layout->addWidget(generations_, 1);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    splitButton_ = new QPushButton(page);
    splitButton_->setProperty("variant", QStringLiteral("primary"));
    connect(splitButton_, &QPushButton::clicked, this, &ToolWindow::askSplit);
    buttons->addWidget(splitButton_);
    layout->addLayout(buttons);
    updateSplitActions();
    return page;
}

void ToolWindow::setArchive(const QString &path) {
    if (closing_ || runner_->isRunning() || splitDialog_ != nullptr) {
        return;
    }
    if (splice_ != nullptr) {
        splice_->addArchivePaths({path});
        return;
    }
    setWindowTitle(QStringLiteral("%1 - %2").arg(toolName(tool_), fileNameOf(path)));
    if (consolidate_ != nullptr) {
        consolidate_->setSourceArchivePath(path); // asks for its description
        return;
    }
    archive_ = path;
    splitTitle_->setText(QStringLiteral("从“%1”拆出一个新的压缩包").arg(fileNameOf(path)));
    splitHint_->setText(QStringLiteral("正在读取…"));
    generations_->setRowCount(0);
    updateSplitActions();
    describe(path);
}

void ToolWindow::applyColors() {
    if (consolidate_ != nullptr) {
        consolidate_->applyThemeColors(activeThemeTokens());
    }
    if (splice_ != nullptr) {
        splice_->applyThemeColors(activeThemeTokens());
    }
}

// ---- reading ------------------------------------------------------------------------------------

void ToolWindow::check(std::function<void()> start) {
    if (closing_) {
        return;
    }
    if (checker_->isRunning()) {
        pending_ = std::move(start);
        checker_->cancel();
        return;
    }
    start();
}

bool ToolWindow::startPending() {
    if (closing_ || !pending_) {
        return false;
    }
    std::exchange(pending_, {})();
    return true;
}

void ToolWindow::describe(const QString &path) {
    check([this, path]() { checker_->startDescribe(path); });
}

void ToolWindow::connectChecker() {
    connect(checker_, &OperationRunner::describeFinished, this, &ToolWindow::onDescribed);
    connect(checker_, &OperationRunner::spliceCheckFinished, this,
            [this](const QStringList &paths, const QString &output,
                   const seedarc::experimental::GenerationsCheck &result) {
                if (!startPending()) {
                    splice_->setSpliceCheckResult(paths, output, result);
                }
            });
    connect(checker_, &OperationRunner::splitCheckFinished, this,
            [this](const QString &path, const QList<std::uint32_t> &generations,
                   const QString &output, const seedarc::experimental::GenerationsCheck &result) {
                if (!startPending() && splitDialog_ != nullptr) {
                    splitDialog_->setCheckResult(path, generations, output, result);
                }
            });
    connect(checker_, &OperationRunner::operationCancelled, this, [this](OperationKind kind) {
        if (startPending()) {
            return;
        }
        if (kind == OperationKind::Describe) {
            onDescribeFailed({});
        } else if (kind == OperationKind::CheckSplice) {
            splice_->setSpliceCheckCancelled();
        } else if (splitDialog_ != nullptr) {
            splitDialog_->setCheckCancelled();
        }
    });
    connect(checker_, &OperationRunner::operationFailed, this,
            [this](OperationKind kind, seedarc::ErrorCode, const QString &title,
                   const QString &message) {
                if (startPending()) {
                    return;
                }
                const QString why =
                    message.isEmpty() ? title : QStringLiteral("%1：%2").arg(title, message);
                if (kind == OperationKind::Describe) {
                    onDescribeFailed(why);
                } else if (kind == OperationKind::CheckSplice) {
                    splice_->setSpliceCheckFailed(why);
                } else if (splitDialog_ != nullptr) {
                    splitDialog_->setCheckFailed(why);
                }
            });
}

void ToolWindow::onDescribed(const QString &path,
                             const seedarc::experimental::ArchiveDescription &description) {
    if (startPending()) {
        return;
    }
    if (consolidate_ != nullptr) {
        // The page may have been emptied meanwhile.
        if (normalizedArchivePathsEqual(path, consolidate_->sourceArchivePath())) {
            consolidate_->setSourceArchiveDescription(path, description);
        }
        return;
    }
    const auto count = static_cast<int>(description.generations.size());
    splitHint_->setText(
        count > 1
            ? QStringLiteral("压缩时写入的是第 0 代，之后每添加一次文件就多一代。勾选要放进新压缩包"
                             "的代，数据原样复制，原来的压缩包不变。")
            : QStringLiteral("这个压缩包只有一代，拆出来和原来一样。添加过文件的压缩包才需要"
                             "拆包。"));
    const QSignalBlocker blocker(generations_);
    generations_->setRowCount(count);
    for (int row = 0; row < count; ++row) {
        const auto &generation = description.generations[static_cast<std::size_t>(row)];
        auto *order = new QTableWidgetItem(QStringLiteral("第 %1 代").arg(generation.index));
        order->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        order->setCheckState(Qt::Unchecked);
        order->setData(Qt::UserRole, generation.index);
        const QString recipe = fromArchivePath(generation.recipe);
        const std::array texts{QString::number(generation.files), formatBytes(generation.raw_bytes),
                               recipe};
        generations_->setItem(row, ColumnOrder, order);
        for (int column = ColumnFiles; column < ColumnCount; ++column) {
            auto *item = new QTableWidgetItem(texts[static_cast<std::size_t>(column - 1)]);
            if (column != ColumnRecipe) {
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            }
            generations_->setItem(row, column, item);
        }
        generations_->item(row, ColumnRecipe)->setToolTip(plainToolTip(recipe));
    }
    updateSplitActions();
}

void ToolWindow::onDescribeFailed(const QString &why) {
    if (consolidate_ != nullptr) {
        consolidate_->clearSourceArchiveDescription(why);
    } else {
        splitHint_->setText(why.isEmpty() ? QStringLiteral("没有读取。")
                                          : QStringLiteral("读不了这个压缩包。") + why);
    }
}

// ---- splitting ----------------------------------------------------------------------------------

QList<std::uint32_t> ToolWindow::checkedGenerations() const {
    QList<std::uint32_t> checked;
    for (int row = 0; row < generations_->rowCount(); ++row) {
        const QTableWidgetItem *item = generations_->item(row, ColumnOrder);
        if (item != nullptr && item->checkState() == Qt::Checked) {
            checked += item->data(Qt::UserRole).toUInt();
        }
    }
    return checked;
}

void ToolWindow::updateSplitActions() {
    const qsizetype count = checkedGenerations().size();
    splitButton_->setText(count == 0 ? QStringLiteral("拆成新的压缩包…")
                                     : QStringLiteral("把 %1 代拆成新的压缩包…").arg(count));
    splitButton_->setEnabled(count > 0 && !runner_->isRunning());
    generations_->setEnabled(!runner_->isRunning());
}

void ToolWindow::askSplit() {
    const QList<std::uint32_t> generations = checkedGenerations();
    if (closing_ || runner_->isRunning() || splitDialog_ != nullptr || generations.isEmpty()) {
        return;
    }
    auto *dialog = new SplitArchiveDialog(archive_, generations,
                                          static_cast<std::uint32_t>(generations_->rowCount()),
                                          activeThemeTokens(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    splitDialog_ = dialog;
    connect(dialog, &SplitArchiveDialog::checkSplitRequested, this,
            [this](const SplitCheckRequest &request) {
                splitDialog_->setCheckBusy(true);
                check([this, request]() { checker_->startCheckSplit(request); });
            });
    connect(dialog, &QDialog::finished, this, [this, dialog, generations](int result) {
        const QString output = dialog->outputArchivePath();
        splitDialog_.clear();
        pending_ = {};
        checker_->cancel();
        if (result != QDialog::Accepted || closing_ || output.isEmpty()) {
            return;
        }
        splitRequest_ = {archive_, generations, output, settings_.runtime};
        runner_->startSplit(splitRequest_);
    });
    dialog->open();
}

// ---- writing ------------------------------------------------------------------------------------

void ToolWindow::connectRunner() {
    connect(runner_, &OperationRunner::runningChanged, this, &ToolWindow::onRunningChanged);
    connect(runner_, &OperationRunner::progressChanged, this,
            [this](seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total) {
                banner_->setProgress(progressPhaseText(phase, runner_->currentOperation()), done,
                                     total);
            });
    connect(runner_, &OperationRunner::expansionConfirmationRequired, this,
            &ToolWindow::onExpansionPrompt);
    connect(runner_, &OperationRunner::consolidateFinished, this,
            [this](const seedarc::experimental::ConsolidateSummary &summary) {
                const QString &output = consolidateRequest_.outputArchive;
                consolidate_->showConsolidateResult(output, summary);
                onWritten(output,
                          QStringLiteral("整理好了：%1，%2 → %3")
                              .arg(fileNameOf(output), formatBytes(summary.archive_bytes_before),
                                   formatBytes(summary.packed.archive_bytes)));
            });
    connect(runner_, &OperationRunner::spliceFinished, this,
            [this](const seedarc::experimental::SpliceSummary &summary) {
                const QString &output = spliceRequest_.outputArchive;
                splice_->showSpliceResult(spliceRequest_.archivePaths, output, summary);
                onWritten(output, QStringLiteral("拼好了：%1，%2 个文件，%3")
                                      .arg(fileNameOf(output))
                                      .arg(summary.files)
                                      .arg(formatBytes(summary.archive_bytes)));
            });
    connect(runner_, &OperationRunner::splitFinished, this,
            [this](const seedarc::experimental::SplitSummary &summary) {
                const QString &output = splitRequest_.outputArchive;
                onWritten(output, QStringLiteral("拆好了：%1，%2 个文件，%3")
                                      .arg(fileNameOf(output))
                                      .arg(summary.files)
                                      .arg(formatBytes(summary.archive_bytes)));
            });
    connect(runner_, &OperationRunner::operationCancelled, this, [this]() {
        if (!closing_) {
            banner_->showResult(QStringLiteral("已取消，没有留下文件"));
        }
    });
    connect(runner_, &OperationRunner::operationFailed, this,
            [this](OperationKind, seedarc::ErrorCode, const QString &title,
                   const QString &message) { onFailed(title, message); });
}

void ToolWindow::onRunningChanged(bool running) {
    if (consolidate_ != nullptr) {
        consolidate_->setRunning(running);
    } else if (splice_ != nullptr) {
        splice_->setRunning(running);
    } else {
        updateSplitActions();
    }
    if (running) {
        const QString &output = tool_ == Tool::Consolidate ? consolidateRequest_.outputArchive
                                : tool_ == Tool::Splice    ? spliceRequest_.outputArchive
                                                           : splitRequest_.outputArchive;
        banner_->startTask(QStringLiteral("正在写 ") + fileNameOf(output));
        return;
    }
    banner_->endTask();
    if (expansionBox_ != nullptr) {
        expansionBox_->close();
    }
    if (closeBox_ != nullptr) {
        closeBox_->close(); // nothing left to ask about
    }
    if (closing_) {
        QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
    }
}

void ToolWindow::onWritten(const QString &output, const QString &text) {
    store_.recordRecentArchive(output);
    emit archiveWritten();
    if (!closing_) {
        banner_->showResult(text, QStringLiteral("打开"),
                            [this, output]() { emit openRequested(output); });
    }
}

void ToolWindow::onFailed(const QString &title, const QString &message) {
    if (closing_) {
        return;
    }
    auto *box = new QMessageBox(
        QMessageBox::Warning, QStringLiteral("%1没有完成").arg(toolName(tool_)),
        message.isEmpty() ? title : title + u'\n' + message, QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    QPushButton *ok = box->addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    styleThemedMessageBox(box, ok);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    box->open();
}

void ToolWindow::onExpansionPrompt(quint64 promptId, quint64 outputBytes, quint64 archiveBytes) {
    if (closing_) {
        runner_->respondToExpansionPrompt(promptId, false);
        return;
    }
    QPushButton *go = nullptr;
    QMessageBox *box = makeExpansionWarning(this, outputBytes, archiveBytes, go);
    box->setWindowModality(Qt::NonModal); // cancel in the banner stays usable
    expansionBox_ = box;
    connect(box, &QMessageBox::finished, this, [this, box, promptId, go]() {
        runner_->respondToExpansionPrompt(promptId, box->clickedButton() == go);
    });
    box->show();
    box->raise();
    box->activateWindow();
}

void ToolWindow::cancel() {
    if (expansionBox_ != nullptr) {
        expansionBox_->close();
    }
    runner_->cancel();
}

void ToolWindow::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    banner_->place();
}

void ToolWindow::closeEvent(QCloseEvent *event) {
    if (!runner_->isRunning()) {
        closing_ = true;
        pending_ = {};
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
        QStringLiteral("现在关闭会取消%1，已写出的部分会清理掉，原来的压缩包不受影响。")
            .arg(toolName(tool_)),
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
            cancel();
        }
    });
    box->open();
}

} // namespace seedarc::gui
