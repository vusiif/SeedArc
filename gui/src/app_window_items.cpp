// SPDX-License-Identifier: GPL-3.0-or-later
// AppWindow: single files of the open archive, to look at, to open or to drag out.
#include "app_window.hpp"

#include "archive_view.hpp"
#include "drag_out.hpp"
#include "item_fetcher.hpp"
#include "path_utils.hpp"
#include "preview_pane.hpp"
#include "take_out.hpp"
#include "task_banner.hpp"
#include "thumbnail_loader.hpp"
#include "ui_helpers.hpp"

#include <QApplication>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>

#include <chrono>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <shlwapi.h>
#include <windows.h>
#endif

namespace seedarc::gui {

namespace {

constexpr std::size_t kDeepest = 8; // archives inside one another

// Opening it would run it, or hand it to something that does what it says.
bool runsCode(const QString &path) {
    QString name = path.section(QLatin1Char('/'), -1);
    while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        name.chop(1); // as Windows reads it
    }
    const QString ext = QLatin1Char('.') + QFileInfo(name).suffix().toLower();
    // What Windows' own list lacks or may lack.
    static const QStringList more{".exe",          ".com",
                                  ".bat",          ".cmd",
                                  ".ps1",          ".psm1",
                                  ".vbs",          ".vbe",
                                  ".js",           ".jse",
                                  ".wsf",          ".wsh",
                                  ".msi",          ".msp",
                                  ".msix",         ".appx",
                                  ".scr",          ".cpl",
                                  ".pif",          ".lnk",
                                  ".url",          ".hta",
                                  ".reg",          ".jar",
                                  ".py",           ".pyw",
                                  ".pyz",          ".sh",
                                  ".rb",           ".pl",
                                  ".ahk",          ".chm",
                                  ".iso",          ".img",
                                  ".vhd",          ".vhdx",
                                  ".docm",         ".xlsm",
                                  ".pptm",         ".dll",
                                  ".inf",          ".msc",
                                  ".gadget",       ".application",
                                  ".appinstaller", ".settingcontent-ms",
                                  ".library-ms",   ".search-ms",
                                  ".scf",          ".nu"};
    if (more.contains(ext)) {
        return true;
    }
#ifdef _WIN32
    return AssocIsDangerous(reinterpret_cast<const wchar_t *>(ext.utf16())) != FALSE;
#else
    return false;
#endif
}

} // namespace

// ---- one file: looking at it, opening it --------------------------------------------------------

void AppWindow::openItem(const QString &path) {
    if (!hasArchiveName(path)) {
        openOutside(path);
    } else if (closing_ || runner_->isRunning() || archivePath_.isEmpty()) {
        return;
    } else if (outer_.size() >= kDeepest) {
        showProblem(QStringLiteral("压缩包套得太深"),
                    QStringLiteral("已经进到第 %1 层里面了。可以先把它解压出来，再打开。")
                        .arg(outer_.size()));
    } else {
        takeOutAndOpen(path, true);
    }
}

void AppWindow::openOutside(const QString &path) {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty()) {
        return;
    }
    if (!runsCode(path)) {
        takeOutAndOpen(path, false);
        return;
    }
    auto *box = new QMessageBox(
        QMessageBox::Warning, QStringLiteral("要运行它吗？"),
        QStringLiteral("“%1”是程序或脚本，打开就会运行。\n只在信得过它的来源时打开。")
            .arg(path.section(QLatin1Char('/'), -1)),
        QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    QPushButton *run = box->addButton(QStringLiteral("仍然打开"), QMessageBox::DestructiveRole);
    QPushButton *leave = box->addButton(QStringLiteral("不打开"), QMessageBox::RejectRole);
    box->setDefaultButton(leave);
    box->setEscapeButton(leave);
    styleThemedMessageBox(box, nullptr, run);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(box, &QMessageBox::finished, this, [this, box, run, path, archive = archivePath_]() {
        if (box->clickedButton() == run && archive == archivePath_ && !closing_ &&
            !runner_->isRunning()) {
            takeOutAndOpen(path, false);
        }
    });
    box->open();
}

FetchRequest AppWindow::fetchRequest(const QString &path) const {
    FetchRequest request;
    request.item = path;
    request.runtime = settings_.runtime;
    if (foreign_) {
        request.foreign = true;
        request.password = password_;
        request.nameEncoding = nameEncoding_;
    }
    return request;
}

void AppWindow::takeOutAndOpen(const QString &path, bool inside) {
    FetchRequest request = fetchRequest(path);
    request.keep = !inside;
    openInside_ = inside;
    dragShown_ = false;
    previewId_ = 0; // replaced; the pane's wish stays and is served afterwards
    openPath_ = path;
    openId_ = fetcher_->fetch(std::move(request));
    if (openId_ != 0) {
        banner_->startTask(QStringLiteral("正在取出 ") + path.section(QLatin1Char('/'), -1));
    }
}

void AppWindow::stopOpening(bool resumePreview) {
    if (std::exchange(openId_, 0) != 0) {
        fetcher_->cancel();
        banner_->endTask();
        if (resumePreview) {
            fetchPreview();
        }
    }
}

void AppWindow::fetchPreview() {
    if (previewPath_.isEmpty() || openId_ != 0 || closing_ || runner_->isRunning() ||
        archivePath_.isEmpty()) {
        return;
    }
    FetchRequest request = fetchRequest(previewPath_);
    request.prepare = [kind = previewKind(previewPath_)](const QString &file) {
        return QVariant::fromValue(loadPreview(file, kind));
    };
    previewId_ = fetcher_->fetch(std::move(request));
}

TakeRequest AppWindow::thumbnailSource() const {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty()) {
        return {};
    }
    const FetchRequest how = fetchRequest({});
    return {archivePath_, {}, how.runtime, how.foreign, how.password, how.nameEncoding};
}

void AppWindow::onFetched(quint64 id, const QString &localPath, const QVariant &prepared) {
    if (id == previewId_) {
        previewId_ = 0;
        archive_->preview()->showContent(std::exchange(previewPath_, {}),
                                         prepared.value<Preview>());
        return;
    }
    if (id != openId_) {
        return;
    }
    openId_ = 0;
    banner_->endTask();
    if (openInside_ && !closing_) {
        enterInner(localPath);
        return;
    }
    const QString name = openPath_.section(QLatin1Char('/'), -1);
    if (!closing_) {
        if (opener_(localPath)) {
            banner_->showResult(QStringLiteral("已打开“%1”，改动不会存回压缩包").arg(name));
        } else {
            showProblem(QStringLiteral("打不开这个文件"),
                        QStringLiteral("没有能打开“%1”的默认程序。").arg(name));
        }
    }
    fetchPreview();
}

void AppWindow::onFetchFailed(quint64 id, const QString &message, const QString &details) {
    using namespace seedarc::experimental;
    const bool wrong = message == QLatin1StringView(foreign_wrong_password);
    const bool locked = wrong || message == QLatin1StringView(foreign_password_needed);
    if (id == previewId_) {
        previewId_ = 0;
        // Looking around asks for nothing; opening the file does.
        archive_->preview()->showProblem(std::exchange(previewPath_, {}),
                                         locked ? QStringLiteral("这个文件加了密，打开时会问密码。")
                                                : message);
        return;
    }
    if (id != openId_) {
        return;
    }
    openId_ = 0;
    banner_->endTask();
    if (locked) {
        askFilePassword(wrong, [this, path = openPath_, inside = openInside_]() {
            takeOutAndOpen(path, inside);
        });
    } else if (!closing_) {
        forgetPassword(); // a wrong one may show only as damaged data
        showProblem(QStringLiteral("取不出这个文件"), message, details);
    }
    fetchPreview();
}

void AppWindow::askFilePassword(bool wrong, std::function<void()> then) {
    // After the caller's signal has returned: the dialog runs its own event loop.
    QTimer::singleShot(0, this, [this, wrong, then = std::move(then), archive = archivePath_]() {
        const auto current = [&]() {
            return !closing_ && !runner_->isRunning() && archive == archivePath_;
        };
        if (!current()) {
            return;
        }
        std::optional<QString> typed = askArchivePassword(this, archive, wrong);
        if (!typed || !current()) {
            if (typed) {
                typed->fill(QChar(u'\0'));
            }
            return;
        }
        forgetPassword();
        password_ = std::move(typed);
        passwordPath_ = archive;
        archive_->refreshPreview(); // it can be shown now
        thumbnails_->resume();
        then();
    });
}

// ---- dragging out ------------------------------------------------------------------------------

void AppWindow::dragOut() {
    const auto last = drag_.lock();
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty() || (last && last->isBusy())) {
        return;
    }
    const QStringList paths = archive_->pathsToExtract(archive_->selectedPaths());
    std::vector<SubtreeItem> items = archive_->selectedItems();
    if (const QString refusal = DragOut::refusal(items); !refusal.isEmpty()) {
        banner_->showResult(refusal);
        return;
    }
    const QString directory = fetcher_->newDirectory();
    if (directory.isEmpty()) {
        banner_->showResult(QStringLiteral("建不了临时文件夹，拖不出去"));
        return;
    }
    // From the worker into this thread. The other program may keep the drag longer than this window
    // lives, so they go by way of the application.
    const auto post = [self = QPointer<AppWindow>(this)](auto &&call) {
        QMetaObject::invokeMethod(
            qApp,
            [self, call = std::forward<decltype(call)>(call)]() {
                if (self != nullptr) {
                    call(*self);
                }
            },
            Qt::QueuedConnection);
    };
    DragOut::Callbacks callbacks;
    callbacks.started = [post]() {
        post([](AppWindow &w) {
            w.dragShown_ = !w.runner_->isRunning() && w.openId_ == 0;
            if (w.dragShown_) {
                w.banner_->startTask(QStringLiteral("正在解出拖出的文件"));
            }
        });
    };
    callbacks.progress = [post, last = std::chrono::steady_clock::time_point{}](
                             std::uint64_t done, std::uint64_t total) mutable {
        const auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::milliseconds(50)) {
            return;
        }
        last = now;
        post([done, total](AppWindow &w) {
            if (w.dragShown_) {
                w.banner_->setProgress(QString(), done, total);
            }
        });
    };
    callbacks.finished = [post, archive = archivePath_](const Taken &taken, bool cancelled) {
        post([archive, taken, cancelled](AppWindow &w) {
            w.onDragTaken(archive, taken, cancelled);
        });
    };
    const FetchRequest how = fetchRequest({});
    const auto drag = std::make_shared<DragOut>(
        TakeRequest{archivePath_, paths, how.runtime, how.foreign, how.password, how.nameEncoding},
        std::move(items), directory, std::move(callbacks));
    drag_ = drag;
    dragger_(drag);
}

void AppWindow::onDragTaken(const QString &archive, const Taken &taken, bool cancelled) {
    using namespace seedarc::experimental;
    const QString &problem = taken.problem;
    if (std::exchange(dragShown_, false)) {
        banner_->endTask();
    }
    if (closing_ || problem.isEmpty()) {
        return; // the other program shows how the copying goes
    }
    if (cancelled) {
        banner_->showResult(QStringLiteral("已取消"));
        return;
    }
    const bool wrong = problem == QLatin1StringView(foreign_wrong_password);
    if (!wrong && problem != QLatin1StringView(foreign_password_needed)) {
        showProblem(QStringLiteral("没有拖出"), problem, taken.details);
    } else if (archive == archivePath_) {
        askFilePassword(
            wrong, [this]() { banner_->showResult(QStringLiteral("密码记下了，请再拖一次")); });
    }
}

} // namespace seedarc::gui
