// SPDX-License-Identifier: GPL-3.0-or-later
#include "app_window.hpp"

#include "archive_view.hpp"
#include "compress_dialog.hpp"
#include "drag_out.hpp"
#include "foreign_listing.hpp"
#include "home_view.hpp"
#include "item_fetcher.hpp"
#include "merge_window.hpp"
#include "motion.hpp"
#include "path_utils.hpp"
#include "preview_pane.hpp"
#include "settings_dialog.hpp"
#include "split_window.hpp"
#include "take_out.hpp"
#include "task_banner.hpp"
#include "theme.hpp"
#include "thumbnail_loader.hpp"
#include "ui_helpers.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyleHints>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace seedarc::gui {

namespace {

using seedarc::experimental::ForeignNameEncoding;

constexpr std::size_t kShownSkipped = 50;

// The picture under the pointer: the kind of thing and its name, or how many there are.
QImage dragImage(const QStringList &paths, bool folder, qreal ratio) {
    constexpr int pad = 10;
    constexpr int icon = 18;
    constexpr int widest = 240;
    const ThemeTokens &tokens = activeThemeTokens();
    const QFontMetrics metrics(uiFont());
    const QString text = paths.size() == 1
                             ? metrics.elidedText(paths.first().section(QLatin1Char('/'), -1),
                                                  Qt::ElideMiddle, widest)
                             : QStringLiteral("%1 项").arg(paths.size());
    const QSize size(3 * pad + icon + metrics.horizontalAdvance(text), metrics.height() + 2 * pad);
    QImage image(size * ratio, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(tokens.accentFg);
    painter.setBrush(tokens.bgSelected);
    painter.drawRoundedRect(QRectF(QPointF(), size).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
    makeIcon(folder ? IconKind::Folder : fileIcon(paths.first()),
             folder ? folderIconColor(tokens) : tokens.iconMuted, icon)
        .paint(&painter, QRect(pad, (size.height() - icon) / 2, icon, icon));
    painter.setFont(uiFont());
    painter.setPen(tokens.text);
    painter.drawText(QRect(2 * pad + icon, 0, size.width(), size.height()),
                     static_cast<int>(Qt::AlignVCenter) | Qt::TextSingleLine, text);
    return image;
}

// Without the words of the format, unlike progressPhaseText.
QString phaseText(seedarc::experimental::ProgressPhase phase, OperationKind kind) {
    using seedarc::experimental::ProgressPhase;
    if (kind == OperationKind::Remove) {
        switch (phase) {
        case ProgressPhase::preparing:
            return QStringLiteral("准备中…");
        case ProgressPhase::decoding:
            return QStringLiteral("核对留下的文件…");
        case ProgressPhase::encoding:
            return QStringLiteral("重新压缩留下的文件…");
        case ProgressPhase::checking:
            return QStringLiteral("检查新的压缩包…");
        }
    }
    if (kind == OperationKind::Consolidate) {
        switch (phase) {
        case ProgressPhase::preparing:
            return QStringLiteral("先全部解开…");
        case ProgressPhase::decoding:
            return QStringLiteral("解开并核对…");
        case ProgressPhase::encoding:
            return QStringLiteral("重新压缩…");
        case ProgressPhase::checking:
            return QStringLiteral("检查新的压缩包…");
        }
    }
    return progressPhaseText(phase, kind);
}

} // namespace

AppWindow::AppWindow(const SettingsStore &store, std::optional<bool> darkOverride, QWidget *parent)
    : FramelessWindow(parent), store_(store), settings_(store.load()), darkOverride_(darkOverride),
      runner_(new OperationRunner(this)), fetcher_(new ItemFetcher(this)),
      opener_(
          [](const QString &file) { return QDesktopServices::openUrl(QUrl::fromLocalFile(file)); }),
      dragger_([this](const std::shared_ptr<DragOut> &drag) {
          const QStringList paths = archive_->selectedPaths();
          const qreal ratio = devicePixelRatioF();
          (void)runDrag(drag, winId(), dragImage(paths, drag->items().front().folder, ratio),
                        QPoint(-8, -8) * ratio);
      }) {
    setObjectName(QStringLiteral("AppWindow"));
    setWindowTitle(QStringLiteral("SeedArc"));
    setAcceptDrops(true);
    resize(1040, 700);
    setMinimumSize(640, 460);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    stack_ = new QStackedWidget(this);
    home_ = new HomeView(stack_);
    archive_ = new ArchiveView(stack_);
    stack_->addWidget(home_);
    stack_->addWidget(archive_);
    layout->addWidget(stack_);
    dropHint_ = new QLabel(this);
    dropHint_->setObjectName(QStringLiteral("DropHint"));
    dropHint_->setTextFormat(Qt::PlainText);
    dropHint_->setAlignment(Qt::AlignCenter);
    dropHint_->setWordWrap(true);
    dropHint_->hide();
    banner_ = new TaskBanner(this);

    connectViews();
    connectRunner();
    connectFetcher();
    archive_->setPreviewShown(settings_.appearance.previewPane);
    archive_->setFileView(settings_.appearance.fileView);
    archive_->setHistoryShown(settings_.appearance.history);
    home_->setRecent(store_.loadRecentArchives());
    archive_->setUtcTimes(settings_.appearance.utcTimes);
    applyAppearance();
    home_->setFocus(); // no button is outlined before a key is pressed
}

AppWindow::~AppWindow() {
    if (const auto drag = drag_.lock()) {
        drag->close(); // its files go with the fetcher's directory
    }
    delete thumbnails_; // it works in that directory too
}

void AppWindow::connectViews() {
    connect(home_, &HomeView::openRequested, this, &AppWindow::chooseArchive);
    connect(home_, &HomeView::compressFilesRequested, this, &AppWindow::chooseFilesToCompress);
    connect(home_, &HomeView::compressFolderRequested, this, &AppWindow::chooseFolderToCompress);
    connect(home_, &HomeView::mergeRequested, this, &AppWindow::showMerge);
    connect(home_, &HomeView::recentChosen, this, &AppWindow::openArchive);
    connect(home_, &HomeView::clearRecentRequested, this, [this]() {
        store_.clearRecentArchives();
        showRecent();
        home_->setFocus();
    });
    connect(home_, &HomeView::settingsRequested, this, &AppWindow::showSettings);
    connect(archive_, &ArchiveView::settingsRequested, this, &AppWindow::showSettings);
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            &AppWindow::applyAppearance);

    connect(archive_, &ArchiveView::homeRequested, this, &AppWindow::showHome);
    connect(archive_, &ArchiveView::extractRequested, this,
            [this](const QStringList &paths) { extract(paths); });
    connect(archive_, &ArchiveView::extractToRequested, this, [this](const QStringList &paths) {
        const QString directory = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择位置，会在里面新建一个文件夹"), placeBeside());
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
    connect(archive_, &ArchiveView::consolidateRequested, this, &AppWindow::recompress);
    connect(archive_, &ArchiveView::spliceRequested, this, &AppWindow::showMerge);
    connect(archive_, &ArchiveView::splitRequested, this, &AppWindow::showSplit);
    connect(archive_, &ArchiveView::nameEncodingChosen, this,
            [this](ForeignNameEncoding encoding) { inspect(archivePath_, encoding); });
    banner_->setDetailsShown(store_.loadProgressDetails());
    connect(banner_, &TaskBanner::detailsToggled, this,
            [this](bool shown) { store_.recordProgressDetails(shown); });
    connect(banner_, &TaskBanner::cancelRequested, this, [this]() {
        if (expansionBox_ != nullptr) {
            expansionBox_->close();
        }
        if (openId_ != 0 && !runner_->isRunning()) {
            stopOpening();
            banner_->showResult(QStringLiteral("已取消"));
            return;
        }
        if (const auto drag = drag_.lock(); dragShown_ && drag && !runner_->isRunning()) {
            drag->cancel();
            return;
        }
        runner_->cancel();
    });
    connect(archive_, &ArchiveView::openRequested, this, &AppWindow::openItem);
    connect(archive_, &ArchiveView::openOutsideRequested, this, &AppWindow::openOutside);
    connect(archive_, &ArchiveView::outerRequested, this,
            [this](int level) { leaveTo(static_cast<std::size_t>(level)); });
    connect(archive_, &ArchiveView::dragRequested, this, &AppWindow::dragOut);
    connect(archive_, &ArchiveView::addFilesRequested, this, [this]() {
        const QString into = archive_->currentFolder();
        const QStringList files =
            QFileDialog::getOpenFileNames(this, QStringLiteral("选择要添加的文件"));
        if (!files.isEmpty()) {
            addToOpen(files, into);
        }
    });
    connect(archive_, &ArchiveView::addFolderRequested, this, [this]() {
        const QString into = archive_->currentFolder();
        const QString folder =
            QFileDialog::getExistingDirectory(this, QStringLiteral("选择要添加的文件夹"));
        if (!folder.isEmpty()) {
            addToOpen({folder}, into);
        }
    });
    connect(archive_, &ArchiveView::undoRequested, this, &AppWindow::undoLastChange);
    connect(archive_, &ArchiveView::removeRequested, this, &AppWindow::removeFromOpen);
    connect(archive_, &ArchiveView::previewToggled, this, [this](bool shown) {
        settings_.appearance.previewPane = shown;
        store_.save(settings_);
    });
    connect(archive_, &ArchiveView::historyToggled, this, [this](bool shown) {
        settings_.appearance.history = shown;
        store_.save(settings_);
    });
    connect(archive_, &ArchiveView::fileViewChosen, this, [this](FileView view) {
        settings_.appearance.fileView = view;
        store_.save(settings_);
    });
}

void AppWindow::connectFetcher() {
    thumbnails_ = new ThumbnailLoader([this]() { return thumbnailSource(); },
                                      [this]() { return fetcher_->newDirectory(); }, this);
    archive_->setThumbnails(thumbnails_);
    connect(archive_->preview(), &PreviewPane::contentWanted, this, [this](const QString &path) {
        previewPath_ = path;
        fetchPreview();
    });
    connect(archive_->preview(), &PreviewPane::contentDropped, this, [this]() {
        previewPath_.clear();
        if (std::exchange(previewId_, 0) != 0) {
            fetcher_->cancel();
        }
    });
    connect(fetcher_, &ItemFetcher::fetched, this, &AppWindow::onFetched);
    connect(fetcher_, &ItemFetcher::failed, this, &AppWindow::onFetchFailed);
    connect(fetcher_, &ItemFetcher::progressChanged, this,
            [this](quint64 id, quint64 done, quint64 total) {
                if (id == openId_) {
                    banner_->setProgress(QString(), done, total);
                }
            });
}

void AppWindow::connectRunner() {
    connect(runner_, &OperationRunner::runningChanged, this, &AppWindow::onRunningChanged);
    connect(runner_, &OperationRunner::progressChanged, this,
            [this](seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total) {
                banner_->setProgress(phaseText(phase, runner_->currentOperation()), done, total);
            });
    connect(runner_, &OperationRunner::progressDetailed, banner_, &TaskBanner::setDetails);
    connect(runner_, &OperationRunner::outputRenamed, this, [this](const QString &path) {
        (runner_->currentOperation() == OperationKind::Pack ? pack_.outputArchive
                                                            : extract_.targetDir) = path;
    });
    connect(runner_, &OperationRunner::expansionConfirmationRequired, this,
            &AppWindow::onExpansionPrompt);
    connect(runner_, &OperationRunner::operationFailed, this, &AppWindow::onFailed);
    connect(runner_, &OperationRunner::operationCancelled, this, [this](OperationKind kind) {
        pendingPath_.clear();
        abandonInner();
        reload_.reset();
        forgetPackPassword();
        if (!closing_) {
            banner_->showResult(kind == OperationKind::Extract || kind == OperationKind::Pack
                                    ? QStringLiteral("已取消，没有留下文件")
                                : kind == OperationKind::Append || kind == OperationKind::Remove ||
                                        kind == OperationKind::Consolidate
                                    ? QStringLiteral("已取消，压缩包没有改动")
                                    : QStringLiteral("已取消"));
        }
    });

    connect(runner_, &OperationRunner::inspectFinished, this,
            [this](const seedarc::experimental::ArchiveDescription &description,
                   const seedarc::experimental::ArchiveListing &listing) {
                settleOpened();
                foreign_ = false;
                info_ = archiveInfo(description);
                forgetPassword();
                archive_->showArchive(archivePath_, listing);
                const bool undoable = undo_ && undo_->archive == archivePath_;
                archive_->setUndoable(undoable);
                showArchiveView();
                if (const auto then = std::exchange(reload_, {})) {
                    archive_->showFolder(then->folder);
                    banner_->showResult(then->text, undoable ? QStringLiteral("撤销") : QString(),
                                        [this]() { undoLastChange(); });
                }
            });
    connect(runner_, &OperationRunner::packFinished, this,
            [this](const seedarc::experimental::PackSummary &summary) {
                onPacked(summary.input_bytes, summary.archive_bytes);
            });
    connect(runner_, &OperationRunner::foreignPackFinished, this,
            [this](const seedarc::experimental::ForeignCreateSummary &summary) {
                onPacked(summary.input_bytes, summary.archive_bytes);
            });
    connect(runner_, &OperationRunner::changeFinished, this, &AppWindow::onChanged);
    connect(runner_, &OperationRunner::changeUndone, this, [this](const ChangeOutcome &outcome) {
        undo_.reset();
        reload(
            archive_->currentFolder(),
            outcome.leftBeside.isEmpty()
                ? QStringLiteral("已撤销，刚才的改动放进了回收站")
                : QStringLiteral("已撤销，改动过的那份留在旁边，叫“%1”").arg(outcome.leftBeside));
    });
    connect(runner_, &OperationRunner::foreignInspectFinished, this,
            [this](const seedarc::experimental::ForeignListing &listing, quint64 archiveBytes) {
                settleOpened();
                foreign_ = true;
                nameEncoding_ = pendingEncoding_;
                guessedEncoding_ = listing.legacy_names;
                const ForeignView view = foreignView(listing);
                info_ = foreignArchiveInfo(listing.layers, view, archiveBytes);
                archive_->showForeign(archivePath_, view, listing.legacy_names, nameEncoding_);
                showArchiveView();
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
    const bool dark = darkOverride_.value_or(look.followSystem ? systemIsDark() : look.darkMode);
    applyAppTheme(*qApp, dark);
    applyFrameTheme();
    home_->applyColors();
    archive_->applyColors();
    if (settingsDialog_ != nullptr) {
        settingsDialog_->applyColors();
    }
    for (const auto &tool : tools_) {
        if (tool != nullptr) {
            tool->applyColors();
        }
    }
}

void AppWindow::applySettings(const AppSettings &settings) {
    const AppearanceConfig before = std::exchange(settings_, settings).appearance;
    const AppearanceConfig &now = settings_.appearance;
    store_.save(settings_);
    archive_->setUtcTimes(now.utcTimes);
    if (now.followSystem != before.followSystem || now.darkMode != before.darkMode) {
        darkOverride_.reset(); // chosen here, so it counts more than the command line
        applyAppearance();
    }
}

void AppWindow::showSettings() {
    if (settingsDialog_ != nullptr) {
        settingsDialog_->raise();
        settingsDialog_->activateWindow();
        return;
    }
    if (runner_->isRunning()) {
        return;
    }
    settingsDialog_ = new SettingsDialog(settings_, this);
    settingsDialog_->setHabitKnown(store_.loadLevelHabit().has_value());
    connect(settingsDialog_, &SettingsDialog::forgetHabitRequested, this, [this]() {
        store_.clearLevelHabit();
        settingsDialog_->setHabitKnown(false);
    });
    settingsDialog_->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(settingsDialog_, &SettingsDialog::settingsChanged, this, &AppWindow::applySettings);
    connect(settingsDialog_, &SettingsDialog::resetRequested, this, [this]() {
        store_.resetToFactory();
        settings_ = SettingsStore::factoryDefaults();
        darkOverride_.reset();
        settingsDialog_->setSettings(settings_);
        settingsDialog_->setHabitKnown(false);
        home_->setRecent({});
        archive_->setUtcTimes(settings_.appearance.utcTimes);
        archive_->setPreviewShown(settings_.appearance.previewPane);
        archive_->setHistoryShown(settings_.appearance.history);
        archive_->setFileView(settings_.appearance.fileView);
        applyAppearance();
    });
    settingsDialog_->open();
}

void AppWindow::showMerge() {
    if (closing_ || runner_->isRunning()) {
        return;
    }
    if (tools_[0] == nullptr) {
        tools_[0] = new MergeWindow(settings_, store_, this);
    }
    if (!archivePath_.isEmpty() && canChange()) {
        tools_[0]->takeArchive(archivePath_);
    }
    showTool(tools_[0]);
}

void AppWindow::showSplit() {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty() || !canChange()) {
        return;
    }
    if (tools_[1] == nullptr) {
        tools_[1] = new SplitWindow(settings_, store_, this);
    }
    tools_[1]->takeArchive(archivePath_);
    showTool(tools_[1]);
}

void AppWindow::showTool(ToolWindow *window) {
    window->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(window, &ToolWindow::openRequested, this, &AppWindow::openFromTool,
            Qt::UniqueConnection);
    connect(window, &ToolWindow::archiveWritten, this, &AppWindow::showRecent,
            Qt::UniqueConnection);
    window->show();
    window->raise();
    window->activateWindow();
}

void AppWindow::openFromTool(const QString &path) {
    raise();
    activateWindow();
    openArchive(path);
}

void AppWindow::showRecent() { home_->setRecent(store_.loadRecentArchives()); }

// ---- opening and compressing ------------------------------------------------------------------

void AppWindow::showHome() {
    if (runner_->isRunning()) {
        return;
    }
    forgetPassword();
    nameEncoding_ = ForeignNameEncoding::automatic;
    stopOpening();
    archivePath_.clear();
    crossfade(stack_, stack_->rect(), [this]() {
        fetcher_->setArchive({});
        thumbnails_->forgetArchive();
        dropOuter();
        archive_->clear();
        home_->setRecent(store_.loadRecentArchives());
        stack_->setCurrentWidget(home_);
    });
    home_->setFocus();
}

void AppWindow::showArchiveView() {
    if (stack_->currentWidget() != archive_) {
        crossfade(stack_, stack_->rect(), [this]() { stack_->setCurrentWidget(archive_); });
    }
}

void AppWindow::hideDropHint() {
    home_->setDropHighlight(false);
    if (dropHint_->isVisible()) {
        crossfade(this, dropHint_->geometry(), [this]() { dropHint_->hide(); });
    }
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
    if (compressDialog_ != nullptr) {
        compressDialog_->raise();
        compressDialog_->activateWindow();
        return;
    }
    if (paths.size() > 1 && !compressOutputPlace(paths)) {
        showProblem(QStringLiteral("没有压缩"),
                    QStringLiteral("选中的项目里有整个盘，不能和其他项目压成一个包。"));
        return;
    }
    compressDialog_ = new CompressDialog(paths, settings_, this);
    compressDialog_->setAttribute(Qt::WA_DeleteOnClose, true);
    compressDialog_->setBusy(runner_->isRunning());
    connect(runner_, &OperationRunner::runningChanged, compressDialog_, &CompressDialog::setBusy);
    connect(compressDialog_, &CompressDialog::packRequested, this, &AppWindow::startPack);
    if (settings_.levelByHabit) {
        compressDialog_->placeByHabit(store_.loadLevelHabit());
        connect(compressDialog_, &CompressDialog::habitLearned, this,
                [this](const LevelHabit &habit) { store_.recordLevelHabit(habit); });
    }
    compressDialog_->open();
}

void AppWindow::startPack(const PackRequest &request) {
    if (closing_ || runner_->isRunning()) {
        return; // the dialog does not let it come to this
    }
    pack_ = request;
    const QFileInfo output(QDir::fromNativeSeparators(pack_.outputArchive));
    const QString stem = stripArchiveExtension(output.fileName());
    pack_.nextOutput = [place = OutputPlace{output.absolutePath(), stem},
                        extension = output.fileName().sliced(stem.size())]() {
        return freeOutputPath(place, extension);
    };
    renames_ = 0;
    runner_->startPack(pack_);
}

// The name was free when it was chosen and taken when the work began: the next one. (Taken later,
// the finished archive gets the next one: PackRequest::nextOutput.)
bool AppWindow::packUnderNextName() {
    if (renames_ >= kMaxRenames || !fsPathExists(pack_.outputArchive)) {
        return false;
    }
    ++renames_;
    const QString next = pack_.nextOutput();
    if (next.isEmpty()) {
        return false;
    }
    pack_.outputArchive = next;
    return runner_->startPack(pack_);
}

void AppWindow::forgetPackPassword() {
    if (pack_.password) {
        pack_.password->fill(QChar(u'\0'));
        pack_.password.reset();
    }
}

void AppWindow::onPacked(quint64 inputBytes, quint64 archiveBytes) {
    forgetPackPassword();
    const QString archive = QDir::fromNativeSeparators(pack_.outputArchive);
    home_->setRecent(store_.recordRecentArchive(archive));
    banner_->showResult(
        QStringLiteral("已压缩成“%1”，%2 → %3")
            .arg(QFileInfo(archive).fileName(), formatBytes(inputBytes), formatBytes(archiveBytes)),
        QStringLiteral("打开"), [this, archive]() { openArchive(archive); });
}

// ---- extracting and testing -------------------------------------------------------------------

void AppWindow::extract(const QStringList &paths, const QString &directory) {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty()) {
        return;
    }
    extractPlace_ = extractOutputPlace(archivePath_);
    extractPlace_.directory = directory.isEmpty() ? placeBeside() : directory;
    if (archive_->isPast()) {
        extractPlace_.stem += QStringLiteral("（第 %1 次添加后）").arg(archive_->step() + 1);
    }
    renames_ = 0;
    extract_ = {};
    extract_.archivePath = archivePath_;
    extract_.runtime = settings_.runtime;
    extract_.foreign = foreign_;
    extract_.nameEncoding = nameEncoding_;
    extract_.selectedArchivePaths = paths;
    extract_.nextOutput = [place = extractPlace_]() { return freeOutputPath(place, QString()); };
    extract_.targetDir = extract_.nextOutput();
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
    home_->setRunning(running);
    if (running) {
        thumbnails_->pause();
        stopOpening();
        dragShown_ = false;
        const OperationKind kind = runner_->currentOperation();
        const QString file =
            QFileInfo(kind == OperationKind::Pack ? QDir::fromNativeSeparators(pack_.outputArchive)
                      : pendingPath_.isEmpty()    ? archivePath_
                                                  : pendingPath_)
                .fileName();
        banner_->startTask(
            (kind == OperationKind::Extract ? QStringLiteral("正在解压 ")
             : kind == OperationKind::Pack  ? QStringLiteral("正在压缩成 ")
             : kind == OperationKind::Append
                 ? (undoing_ ? QStringLiteral("正在撤销 ") : QStringLiteral("正在添加到 "))
             : kind == OperationKind::Remove      ? QStringLiteral("正在删除 ")
             : kind == OperationKind::Consolidate ? QStringLiteral("正在重新压缩 ")
             : kind == OperationKind::Verify      ? QStringLiteral("正在测试 ")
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
        return;
    }
    thumbnails_->resume();
}

// ---- window -----------------------------------------------------------------------------------

void AppWindow::resizeEvent(QResizeEvent *event) {
    FramelessWindow::resizeEvent(event);
    placeDropHint();
    banner_->place();
}

void AppWindow::closeEvent(QCloseEvent *event) {
    for (const auto &tool : tools_) {
        if (tool != nullptr && tool->isBusy() && !tool->close()) { // it asks
            tool->raise();
            tool->activateWindow();
            event->ignore();
            return;
        }
    }
    const auto drag = drag_.lock();
    const bool dragging = !closing_ && drag && drag->isBusy();
    if (!runner_->isRunning() && !dragging) {
        for (const auto &tool : tools_) {
            if (tool != nullptr) {
                tool->close();
            }
        }
        forgetPassword();
        for (Outer &outer : outer_) {
            wipePassword(outer.password);
        }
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
                        runner_->isRunning()
                            ? QStringLiteral("现在退出会取消正在进行的操作，已写出的部分会清理掉。")
                            : QStringLiteral("拖出的文件还没有复制完，现在退出就断了。"),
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
