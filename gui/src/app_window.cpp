// SPDX-License-Identifier: GPL-3.0-or-later
#include "app_window.hpp"

#include "archive_view.hpp"
#include "compress_dialog.hpp"
#include "drag_out.hpp"
#include "foreign_listing.hpp"
#include "home_view.hpp"
#include "item_fetcher.hpp"
#include "motion.hpp"
#include "path_utils.hpp"
#include "preview_pane.hpp"
#include "settings_dialog.hpp"
#include "take_out.hpp"
#include "task_banner.hpp"
#include "theme.hpp"
#include "tool_window.hpp"
#include "ui_helpers.hpp"

#include <QAction>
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
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyleHints>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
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

using seedarc::experimental::ForeignNameEncoding;

constexpr int kMaxRenames = 100;
constexpr std::size_t kShownSkipped = 50;
constexpr std::size_t kDeepest = 8; // archives inside one another

bool looksLikeArchive(const QString &path) {
    const QFileInfo info(path);
    return info.isFile() && hasArchiveName(info.fileName());
}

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

QStringList localPaths(const QMimeData *mime) {
    QStringList paths;
    for (const QUrl &url : mime->urls()) {
        if (url.isLocalFile()) {
            paths += url.toLocalFile();
        }
    }
    return paths;
}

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
    home_->setRecent(store_.loadRecentArchives());
    archive_->setUtcTimes(settings_.appearance.utcTimes);
    applyAppearance();
    home_->setFocus(); // no button is outlined before a key is pressed
}

AppWindow::~AppWindow() {
    if (const auto drag = drag_.lock()) {
        drag->close(); // its files go with the fetcher's directory
    }
}

void AppWindow::connectViews() {
    connect(home_, &HomeView::openRequested, this, &AppWindow::chooseArchive);
    connect(home_, &HomeView::compressFilesRequested, this, &AppWindow::chooseFilesToCompress);
    connect(home_, &HomeView::compressFolderRequested, this, &AppWindow::chooseFolderToCompress);
    connect(home_, &HomeView::recentChosen, this, &AppWindow::openArchive);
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
    connect(archive_, &ArchiveView::consolidateRequested, this,
            [this]() { showTool(Tool::Consolidate); });
    connect(archive_, &ArchiveView::spliceRequested, this, [this]() { showTool(Tool::Splice); });
    connect(archive_, &ArchiveView::splitRequested, this, [this]() { showTool(Tool::Split); });
    connect(archive_, &ArchiveView::nameEncodingChosen, this,
            [this](ForeignNameEncoding encoding) { inspect(archivePath_, encoding); });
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
}

void AppWindow::connectFetcher() {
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
                                : kind == OperationKind::Append || kind == OperationKind::Remove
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
    settingsDialog_ = new SettingsDialog(settings_, this);
    settingsDialog_->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(settingsDialog_, &SettingsDialog::settingsChanged, this, &AppWindow::applySettings);
    connect(settingsDialog_, &SettingsDialog::resetRequested, this, [this]() {
        store_.resetToFactory();
        settings_ = SettingsStore::factoryDefaults();
        darkOverride_.reset();
        settingsDialog_->setSettings(settings_);
        home_->setRecent({});
        archive_->setUtcTimes(settings_.appearance.utcTimes);
        archive_->setPreviewShown(settings_.appearance.previewPane);
        applyAppearance();
    });
    settingsDialog_->open();
}

void AppWindow::showTool(Tool tool) {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty() || !isChangeable()) {
        return;
    }
    QPointer<ToolWindow> &window = tools_[static_cast<std::size_t>(tool)];
    if (window == nullptr) {
        window = new ToolWindow(tool, settings_, store_, this);
        window->setAttribute(Qt::WA_DeleteOnClose, true);
        connect(window, &ToolWindow::openRequested, this, [this](const QString &path) {
            raise();
            activateWindow();
            openArchive(path);
        });
        connect(window, &ToolWindow::archiveWritten, this,
                [this]() { home_->setRecent(store_.loadRecentArchives()); });
    }
    window->setArchive(archivePath_);
    window->show();
    window->raise();
    window->activateWindow();
}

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
    compressDialog_->open();
}

void AppWindow::startPack(const PackRequest &request) {
    if (closing_ || runner_->isRunning()) {
        return; // the dialog does not let it come to this
    }
    pack_ = request;
    renames_ = 0;
    runner_->startPack(pack_);
}

// The name was free when it was chosen and is taken now: the next one.
bool AppWindow::packUnderNextName() {
    if (renames_ >= kMaxRenames || !fsPathExists(pack_.outputArchive)) {
        return false;
    }
    ++renames_;
    const QFileInfo taken(QDir::fromNativeSeparators(pack_.outputArchive));
    const QString stem = stripArchiveExtension(taken.fileName());
    const QString next =
        freeOutputPath({taken.absolutePath(), stem}, taken.fileName().sliced(stem.size()));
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

void AppWindow::takeDropped(const QStringList &paths, const QString &into) {
    if (closing_ || paths.isEmpty()) {
        return;
    }
    const bool archive = paths.size() == 1 && looksLikeArchive(paths.first());
    if (archive && (archivePath_.isEmpty() || !isChangeable())) {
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

bool AppWindow::beginChange() {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty() || !isChangeable()) {
        return false;
    }
    if (const auto drag = drag_.lock(); drag && drag->isBusy()) {
        banner_->showResult(QStringLiteral("拖出的文件还没复制完，等一下再改压缩包"));
        return false;
    }
    change_ = {};
    change_.archive = archivePath_;
    change_.into = archive_->currentFolder();
    change_.runtime = settings_.runtime;
    return true;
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

void AppWindow::askRemove(const seedarc::experimental::RemovePlan &plan) {
    const QString what =
        change_.remove.size() == 1
            ? QStringLiteral("从压缩包删除“%1”？")
                  .arg(change_.remove.first().section(QLatin1Char('/'), -1))
            : QStringLiteral("从压缩包删除选中的 %1 项？").arg(change_.remove.size());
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
    QMessageBox *box = question(what, what + QStringLiteral("\n\n") + why);
    QPushButton *go = box->addButton(QStringLiteral("删除"), QMessageBox::DestructiveRole);
    QPushButton *no = box->addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box->setDefaultButton(no);
    box->setEscapeButton(no);
    styleThemedMessageBox(box, nullptr, go);
    connect(box, &QMessageBox::finished, this, [this, box, go]() {
        if (box->clickedButton() == go) {
            change_.removeConfirmed = true;
            startOrAsk();
        }
    });
    box->open();
}

void AppWindow::startOrAsk() {
    const auto now = fileStamp(change_.archive);
    if (now && !runner_->changeSystem().recycles(change_.archive, now->size)) {
        askWithoutRecycleBin();
    } else {
        startChange();
    }
}

void AppWindow::startChange() {
    if (closing_ || runner_->isRunning() || change_.archive != archivePath_) {
        return; // something else was begun while a question stood
    }
    undoing_ = false;
    (void)runner_->startChange(change_);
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
    connect(box, &QMessageBox::finished, this, [this, box, save, keep]() {
        if (box->clickedButton() == keep) {
            change_.keepOldBeside = true;
            startChange();
        } else if (box->clickedButton() == save) {
            const QString path = QFileDialog::getSaveFileName(
                this, QStringLiteral("另存为新的压缩包"), QFileInfo(archivePath_).path(),
                QStringLiteral("SeedArc 压缩包 (*.sarc)"), nullptr,
                QFileDialog::DontConfirmOverwrite); // existing files are refused
            if (!path.isEmpty()) {
                change_.saveAs = path;
                startChange();
            }
        }
    });
    box->open();
}

void AppWindow::askSameNames(const QStringList &names) {
    constexpr qsizetype shown = 8;
    QString list = names.first(std::min(names.size(), shown)).join(QLatin1Char('\n'));
    if (names.size() > shown) {
        list += QStringLiteral("\n…… 共 %1 个").arg(names.size());
    }
    QMessageBox *box =
        question(QStringLiteral("包里已经有同名的文件"),
                 QStringLiteral("包里已经有同名的文件，要用新的替换吗？\n\n") + list);
    QPushButton *go = box->addButton(QStringLiteral("替换"), QMessageBox::AcceptRole);
    QPushButton *no = box->addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box->setDefaultButton(no);
    box->setEscapeButton(no);
    styleThemedMessageBox(box, go);
    connect(box, &QMessageBox::finished, this, [this, box, go]() {
        if (box->clickedButton() == go) {
            change_.replaceSameNames = true;
            startChange();
        }
    });
    box->open();
}

void AppWindow::onChanged(const ChangeOutcome &outcome) {
    if (closing_) {
        return;
    }
    if (!outcome.sameNames.isEmpty()) {
        askSameNames(outcome.sameNames);
        return;
    }
    if (outcome.plan) {
        askRemove(*outcome.plan);
        return;
    }
    QString text = change_.remove.isEmpty() ? QStringLiteral("已添加 %1 个文件").arg(outcome.added)
                   : outcome.removed == 0 ? QStringLiteral("已删除空文件夹")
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
    if (!outcome.leftover.isEmpty()) {
        showProblem(QStringLiteral("压缩包改好了，但有临时文件没删干净"), outcome.leftover);
    }
    text += outcome.leftBeside.isEmpty()
                ? QStringLiteral("。原来的包（%1）在回收站").arg(formatBytes(outcome.oldBytes))
                : QStringLiteral("。原来的包留在旁边，叫“%1”").arg(outcome.leftBeside);
    reload(change_.into, text);
}

void AppWindow::undoLastChange() {
    if (closing_ || runner_->isRunning() || !undo_ || undo_->archive != archivePath_) {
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
                archive && !isChangeable() ? QStringLiteral("松手后打开这个压缩包")
                : archive                  ? QStringLiteral("松手后选择：打开它，还是加进来")
                : !isChangeable() ? QStringLiteral("这种压缩包不能添加文件，可以压缩成新的包")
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

// ---- extracting and testing -------------------------------------------------------------------

void AppWindow::extract(const QStringList &paths, const QString &directory) {
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty()) {
        return;
    }
    extractPlace_ = extractOutputPlace(archivePath_);
    extractPlace_.directory = directory.isEmpty() ? placeBeside() : directory;
    renames_ = 0;
    extract_ = {};
    extract_.archivePath = archivePath_;
    extract_.runtime = settings_.runtime;
    extract_.foreign = foreign_;
    extract_.nameEncoding = nameEncoding_;
    extract_.selectedArchivePaths = paths;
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

void AppWindow::stopOpening() {
    if (std::exchange(openId_, 0) != 0) {
        fetcher_->cancel();
        banner_->endTask();
        fetchPreview();
    }
}

void AppWindow::fetchPreview() {
    if (previewPath_.isEmpty() || openId_ != 0 || closing_) {
        return;
    }
    FetchRequest request = fetchRequest(previewPath_);
    request.prepare = [kind = previewKind(previewPath_)](const QString &file) {
        return QVariant::fromValue(loadPreview(file, kind));
    };
    previewId_ = fetcher_->fetch(std::move(request));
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

void AppWindow::onFetchFailed(quint64 id, const QString &message) {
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
        showProblem(QStringLiteral("取不出这个文件"), message);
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
        then();
    });
}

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
    stopOpening();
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

void AppWindow::dragOut() {
    const auto last = drag_.lock();
    if (closing_ || runner_->isRunning() || archivePath_.isEmpty() || (last && last->isBusy())) {
        return;
    }
    const QStringList paths = archive_->selectedPaths();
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
        post([archive, problem = taken.problem, cancelled](AppWindow &w) {
            w.onDragTaken(archive, problem, cancelled);
        });
    };
    const FetchRequest how = fetchRequest({});
    const auto drag = std::make_shared<DragOut>(
        TakeRequest{archivePath_, paths, how.runtime, how.foreign, how.password, how.nameEncoding},
        std::move(items), directory, std::move(callbacks));
    drag_ = drag;
    dragger_(drag);
}

void AppWindow::onDragTaken(const QString &archive, const QString &problem, bool cancelled) {
    using namespace seedarc::experimental;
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
        showProblem(QStringLiteral("没有拖出"), problem);
    } else if (archive == archivePath_) {
        askFilePassword(
            wrong, [this]() { banner_->showResult(QStringLiteral("密码记下了，请再拖一次")); });
    }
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
             : kind == OperationKind::Remove ? QStringLiteral("正在删除 ")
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
                         : kind == OperationKind::Remove ? QStringLiteral("没有删除")
                         : kind == OperationKind::Verify ? QStringLiteral("压缩包有问题")
                                                         : QStringLiteral("打不开这个压缩包");
    QString why = message.isEmpty() ? title : title + QStringLiteral("\n\n") + message;
    if (inner) {
        why += QStringLiteral("\n\n也可以右键点它，选“用默认程序打开”。");
    }
    showProblem(what, why);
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
