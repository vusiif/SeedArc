// SPDX-License-Identifier: GPL-3.0-or-later
// AppWindow: what is dropped on it, and changing the open archive (ADR-0025).
#include "app_window.hpp"

#include "archive_view.hpp"
#include "drag_out.hpp"
#include "home_view.hpp"
#include "motion.hpp"
#include "path_utils.hpp"
#include "recompress_dialog.hpp"
#include "task_banner.hpp"
#include "ui_helpers.hpp"

#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace seedarc::gui {

namespace {

using seedarc::experimental::ForeignNameEncoding;

bool looksLikeArchive(const QString &path) {
    const QFileInfo info(path);
    return info.isFile() && hasArchiveName(info.fileName());
}

} // namespace

// ---- dropping -----------------------------------------------------------------------------------

void AppWindow::placeDropHint() {
    constexpr int margin = 24;
    dropHint_->setGeometry(rect().adjusted(margin, height() / 3, -margin, -height() / 3));
}

void AppWindow::dragEnterEvent(QDragEnterEvent *event) {
    if (!closing_ && !runner_->isRunning() && !localPaths(event->mimeData()).isEmpty()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
        home_->setDropHighlight(true);
        if (!archivePath_.isEmpty()) {
            const QStringList paths = localPaths(event->mimeData());
            const bool archive = paths.size() == 1 && looksLikeArchive(paths.first());
            const QString folder = archive_->currentFolder();
            dropHint_->setText(
                archive && !canChange() ? QStringLiteral("松手后打开这个压缩包")
                : archive               ? QStringLiteral("松手后选择：打开它，还是加进来")
                : !isChangeable()       ? QStringLiteral("这种压缩包不能添加文件，可以压缩成新的包")
                : !canChange()          ? QStringLiteral("正在看以前的样子，回到最新才能添加")
                : folder.isEmpty()
                    ? QStringLiteral("添加到“%1”").arg(QFileInfo(archivePath_).fileName())
                    : QStringLiteral("添加到“%1”的“%2”文件夹")
                          .arg(QFileInfo(archivePath_).fileName(), folder));
            placeDropHint();
            crossfade(this, dropHint_->geometry(), [this]() {
                dropHint_->show();
                dropHint_->raise();
            });
        }
    }
}

void AppWindow::dragLeaveEvent(QDragLeaveEvent *event) {
    hideDropHint();
    QWidget::dragLeaveEvent(event);
}

void AppWindow::dropEvent(QDropEvent *event) {
    hideDropHint();
    const QStringList paths = localPaths(event->mimeData());
    event->setDropAction(Qt::CopyAction);
    event->accept();
    // After the drop has returned: the program dragged from waits for it.
    QTimer::singleShot(
        0, this, [this, paths, into = archive_->currentFolder()]() { takeDropped(paths, into); });
}

void AppWindow::takeDropped(const QStringList &paths, const QString &into) {
    if (closing_ || paths.isEmpty()) {
        return;
    }
    const bool archive = paths.size() == 1 && looksLikeArchive(paths.first());
    if (archive && (archivePath_.isEmpty() || !canChange())) {
        openArchive(paths.first());
    } else if (archivePath_.isEmpty()) {
        compress(paths);
    } else if (!isChangeable()) {
        const QString why =
            outer_.empty()
                ? QStringLiteral("SeedArc 只能往 .sarc 里添加文件。zip、7z、rar 这类压缩包可以"
                                 "查看和解压。")
                : QStringLiteral("压缩包里的压缩包只能查看和解压。");
        QMessageBox *box =
            question(QStringLiteral("这种压缩包不能添加文件"),
                     why + QStringLiteral("\n\n要把拖进来的文件压缩成一个新的包吗？"));
        QPushButton *go = box->addButton(QStringLiteral("压缩成新包"), QMessageBox::AcceptRole);
        QPushButton *no = box->addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box->setEscapeButton(no);
        styleThemedMessageBox(box, go);
        connect(box, &QMessageBox::finished, this, [this, box, go, paths]() {
            if (box->clickedButton() == go) {
                compress(paths);
            }
        });
        box->open();
    } else if (!canChange()) {
        banner_->showResult(QStringLiteral("正在看以前的样子，回到最新才能添加"));
    } else if (archive) {
        QMessageBox *box = question(QStringLiteral("拖进来的也是压缩包"),
                                    QStringLiteral("要打开“%1”，还是把它加进现在这个包里？")
                                        .arg(QFileInfo(paths.first()).fileName()));
        QPushButton *open = box->addButton(QStringLiteral("打开它"), QMessageBox::AcceptRole);
        QPushButton *add = box->addButton(QStringLiteral("加进来"), QMessageBox::ActionRole);
        QPushButton *no = box->addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box->setEscapeButton(no);
        styleThemedMessageBox(box, open);
        connect(box, &QMessageBox::finished, this, [this, box, open, add, paths, into]() {
            if (box->clickedButton() == open) {
                openArchive(paths.first());
            } else if (box->clickedButton() == add) {
                addToOpen(paths, into);
            }
        });
        box->open();
    } else {
        addToOpen(paths, into);
    }
}

// ---- changing the open archive ------------------------------------------------------------------

QMessageBox *AppWindow::question(const QString &what, const QString &why) {
    auto *box = new QMessageBox(QMessageBox::Question, what, why, QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    return box;
}

bool AppWindow::canChange() const { return isChangeable() && !archive_->isPast(); }

bool AppWindow::beginChange() {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty() || !canChange()) {
        return false;
    }
    if (const auto drag = drag_.lock(); drag && drag->isBusy()) {
        banner_->showResult(QStringLiteral("拖出的文件还没复制完，等一下再改压缩包"));
        return false;
    }
    change_ = {};
    ++changeSequence_;
    change_.archive = archivePath_;
    change_.into = archive_->currentFolder();
    change_.runtime = settings_.runtime;
    return true;
}

bool AppWindow::isCurrentChange(quint64 sequence) const {
    return !closing_ && sequence == changeSequence_ && change_.archive == archivePath_;
}

void AppWindow::addToOpen(const QStringList &paths, const QString &into) {
    if (beginChange()) {
        change_.inputs = paths;
        change_.into = into;
        startOrAsk();
    }
}

void AppWindow::removeFromOpen(const QStringList &paths) {
    if (!paths.isEmpty() && beginChange()) {
        change_.remove = paths;
        startChange(); // reports first what would go
    }
}

void AppWindow::recompress() {
    if (recompressDialog_ != nullptr || !beginChange()) {
        return;
    }
    recompressDialog_ = new RecompressDialog(archivePath_, info_, settings_, this);
    recompressDialog_->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(recompressDialog_, &RecompressDialog::recompressRequested, this,
            [this](const ChangeRequest::Recompression &how, const QString &saveAs) {
                if (!beginChange()) { // begins afresh
                    return;
                }
                change_.recompress = how;
                change_.saveAs = saveAs;
                if (saveAs.isEmpty()) {
                    startOrAsk();
                } else {
                    startChange();
                }
            });
    recompressDialog_->open();
}

void AppWindow::askWaiting(const ChangeOutcome &outcome) {
    QMessageBox *box =
        question(QStringLiteral("重新压缩后没有变小"),
                 QStringLiteral("重新压缩后没有变小：原来是 %1，现在是 %2。还没有动原来的压缩包，"
                                "要换成新的吗？")
                     .arg(formatBytes(outcome.oldBytes), formatBytes(outcome.newBytes)));
    QPushButton *go = box->addButton(QStringLiteral("换成新的"), QMessageBox::ActionRole);
    QPushButton *no = box->addButton(QStringLiteral("保留原来的"), QMessageBox::RejectRole);
    box->setDefaultButton(no);
    box->setEscapeButton(no);
    styleThemedMessageBox(box, no);
    change_.waiting = outcome.waiting; // its file goes with this
    connect(box, &QMessageBox::finished, this, [this, box, go, sequence = changeSequence_]() {
        if (!isCurrentChange(sequence)) {
            if (sequence == changeSequence_) {
                change_.waiting.reset(); // another archive was opened; the file goes now
            }
            return;
        }
        if (box->clickedButton() == go) {
            startChange();
        } else {
            change_.waiting.reset();
            banner_->showResult(QStringLiteral("没有替换，压缩包和原来一样"));
        }
    });
    box->open();
}

void AppWindow::askRemove(const seedarc::experimental::RemovePlan &plan,
                          const ChangeConfirmation &confirmation) {
    const QStringList &paths = confirmation.paths;
    const QString what =
        paths.size() == 1
            ? QStringLiteral("从压缩包删除“%1”？").arg(paths.first().section(QLatin1Char('/'), -1))
            : QStringLiteral("从压缩包删除选中的 %1 项？").arg(paths.size());
    QString why = plan.removed_files == 0 ? QStringLiteral("里面没有文件。")
                                          : QStringLiteral("共 %1 个文件，%2。")
                                                .arg(plan.removed_files)
                                                .arg(formatBytes(plan.removed_bytes));
    why += QStringLiteral("电脑上的原文件不受影响，删除后还可以撤销。");
    std::uint64_t again = 0; // what shares a block with the removed files is compressed again
    for (const auto &generation : plan.generations) {
        if (generation.action == seedarc::experimental::RemoveAction::rebuild) {
            again += generation.kept_bytes;
        }
    }
    constexpr std::uint64_t worthSaying = 64ULL << 20;
    if (again >= worthSaying) {
        why += QStringLiteral("\n\n包里另有 %1 的文件要重新压缩，可能要等一会儿，期间约需 %2 "
                              "临时空间。")
                   .arg(formatBytes(again), formatBytes(plan.staging_bytes));
    }
    // Asked in the text: a title bar cuts a long name off.
    QMessageBox *box = question(QStringLiteral("确认删除"), what + QStringLiteral("\n\n") + why);
    QPushButton *go = box->addButton(QStringLiteral("删除"), QMessageBox::DestructiveRole);
    QPushButton *no = box->addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box->setDefaultButton(no);
    box->setEscapeButton(no);
    styleThemedMessageBox(box, nullptr, go);
    connect(box, &QMessageBox::finished, this,
            [this, box, go, confirmation, sequence = changeSequence_]() {
                if (isCurrentChange(sequence) && box->clickedButton() == go) {
                    change_.confirmed = confirmation;
                    startOrAsk();
                }
            });
    box->open();
}

void AppWindow::startOrAsk() {
    const auto now = fileStamp(change_.archive);
    const bool answered = change_.keepOldBeside || !change_.saveAs.isEmpty();
    if (!answered && now && (!change_.confirmed || change_.confirmed->archive == *now) &&
        !runner_->changeSystem().recycles(change_.archive, now->size)) {
        askWithoutRecycleBin();
    } else {
        startChange();
    }
}

void AppWindow::startChange() {
    if (runner_->isRunning() || !isCurrentChange(changeSequence_)) {
        return; // something else was begun while a question stood
    }
    undoing_ = false;
    (void)runner_->startChange(change_);
    change_.waiting.reset(); // the runner holds it now
}

void AppWindow::askWithoutRecycleBin() {
    QMessageBox *box =
        question(QStringLiteral("原来的压缩包放不进回收站"),
                 QStringLiteral("原来的压缩包放不进回收站：它可能在网络盘或 U "
                                "盘上，或者比回收站还大。可以直接修改，并把原来的那份"
                                "留在旁边；也可以另存为新的包，原来的不动。"));
    QPushButton *save = box->addButton(QStringLiteral("另存为新包…"), QMessageBox::AcceptRole);
    QPushButton *keep = box->addButton(QStringLiteral("修改并留下旧包"), QMessageBox::ActionRole);
    QPushButton *no = box->addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box->setEscapeButton(no);
    styleThemedMessageBox(box, save);
    connect(box, &QMessageBox::finished, this,
            [this, box, save, keep, sequence = changeSequence_]() {
                if (!isCurrentChange(sequence)) {
                    return;
                }
                if (box->clickedButton() == keep) {
                    change_.keepOldBeside = true;
                    startChange();
                } else if (box->clickedButton() == save) {
                    const QString path = QFileDialog::getSaveFileName(
                        this, QStringLiteral("另存为新的压缩包"), QFileInfo(archivePath_).path(),
                        QStringLiteral("SeedArc 压缩包 (*.sarc)"), nullptr,
                        QFileDialog::DontConfirmOverwrite); // existing files are refused
                    if (!path.isEmpty() && isCurrentChange(sequence)) {
                        change_.saveAs = path;
                        startChange();
                    }
                }
            });
    box->open();
}

void AppWindow::askSameNames(const ChangeConfirmation &confirmation) {
    const QStringList &names = confirmation.paths;
    constexpr qsizetype shown = 8;
    QString list = names.first(std::min(names.size(), shown)).join(QLatin1Char('\n'));
    if (names.size() > shown) {
        list += QStringLiteral("\n…… 共 %1 个").arg(names.size());
    }
    QMessageBox *box =
        names.isEmpty()
            ? question(QStringLiteral("添加清单已变化"),
                       QStringLiteral("现在没有同名文件了，要继续添加吗？"))
            : question(QStringLiteral("包里已经有同名的文件"),
                       QStringLiteral("包里已经有同名的文件，要用新的替换吗？\n\n") + list);
    QPushButton *go =
        box->addButton(names.isEmpty() ? QStringLiteral("继续添加") : QStringLiteral("替换"),
                       QMessageBox::AcceptRole);
    QPushButton *no = box->addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box->setDefaultButton(no);
    box->setEscapeButton(no);
    styleThemedMessageBox(box, go);
    connect(box, &QMessageBox::finished, this,
            [this, box, go, confirmation, sequence = changeSequence_]() {
                if (isCurrentChange(sequence) && box->clickedButton() == go) {
                    change_.confirmed = confirmation;
                    startOrAsk(); // the archive may have grown since
                }
            });
    box->open();
}

void AppWindow::onChanged(const ChangeOutcome &outcome) {
    if (closing_) {
        return;
    }
    if (outcome.confirmation) {
        if (outcome.plan) {
            askRemove(*outcome.plan, *outcome.confirmation);
        } else {
            askSameNames(*outcome.confirmation);
        }
        return;
    }
    if (!outcome.leftover.isEmpty()) {
        showProblem(outcome.waiting ? QStringLiteral("临时文件没删干净")
                                    : QStringLiteral("压缩包改好了，但有临时文件没删干净"),
                    outcome.leftover);
    }
    if (outcome.waiting) {
        askWaiting(outcome);
        return;
    }
    QString text =
        change_.recompress ? QStringLiteral("重新压缩好了：%1 → %2")
                                 .arg(formatBytes(outcome.oldBytes), formatBytes(outcome.newBytes))
        : change_.remove.isEmpty() ? QStringLiteral("已添加 %1 个文件").arg(outcome.added)
        : outcome.removed == 0     ? QStringLiteral("已删除空文件夹")
                                   : QStringLiteral("已删除 %1 个文件").arg(outcome.removed);
    if (outcome.replaced != 0) {
        text += QStringLiteral("，其中 %1 个换掉了同名的").arg(outcome.replaced);
    }
    if (!change_.saveAs.isEmpty()) {
        reload_ = Reload{change_.into, text + QStringLiteral("，这是新存的包")};
        inspect(QDir::fromNativeSeparators(change_.saveAs), ForeignNameEncoding::automatic);
        return;
    }
    undo_ = outcome.undo;
    text += outcome.leftBeside.isEmpty()
                ? QStringLiteral("。原来的包（%1）在回收站").arg(formatBytes(outcome.oldBytes))
                : QStringLiteral("。原来的包留在旁边，叫“%1”").arg(outcome.leftBeside);
    reload(change_.into, text);
}

void AppWindow::undoLastChange() {
    if (closing_ || runner_->isRunning() || !canChange() || !undo_ ||
        undo_->archive != archivePath_) {
        return;
    }
    if (const auto drag = drag_.lock(); drag && drag->isBusy()) {
        banner_->showResult(QStringLiteral("拖出的文件还没复制完，等一下再撤销"));
        return;
    }
    undoing_ = true;
    (void)runner_->startUndoChange(*undo_);
}

void AppWindow::reload(const QString &folder, const QString &text) {
    if (closing_) {
        return;
    }
    reload_ = Reload{folder, text};
    inspect(archivePath_, ForeignNameEncoding::automatic);
}

} // namespace seedarc::gui
