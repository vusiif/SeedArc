// SPDX-License-Identifier: GPL-3.0-or-later
#include "app_window.hpp"

#include "archive_view.hpp"
#include "foreign_listing.hpp"
#include "home_view.hpp"
#include "path_utils.hpp"
#include "quick_window.hpp"
#include "settings_page.hpp"
#include "task_banner.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyleHints>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace seedarc::gui {

namespace {

using seedarc::experimental::ForeignNameEncoding;

constexpr int kMaxRenames = 100;
constexpr std::size_t kShownSkipped = 50;

bool looksLikeArchive(const QString &path) {
    const QFileInfo info(path);
    const QString name = info.fileName();
    return info.isFile() && (stripArchiveExtension(name) != name ||
                             name.endsWith(QStringLiteral(".rar"), Qt::CaseInsensitive));
}

QStringList localPaths(const QMimeData *mime) {
    QStringList paths;
    for (const QUrl &url : mime->urls()) {
        if (url.isLocalFile()) {
            paths += url.toLocalFile();
        }
    }
    return paths;
}

} // namespace

AppWindow::AppWindow(const SettingsStore &store, std::optional<bool> darkOverride, QWidget *parent)
    : FramelessWindow(parent), store_(store), settings_(store.load()), darkOverride_(darkOverride),
      runner_(new OperationRunner(this)) {
    setObjectName(QStringLiteral("AppWindow"));
    setWindowTitle(QStringLiteral("SeedArc"));
    setAcceptDrops(true);
    resize(1040, 700);
    setMinimumSize(640, 460);

    createSettingsMenu();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    stack_ = new QStackedWidget(this);
    home_ = new HomeView(settingsMenu_, stack_);
    archive_ = new ArchiveView(stack_);
    stack_->addWidget(home_);
    stack_->addWidget(archive_);
    layout->addWidget(stack_);
    banner_ = new TaskBanner(this);

    connectViews();
    connectRunner();
    home_->setRecent(store_.loadRecentArchives());
    archive_->setUtcTimes(settings_.appearance.utcTimes);
    applyAppearance();
    home_->setFocus(); // no button is outlined before a key is pressed
}

void AppWindow::createSettingsMenu() {
    settingsMenu_ = new QMenu(this);
    auto *group = new QActionGroup(this);
    const auto add = [this, group](const QString &name, bool follow, bool dark) {
        QAction *action = settingsMenu_->addAction(
            name, this, [this, follow, dark]() { saveAppearance(follow, dark); });
        action->setCheckable(true);
        group->addAction(action);
        return action;
    };
    followSystemAction_ = add(QStringLiteral("外观跟随系统"), true, settings_.appearance.darkMode);
    lightAction_ = add(QStringLiteral("浅色"), false, false);
    darkAction_ = add(QStringLiteral("深色"), false, true);
    settingsMenu_->addSeparator();
    settingsMenu_->addAction(QStringLiteral("所有设置…"), this, &AppWindow::showAllSettings);
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            &AppWindow::applyAppearance);
}

void AppWindow::connectViews() {
    connect(home_, &HomeView::openRequested, this, &AppWindow::chooseArchive);
    connect(home_, &HomeView::compressFilesRequested, this, &AppWindow::chooseFilesToCompress);
    connect(home_, &HomeView::compressFolderRequested, this, &AppWindow::chooseFolderToCompress);
    connect(home_, &HomeView::recentChosen, this, &AppWindow::openArchive);

    connect(archive_, &ArchiveView::homeRequested, this, &AppWindow::showHome);
    connect(archive_, &ArchiveView::extractRequested, this,
            [this](const QStringList &paths) { extract(paths); });
    connect(archive_, &ArchiveView::extractToRequested, this, [this](const QStringList &paths) {
        const QString directory = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择位置，会在里面新建一个文件夹"),
            QFileInfo(archivePath_).path());
        if (!directory.isEmpty()) {
            extract(paths, directory);
        }
    });
    connect(archive_, &ArchiveView::verifyRequested, this, &AppWindow::verify);
    connect(archive_, &ArchiveView::infoRequested, this, [this]() {
        auto *dialog = new ArchiveInfoDialog(archivePath_, info_, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose, true);
        dialog->open();
    });
    connect(archive_, &ArchiveView::nameEncodingChosen, this,
            [this](ForeignNameEncoding encoding) { inspect(archivePath_, encoding); });
    connect(banner_, &TaskBanner::cancelRequested, this, [this]() {
        if (expansionBox_ != nullptr) {
            expansionBox_->close();
        }
        runner_->cancel();
    });
}

void AppWindow::connectRunner() {
    connect(runner_, &OperationRunner::runningChanged, this, &AppWindow::onRunningChanged);
    connect(runner_, &OperationRunner::progressChanged, this,
            [this](seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total) {
                banner_->setProgress(progressPhaseText(phase, runner_->currentOperation()), done,
                                     total);
            });
    connect(runner_, &OperationRunner::expansionConfirmationRequired, this,
            &AppWindow::onExpansionPrompt);
    connect(runner_, &OperationRunner::operationFailed, this, &AppWindow::onFailed);
    connect(runner_, &OperationRunner::operationCancelled, this, [this](OperationKind kind) {
        pendingPath_.clear();
        if (!closing_) {
            banner_->showResult(kind == OperationKind::Extract
                                    ? QStringLiteral("已取消，没有留下文件")
                                    : QStringLiteral("已取消"));
        }
    });

    connect(runner_, &OperationRunner::inspectFinished, this,
            [this](const seedarc::experimental::ArchiveDescription &description,
                   const seedarc::experimental::ArchiveListing &listing) {
                archivePath_ = std::exchange(pendingPath_, {});
                foreign_ = false;
                info_ = archiveInfo(description);
                forgetPassword();
                archive_->showArchive(archivePath_, listing);
                stack_->setCurrentWidget(archive_);
                home_->setRecent(store_.recordRecentArchive(archivePath_));
            });
    connect(runner_, &OperationRunner::foreignInspectFinished, this,
            [this](const seedarc::experimental::ForeignListing &listing, quint64 archiveBytes) {
                archivePath_ = std::exchange(pendingPath_, {});
                foreign_ = true;
                nameEncoding_ = pendingEncoding_;
                const ForeignView view = foreignView(listing);
                info_ = foreignArchiveInfo(listing.layers, view, archiveBytes);
                archive_->showForeign(archivePath_, view, listing.legacy_names, nameEncoding_);
                stack_->setCurrentWidget(archive_);
                home_->setRecent(store_.recordRecentArchive(archivePath_));
            });
    connect(runner_, &OperationRunner::extractFinished, this,
            [this](const seedarc::experimental::ExtractSummary &summary) {
                onExtracted(summary.files, {});
            });
    connect(runner_, &OperationRunner::foreignExtractFinished, this,
            [this](const seedarc::experimental::ForeignExtractSummary &summary) {
                QStringList notes;
                for (std::size_t i = 0; i < std::min(summary.skipped.size(), kShownSkipped); ++i) {
                    notes += QStringLiteral("没有解出（链接或特殊项）：") +
                             fromArchivePath(summary.skipped[i].path);
                }
                if (summary.skipped.size() > kShownSkipped) {
                    notes += QStringLiteral("另有 %1 个链接或特殊项没有解出")
                                 .arg(summary.skipped.size() - kShownSkipped);
                }
                for (const auto &warning : summary.warnings) {
                    notes += fromArchivePath(warning);
                }
                onExtracted(summary.files, notes);
            });
    connect(runner_, &OperationRunner::verifyFinished, this,
            [this](const seedarc::experimental::VerifySummary &summary) {
                banner_->showResult(
                    QStringLiteral("压缩包完好，%1 个文件都检查过了").arg(summary.files));
            });
}

// ---- appearance and settings ------------------------------------------------------------------

void AppWindow::applyAppearance() {
    const AppearanceConfig &look = settings_.appearance;
    const bool system = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    const bool dark = darkOverride_.value_or(look.followSystem ? system : look.darkMode);
    (look.followSystem ? followSystemAction_
     : look.darkMode   ? darkAction_
                       : lightAction_)
        ->setChecked(true);
    applyAppTheme(*qApp, dark);
    applyFrameTheme();
    home_->applyColors();
    archive_->applyColors();
}

void AppWindow::saveAppearance(bool followSystem, bool dark) {
    darkOverride_.reset();
    settings_.appearance.followSystem = followSystem;
    settings_.appearance.darkMode = dark;
    store_.save(settings_);
    applyAppearance();
}

void AppWindow::applySettings(const AppSettings &settings) {
    const AppearanceConfig before = settings_.appearance;
    settings_ = settings;
    if (settings_.appearance.darkMode != before.darkMode) {
        settings_.appearance.followSystem = false; // light or dark was picked on the page
        darkOverride_.reset();
    }
    store_.save(settings_);
    archive_->setUtcTimes(settings_.appearance.utcTimes);
    if (settings_.appearance != before) {
        applyAppearance();
    }
}

// The old settings page in a window of its own, until the new settings dialog replaces it.
void AppWindow::showAllSettings() {
    if (settingsDialog_ != nullptr) {
        settingsDialog_->raise();
        settingsDialog_->activateWindow();
        return;
    }
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    dialog->setWindowModality(Qt::WindowModal); // the menu here changes settings as well
    dialog->setWindowTitle(QStringLiteral("设置"));
    dialog->resize(1080, 680);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *page = new SettingsPage(dialog);
    page->setSettings(settings_);
    page->applyThemeColors(activeThemeTokens());
    page->setControlsEnabled(!runner_->isRunning());
    layout->addWidget(page);
    connect(runner_, &OperationRunner::runningChanged, page,
            [page](bool running) { page->setControlsEnabled(!running); });
    connect(page, &SettingsPage::backToPackRequested, dialog, &QDialog::close);
    connect(page, &SettingsPage::settingsChanged, this, [this, page](const AppSettings &settings) {
        applySettings(settings);
        page->applyThemeColors(activeThemeTokens());
    });
    connect(page, &SettingsPage::resetToFactoryRequested, dialog, [this, dialog, page]() {
        QMessageBox box(QMessageBox::Question, QStringLiteral("恢复默认设置"),
                        QStringLiteral("所有设置都会恢复成默认值，最近打开的记录也会清空。"),
                        QMessageBox::NoButton, dialog);
        QPushButton *reset =
            box.addButton(QStringLiteral("恢复默认"), QMessageBox::DestructiveRole);
        QPushButton *keep = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.setDefaultButton(keep);
        box.setEscapeButton(keep);
        styleThemedMessageBox(&box, nullptr, reset);
        box.exec();
        if (box.clickedButton() != reset || runner_->isRunning()) {
            return;
        }
        store_.resetToFactory();
        settings_ = SettingsStore::factoryDefaults();
        darkOverride_.reset();
        page->setSettings(settings_);
        home_->setRecent({});
        archive_->setUtcTimes(settings_.appearance.utcTimes);
        applyAppearance();
        page->applyThemeColors(activeThemeTokens());
    });
    settingsDialog_ = dialog;
    dialog->show();
}

// ---- opening and compressing ------------------------------------------------------------------

void AppWindow::showHome() {
    if (runner_->isRunning()) {
        return;
    }
    forgetPassword();
    nameEncoding_ = ForeignNameEncoding::automatic;
    archivePath_.clear();
    archive_->clear();
    home_->setRecent(store_.loadRecentArchives());
    stack_->setCurrentWidget(home_);
    home_->setFocus();
}

void AppWindow::openArchive(const QString &path) {
    if (closing_ || runner_->isRunning() || path.trimmed().isEmpty()) {
        return;
    }
    inspect(QDir::fromNativeSeparators(path), ForeignNameEncoding::automatic);
}

void AppWindow::inspect(const QString &path, ForeignNameEncoding encoding) {
    if (!normalizedArchivePathsEqual(path, passwordPath_)) {
        forgetPassword();
    }
    pendingPath_ = path;
    pendingEncoding_ = encoding;
    if (!runner_->startInspect(path, password_, encoding)) {
        pendingPath_.clear();
    }
}

void AppWindow::chooseArchive() {
    if (runner_->isRunning()) {
        return;
    }
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("打开压缩包"), QString(),
        QStringLiteral("压缩包 (*.sarc *.zip *.7z *.rar *.tar *.gz *.tgz *.bz2 *.tbz *.tbz2 *.xz "
                       "*.txz *.zst *.tzst);;所有文件 (*)"));
    if (!path.isEmpty()) {
        openArchive(path);
    }
}

void AppWindow::chooseFilesToCompress() {
    compress(QFileDialog::getOpenFileNames(this, QStringLiteral("选择要压缩的文件")));
}

void AppWindow::chooseFolderToCompress() {
    const QString folder =
        QFileDialog::getExistingDirectory(this, QStringLiteral("选择要压缩的文件夹"));
    if (!folder.isEmpty()) {
        compress({folder});
    }
}

void AppWindow::compress(const QStringList &paths) {
    if (paths.isEmpty() || closing_) {
        return;
    }
    // The window behind the right-click command: it asks for name, format and level, compresses
    // on its own and closes itself, while this one stays usable.
    auto *window = new QuickWindow(ShellAction::CompressDialog, paths, settings_, store_);
    window->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(window, &QObject::destroyed, this,
            [this]() { home_->setRecent(store_.loadRecentArchives()); });
    window->show();
    window->raise();
    window->activateWindow();
    window->start();
}

void AppWindow::takeDropped(const QStringList &paths) {
    if (paths.size() == 1 && looksLikeArchive(paths.first())) {
        openArchive(paths.first());
    } else {
        compress(paths);
    }
}

void AppWindow::dragEnterEvent(QDragEnterEvent *event) {
    if (!closing_ && !runner_->isRunning() && !localPaths(event->mimeData()).isEmpty()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
        home_->setDropHighlight(true);
    }
}

void AppWindow::dragLeaveEvent(QDragLeaveEvent *event) {
    home_->setDropHighlight(false);
    QWidget::dragLeaveEvent(event);
}

void AppWindow::dropEvent(QDropEvent *event) {
    home_->setDropHighlight(false);
    const QStringList paths = localPaths(event->mimeData());
    event->setDropAction(Qt::CopyAction);
    event->accept();
    // After the drop has returned: the program dragged from waits for it.
    QTimer::singleShot(0, this, [this, paths]() { takeDropped(paths); });
}

// ---- extracting and testing -------------------------------------------------------------------

void AppWindow::extract(const QStringList &paths, const QString &directory) {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty()) {
        return;
    }
    extractPlace_ = extractOutputPlace(archivePath_);
    if (!directory.isEmpty()) {
        extractPlace_.directory = directory;
    }
    renames_ = 0;
    extract_ = {};
    extract_.archivePath = archivePath_;
    extract_.runtime = settings_.runtime;
    extract_.foreign = foreign_;
    if (foreign_) {
        extract_.nameEncoding = nameEncoding_; // extracted whole: no selection
    } else {
        extract_.selectedArchivePaths = paths;
    }
    extract_.targetDir = freeOutputPath(extractPlace_, QString());
    if (extract_.targetDir.isEmpty()) {
        showProblem(QStringLiteral("没有解压"),
                    QStringLiteral("同名的文件夹太多，找不到可用的新名字。请换一个位置。"));
        return;
    }
    startExtract();
}

void AppWindow::startExtract() {
    if (foreign_) {
        extract_.password = password_;
    }
    (void)runner_->startExtract(extract_);
}

void AppWindow::onExtracted(quint64 files, const QStringList &notes) {
    const QString folder = extract_.targetDir;
    QString text =
        QStringLiteral("%1 个文件已解压到“%2”").arg(files).arg(QFileInfo(folder).fileName());
    if (!notes.isEmpty()) {
        text += QStringLiteral("，有 %1 条说明").arg(notes.size());
        showNotes(notes);
    }
    banner_->showResult(text, QStringLiteral("打开文件夹"),
                        [folder]() { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); });
}

void AppWindow::verify() {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty()) {
        return;
    }
    VerifyRequest request;
    request.archivePath = archivePath_;
    request.runtime = settings_.runtime;
    (void)runner_->startVerify(request);
}

void AppWindow::onRunningChanged(bool running) {
    archive_->setRunning(running);
    if (running) {
        const QString file =
            QFileInfo(pendingPath_.isEmpty() ? archivePath_ : pendingPath_).fileName();
        const OperationKind kind = runner_->currentOperation();
        banner_->startTask((kind == OperationKind::Extract  ? QStringLiteral("正在解压 ")
                            : kind == OperationKind::Verify ? QStringLiteral("正在测试 ")
                                                            : QStringLiteral("正在打开 ")) +
                           file);
        return;
    }
    banner_->endTask();
    if (expansionBox_ != nullptr) {
        expansionBox_->close();
    }
    if (closing_) {
        QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
    }
}

void AppWindow::onFailed(OperationKind kind, seedarc::ErrorCode code, const QString &title,
                         const QString &message) {
    if (closing_) {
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
    pendingPath_.clear();
    const QString what = kind == OperationKind::Extract  ? QStringLiteral("没有解压")
                         : kind == OperationKind::Verify ? QStringLiteral("压缩包有问题")
                                                         : QStringLiteral("打不开这个压缩包");
    showProblem(what, message.isEmpty() ? title : title + QStringLiteral("\n\n") + message);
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

void AppWindow::showProblem(const QString &what, const QString &why) {
    auto *box = new QMessageBox(QMessageBox::Warning, what, why, QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    QPushButton *ok = box->addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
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
        box->setDetailedText(notes.join(u'\n'));
    }
    QPushButton *ok = box->addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    styleThemedMessageBox(box, ok);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    box->open();
}

// ---- window -----------------------------------------------------------------------------------

void AppWindow::resizeEvent(QResizeEvent *event) {
    FramelessWindow::resizeEvent(event);
    banner_->place();
}

void AppWindow::closeEvent(QCloseEvent *event) {
    if (!runner_->isRunning()) {
        forgetPassword();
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
    auto *box =
        new QMessageBox(QMessageBox::Question, QStringLiteral("还没有做完"),
                        QStringLiteral("现在退出会取消正在进行的操作，已写出的部分会清理掉。"),
                        QMessageBox::NoButton, this);
    QPushButton *quit = box->addButton(QStringLiteral("取消并退出"), QMessageBox::DestructiveRole);
    QPushButton *stay = box->addButton(QStringLiteral("继续做完"), QMessageBox::RejectRole);
    box->setDefaultButton(stay);
    box->setEscapeButton(stay);
    styleThemedMessageBox(box, nullptr, quit);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    closeBox_ = box;
    connect(box, &QMessageBox::finished, this, [this, box, quit]() {
        if (box->clickedButton() != quit) {
            return;
        }
        closing_ = true;
        if (!runner_->isRunning()) { // it ended while the question stood
            QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
            return;
        }
        if (expansionBox_ != nullptr) {
            expansionBox_->close();
        }
        runner_->cancel();
    });
    box->open();
}

} // namespace seedarc::gui
