// SPDX-License-Identifier: GPL-3.0-or-later
// AppWindow: archives inside the open one.
#include "app_window.hpp"

#include "archive_view.hpp"
#include "drag_out.hpp"
#include "foreign_listing.hpp"
#include "home_view.hpp"
#include "item_fetcher.hpp"
#include "motion.hpp"
#include "path_utils.hpp"
#include "take_out.hpp"
#include "thumbnail_loader.hpp"

#include <QFileInfo>

#include <utility>

namespace seedarc::gui {

using seedarc::experimental::ForeignNameEncoding;

// ---- archives inside the open one --------------------------------------------------------------

void AppWindow::enterInner(const QString &localPath) {
    entering_ = Inner{localPath, fetcher_->release(localPath), openPath_, password_};
    inspect(localPath, ForeignNameEncoding::automatic);
    if (pendingPath_.isEmpty()) {
        abandonInner();
    }
}

void AppWindow::abandonInner() {
    if (!entering_) {
        return;
    }
    Inner inner = *std::exchange(entering_, std::nullopt);
    removeInner({inner.directory});
    forgetPassword();
    if (inner.outerPassword) {
        password_ = std::move(inner.outerPassword);
        passwordPath_ = archivePath_;
    }
    fetchPreview();
}

void AppWindow::settleOpened() {
    const QString path = std::exchange(pendingPath_, {});
    const bool inner = entering_ && entering_->path == path;
    const bool other = !inner && path != archivePath_;
    if (inner) {
        outer_.push_back(Outer{archivePath_, innerDirectory_, entering_->item, foreign_,
                               nameEncoding_, guessedEncoding_, info_, archive_->listing(),
                               std::move(entering_->outerPassword)});
        innerDirectory_ = entering_->directory;
        entering_.reset();
    }
    archivePath_ = path;
    fetcher_->setArchive(path);
    thumbnails_->forgetArchive();
    if (other) {
        dropOuter();
    }
    showOuterNames();
    if (outer_.empty()) {
        home_->setRecent(store_.recordRecentArchive(path));
    }
}

void AppWindow::leaveTo(std::size_t level) {
    if (closing_ || runner_->isRunning() || level >= outer_.size()) {
        return;
    }
    previewPath_.clear();
    stopOpening(false);
    if (std::exchange(previewId_, 0) != 0) {
        fetcher_->cancel();
    }
    forgetPassword();
    QStringList directories{innerDirectory_};
    for (std::size_t i = level + 1; i < outer_.size(); ++i) {
        directories += outer_[i].directory;
        wipePassword(outer_[i].password);
    }
    Outer to = std::move(outer_[level]);
    outer_.erase(outer_.begin() + static_cast<std::ptrdiff_t>(level), outer_.end());
    archivePath_ = to.path;
    innerDirectory_ = to.directory;
    foreign_ = to.foreign;
    nameEncoding_ = to.nameEncoding;
    guessedEncoding_ = to.guessedEncoding;
    info_ = std::move(to.info);
    if (to.password) {
        password_ = std::move(to.password);
        passwordPath_ = archivePath_;
    }
    fetcher_->setArchive(archivePath_);
    thumbnails_->forgetArchive();
    crossfade(archive_, archive_->rect(), [&]() {
        showOuterNames();
        if (foreign_) {
            ForeignView view;
            view.listing = std::move(to.listing);
            archive_->showForeign(archivePath_, view, guessedEncoding_, nameEncoding_);
        } else {
            archive_->showArchive(archivePath_, std::move(to.listing));
            archive_->setUndoable(undo_ && undo_->archive == archivePath_);
        }
        archive_->showItem(to.item);
    });
    removeInner(directories);
}

void AppWindow::dropOuter() {
    QStringList directories{std::exchange(innerDirectory_, {})};
    for (Outer &outer : outer_) {
        directories += outer.directory;
        wipePassword(outer.password);
    }
    outer_.clear();
    showOuterNames();
    removeInner(directories);
}

void AppWindow::showOuterNames() {
    QStringList names;
    for (const Outer &outer : outer_) {
        names += QFileInfo(outer.path).fileName();
    }
    archive_->setOuter(names, outer_.empty() ? QString() : outer_.front().path);
}

void AppWindow::removeInner(const QStringList &directories) {
    if (const auto drag = drag_.lock(); drag && drag->isBusy()) {
        return; // it may come from there; they go with the window
    }
    for (const QString &directory : directories) {
        if (!directory.isEmpty()) {
            (void)removeTree(directory);
        }
    }
}

QString AppWindow::placeBeside() const {
    return extractOutputPlace(outer_.empty() ? archivePath_ : outer_.front().path).directory;
}

} // namespace seedarc::gui
