// SPDX-License-Identifier: GPL-3.0-or-later
// AppWindow: what went wrong, and what is asked while something runs.
#include "app_window.hpp"

#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace seedarc::gui {

void AppWindow::onFailed(OperationKind kind, seedarc::ErrorCode code, const QString &title,
                         const QString &message) {
    if (closing_) {
        forgetPackPassword();
        return;
    }
    if (kind == OperationKind::Pack) {
        if (code == seedarc::ErrorCode::output_conflict && packUnderNextName()) {
            return;
        }
        forgetPackPassword();
        const QString folder =
            QFileInfo(QDir::fromNativeSeparators(pack_.outputArchive)).absolutePath();
        QString why = message.isEmpty() ? title : title + QStringLiteral("\n\n") + message;
        if (code == seedarc::ErrorCode::io_error && refusesNewFiles(folder)) {
            why = QStringLiteral("不能在这个文件夹里新建文件，请检查它的权限：\n%1\n\n")
                      .arg(QDir::toNativeSeparators(folder)) +
                  why;
        }
        showProblem(QStringLiteral("没有压缩"), why);
        return;
    }
    const bool wrong = message == QLatin1StringView(seedarc::experimental::foreign_wrong_password);
    if (code == seedarc::ErrorCode::invalid_argument &&
        (wrong || message == QLatin1StringView(seedarc::experimental::foreign_password_needed))) {
        askPassword(kind, wrong);
        return;
    }
    // The name was free when it was chosen and is taken now: use the next one.
    if (kind == OperationKind::Extract && code == seedarc::ErrorCode::output_conflict &&
        renames_ < kMaxRenames && fsPathExists(extract_.targetDir)) {
        ++renames_;
        const QString next = freeOutputPath(extractPlace_, QString());
        if (!next.isEmpty()) {
            extract_.targetDir = next;
            startExtract();
            return;
        }
    }
    const auto plain =
        archiveProblem(code, message, kind == OperationKind::Inspect, password_.has_value());
    pendingPath_.clear();
    const bool inner = entering_.has_value();
    abandonInner();
    reload_.reset();
    if (kind == OperationKind::Extract && (code == seedarc::ErrorCode::integrity_error ||
                                           code == seedarc::ErrorCode::malformed_archive)) {
        forgetPassword(); // a wrong one may show only as damaged data
    }
    const QString what = kind == OperationKind::Extract ? QStringLiteral("没有解压")
                         : kind == OperationKind::Append
                             ? (undoing_ ? QStringLiteral("没有撤销") : QStringLiteral("没有添加"))
                         : kind == OperationKind::Remove      ? QStringLiteral("没有删除")
                         : kind == OperationKind::Consolidate ? QStringLiteral("没有重新压缩")
                         : kind == OperationKind::Verify      ? QStringLiteral("压缩包有问题")
                                                              : QStringLiteral("打不开这个压缩包");
    QString why = plain               ? *plain
                  : message.isEmpty() ? title
                                      : title + QStringLiteral("\n\n") + message;
    if (inner) {
        why += QStringLiteral("\n\n也可以右键点它，选“用默认程序打开”。");
    }
    showProblem(what, why, plain ? message : QString());
}

void AppWindow::onExpansionPrompt(quint64 promptId, quint64 outputBytes, quint64 archiveBytes) {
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

void AppWindow::askPassword(OperationKind kind, bool wrong) {
    // After the runner's signal has returned: the dialog runs its own event loop.
    QTimer::singleShot(0, this, [this, kind, wrong]() {
        const QString path = kind == OperationKind::Extract ? extract_.archivePath : pendingPath_;
        if (closing_ || runner_->isRunning() || path.isEmpty()) {
            return;
        }
        std::optional<QString> typed = askArchivePassword(this, path, wrong);
        forgetPassword();
        if (!typed || closing_ || runner_->isRunning()) {
            if (typed) {
                typed->fill(QChar(u'\0'));
            }
            pendingPath_.clear();
            abandonInner();
            return;
        }
        password_ = std::move(typed);
        passwordPath_ = path;
        if (kind == OperationKind::Extract) {
            startExtract();
        } else {
            inspect(path, pendingEncoding_);
        }
    });
}

void AppWindow::forgetPassword() {
    for (std::optional<QString> *password : {&password_, &extract_.password}) {
        if (*password) {
            (*password)->fill(QChar(u'\0'));
            password->reset();
        }
    }
    passwordPath_.clear();
}

void AppWindow::showProblem(const QString &what, const QString &why, const QString &details) {
    auto *box = new QMessageBox(QMessageBox::Warning, what, why, QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    QPushButton *ok = box->addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    addDetails(box, details);
    styleThemedMessageBox(box, ok);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    box->open();
}

void AppWindow::showNotes(const QStringList &notes) {
    auto *box = new QMessageBox(QMessageBox::Information, QStringLiteral("已解压，有几点要说明"),
                                notes.first(std::min<qsizetype>(notes.size(), 5)).join(u'\n'),
                                QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    if (notes.size() > 5) {
        addDetails(box, notes.join(u'\n'));
    }
    QPushButton *ok = box->addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    styleThemedMessageBox(box, ok);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    box->open();
}

} // namespace seedarc::gui
