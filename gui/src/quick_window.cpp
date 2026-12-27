// SPDX-License-Identifier: GPL-3.0-or-later
#include "quick_window.hpp"

#include "compress_dialog.hpp"
#include "extract_target_dialog.hpp"
#include "path_utils.hpp"
#include "progress_details.hpp"
#include "seedarc/foreign_archive.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLatin1StringView>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kWindowWidth = 520;
constexpr int kContentWidth = kWindowWidth - 2 * metrics::kSpace6;
constexpr int kProgressScale = 1000;
constexpr double kDecodingShare = 0.9;
constexpr int kElapsedIntervalMs = 250;
constexpr int kMaxRenames = 20;
constexpr std::size_t kShownSkipped = 20;

bool isExtraction(ShellAction action) {
    return action == ShellAction::ExtractQuick || action == ShellAction::ExtractDialog;
}

QString fileNameOf(const QString &path) { return fromFsPath(toFsPath(path).filename()); }

std::optional<seedarc::experimental::ForeignLayers> formatOf(const QString &name) {
    // "sarc" is not a foreign format: nullopt.
    return seedarc::experimental::parse_foreign_format(name.toStdString());
}

// One line that fits the window; the whole text is in the tool tip.
void setElidedText(QLabel *label, const QString &text) {
    label->ensurePolished(); // the style sheet sets the font
    label->setText(label->fontMetrics().elidedText(text, Qt::ElideMiddle, kContentWidth));
    label->setToolTip(plainToolTip(text));
}

QLabel *makeTextLabel(QWidget *parent, const char *role) {
    auto *label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setProperty("role", QLatin1StringView(role));
    return label;
}

} // namespace

QuickWindow::QuickWindow(ShellAction action, const QStringList &paths, const AppSettings &settings,
                         const SettingsStore &store, QWidget *parent)
    : QWidget(parent, Qt::Window), action_(action),
      paths_(isExtraction(action) ? withoutFollowingVolumes(paths) : paths), settings_(settings),
      store_(store), runner_(new OperationRunner(this)), elapsedTimer_(new QTimer(this)) {
    setObjectName(QStringLiteral("QuickWindow"));
    setAttribute(Qt::WA_StyledBackground, true);
    setWindowTitle(isExtraction(action) ? QStringLiteral("解压") : QStringLiteral("压缩"));
    setMinimumWidth(kWindowWidth);
    createPage();

    elapsedTimer_->setInterval(kElapsedIntervalMs);
    connect(elapsedTimer_, &QTimer::timeout, this,
            [this]() { elapsed_->setText(formatElapsedMs(clock_.elapsed())); });
    connectRunner();
}

QuickWindow::~QuickWindow() {
    if (compressDialog_ != nullptr) {
        compressDialog_->disconnect(this);
        delete compressDialog_;
    }
}

void QuickWindow::createPage() {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(metrics::kSpace6, metrics::kSpace4, metrics::kSpace6,
                               metrics::kSpace4);
    layout->setSpacing(metrics::kSpace3);

    if (isExtraction(action_) && paths_.size() > 1) {
        for (const QString &path : paths_) {
            archiveBytes_ += static_cast<quint64>(std::max<qint64>(QFileInfo(path).size(), 1));
        }
        overallText_ = makeTextLabel(this, "secondary");
        layout->addWidget(overallText_);
        overall_ = new QProgressBar(this);
        overall_->setTextVisible(false);
        overall_->setRange(0, kProgressScale);
        overall_->setAccessibleName(QStringLiteral("总进度"));
        layout->addWidget(overall_);
    }

    heading_ = makeTextLabel(this, "cardTitle");
    layout->addWidget(heading_);

    bar_ = new QProgressBar(this);
    bar_->setTextVisible(false);
    bar_->setRange(0, 0);
    bar_->setAccessibleName(QStringLiteral("进度"));
    layout->addWidget(bar_);

    auto *row = new QHBoxLayout();
    phase_ = makeTextLabel(this, "secondary");
    elapsed_ = makeTextLabel(this, "muted");
    row->addWidget(phase_, 1);
    row->addWidget(elapsed_);
    layout->addLayout(row);

    details_ = new ProgressDetails(this);
    layout->addWidget(details_);
    connect(details_, &ProgressDetails::heightChanged, this, &QuickWindow::fitHeight);

    result_ = new QPlainTextEdit(this);
    result_->setReadOnly(true);
    result_->setAccessibleName(QStringLiteral("结果"));
    result_->setMinimumHeight(140);
    result_->setVisible(false);
    layout->addWidget(result_, 1);

    auto *buttons = new QHBoxLayout();
    detailsButton_ = new QPushButton(this);
    connect(detailsButton_, &QPushButton::clicked, this, [this]() {
        const bool shown = details_->isHidden();
        store_.recordProgressDetails(shown);
        showDetails(shown);
    });
    buttons->addWidget(detailsButton_);
    showDetails(store_.loadProgressDetails());
    buttons->addStretch(1);
    cancelButton_ = new QPushButton(QStringLiteral("取消"), this);
    connect(cancelButton_, &QPushButton::clicked, this, &QuickWindow::cancel);
    buttons->addWidget(cancelButton_);
    cancelButton_->setFocus(); // not the details, which come first
    closeButton_ = new QPushButton(QStringLiteral("关闭"), this);
    closeButton_->setProperty("variant", QStringLiteral("primary"));
    closeButton_->setVisible(false);
    connect(closeButton_, &QPushButton::clicked, this, &QWidget::close);
    buttons->addWidget(closeButton_);
    layout->addLayout(buttons);
}

void QuickWindow::connectRunner() {
    connect(runner_, &OperationRunner::progressChanged, this, &QuickWindow::showProgress);
    connect(runner_, &OperationRunner::progressDetailed, details_, &ProgressDetails::setProgress);
    connect(runner_, &OperationRunner::outputRenamed, this, [this](const QString &path) {
        (runner_->currentOperation() == OperationKind::Pack ? pack_.outputArchive
                                                            : extract_.targetDir) = path;
    });
    connect(runner_, &OperationRunner::expansionConfirmationRequired, this,
            &QuickWindow::onExpansionPrompt);
    connect(runner_, &OperationRunner::detectFinished, this, [this](const QString &, bool foreign) {
        extract_.foreign = foreign;
        startExtract();
    });
    connect(runner_, &OperationRunner::packFinished, this, [this]() {
        store_.recordRecentArchive(pack_.outputArchive);
        finish();
    });
    connect(runner_, &OperationRunner::foreignPackFinished, this, [this]() {
        store_.recordRecentArchive(pack_.outputArchive);
        finish();
    });
    connect(runner_, &OperationRunner::extractFinished, this, &QuickWindow::nextArchive);
    connect(runner_, &OperationRunner::foreignExtractFinished, this,
            [this](const seedarc::experimental::ForeignExtractSummary &summary) {
                QStringList notes;
                for (std::size_t i = 0; i < summary.skipped.size() && i < kShownSkipped; ++i) {
                    notes += QStringLiteral("未写出（链接或特殊项）：") +
                             fromArchivePath(summary.skipped[i].path);
                }
                if (summary.skipped.size() > kShownSkipped) {
                    notes += QStringLiteral("……另有 %1 项未写出")
                                 .arg(summary.skipped.size() - kShownSkipped);
                }
                for (const auto &warning : summary.warnings) {
                    notes += QStringLiteral("提示：") + fromArchivePath(warning);
                }
                if (!notes.isEmpty()) {
                    messages_ += QStringLiteral("已解压到 ") + extract_.targetDir +
                                 QLatin1Char('\n') + notes.join(QLatin1Char('\n'));
                }
                nextArchive();
            });
    connect(runner_, &OperationRunner::operationCancelled, this, &QuickWindow::onCancelled);
    connect(runner_, &OperationRunner::operationFailed, this, &QuickWindow::onFailed);
}

void QuickWindow::showProgress(seedarc::experimental::ProgressPhase phase, quint64 done,
                               quint64 total) {
    phase_->setText(progressPhaseText(phase, runner_->currentOperation()));
    if (total == 0) {
        bar_->setRange(0, 0);
        return;
    }
    const double ratio = static_cast<double>(std::min(done, total)) / static_cast<double>(total);
    bar_->setRange(0, kProgressScale);
    bar_->setValue(static_cast<int>(ratio * kProgressScale));
    if (overall_ != nullptr) {
        // Reading the files again takes a small part of the time.
        const double share = phase == seedarc::experimental::ProgressPhase::checking
                                 ? kDecodingShare + (1 - kDecodingShare) * ratio
                                 : kDecodingShare * ratio;
        double all = 0;
        double before = 0;
        for (qsizetype i = 0; i < archiveBytes_.size(); ++i) {
            const auto bytes = static_cast<double>(archiveBytes_[i]);
            all += bytes;
            before += i < archiveIndex_ ? bytes : i == archiveIndex_ ? bytes * share : 0;
        }
        overall_->setValue(
            std::max(overall_->value(), static_cast<int>(before / all * kProgressScale)));
    }
}

void QuickWindow::showDetails(bool shown) {
    details_->setVisible(shown);
    detailsButton_->setText(shown ? QStringLiteral("收起") : QStringLiteral("详细信息"));
    fitHeight();
}

void QuickWindow::fitHeight() {
    if (result_->isHidden()) {
        layout()->activate();
        resize(width(), minimumSizeHint().height());
    }
}

void QuickWindow::start() {
    clock_.start();
    if (action_ == ShellAction::ExtractDialog) {
        if (paths_.size() > 1) { // the system's folder dialog needs a window to belong to
            setHeading(QStringLiteral("解压 %1 个压缩包").arg(paths_.size()));
            phase_->setText(QStringLiteral("等待选择位置…"));
            present();
        }
        // From the event loop: the dialog runs its own.
        QTimer::singleShot(0, this, &QuickWindow::askTarget);
        return;
    }
    if (action_ == ShellAction::ExtractQuick) {
        elapsedTimer_->start();
        startNextArchive();
        return;
    }

    const auto place = compressOutputPlace(paths_);
    if (!place && paths_.size() > 1) {
        setHeading(QStringLiteral("无法压缩"));
        addProblem(QStringLiteral("选中的项目里有整个盘，不能和其他项目压成一个包。"));
        finish();
        return;
    }
    if (action_ == ShellAction::CompressDialog || !place) { // a whole drive has no place next to it
        askHow();
        return;
    }
    place_ = *place;
    extension_ = QLatin1Char('.') + settings_.shell.archiveFormat;

    pack_.inputPaths = paths_;
    pack_.outputArchive = freeOutputPath(place_, extension_);
    pack_.compression = shellCompression(settings_);
    pack_.foreignFormat = formatOf(settings_.shell.archiveFormat);
    startPack();
}

void QuickWindow::present() {
    if (!isVisible()) {
        show();
        raise();
        activateWindow();
    }
}

void QuickWindow::leave() {
    if (isVisible()) {
        close();
    } else {
        emit closed();
    }
}

void QuickWindow::askHow() {
    AppSettings start = settings_;
    start.compression = shellCompression(settings_);
    compressDialog_ = new CompressDialog(paths_, start, nullptr, settings_.shell.archiveFormat);
    compressDialog_->setAttribute(Qt::WA_DeleteOnClose, true);
    if (settings_.levelByHabit) {
        compressDialog_->placeByHabit(store_.loadLevelHabit());
        connect(compressDialog_, &CompressDialog::habitLearned, this,
                [this](const LevelHabit &habit) { store_.recordLevelHabit(habit); });
    }
    connect(compressDialog_, &CompressDialog::packRequested, this,
            [this](const PackRequest &request) {
                pack_ = request;
                const QFileInfo output(QDir::fromNativeSeparators(request.outputArchive));
                place_ = {output.absolutePath(), stripArchiveExtension(output.fileName())};
                extension_ = output.fileName().sliced(place_.stem.size());
                startPack();
            });
    connect(compressDialog_, &QDialog::rejected, this, &QuickWindow::onCancelled);
    compressDialog_->show();
    compressDialog_->raise();
    compressDialog_->activateWindow();
}

void QuickWindow::startPack() {
    if (pack_.outputArchive.isEmpty()) {
        setHeading(QStringLiteral("无法压缩"));
        addProblem(QStringLiteral("同名的压缩包太多，找不到可用的新名字。"));
        finish();
        return;
    }
    setHeading(QStringLiteral("正在压缩成 ") + fileNameOf(pack_.outputArchive));
    pack_.runtime = settings_.runtime;
    details_->reset();
    clock_.start();
    elapsedTimer_->start();
    present();
    pack_.nextOutput = [place = place_, extension = extension_]() {
        return freeOutputPath(place, extension);
    };
    runner_->startPack(pack_);
}

void QuickWindow::askTarget() {
    const OutputPlace suggested = extractOutputPlace(paths_.front());
    if (paths_.size() == 1) {
        const QString free = freeOutputPath(suggested, {});
        ExtractTargetDialog dialog(QStringLiteral("解压“%1”").arg(fileNameOf(paths_.front())),
                                   suggested.directory,
                                   free.isEmpty() ? suggested.stem : fileNameOf(free));
        if (dialog.exec() == QDialog::Accepted) {
            const std::filesystem::path target = toFsPath(dialog.targetDirectory());
            chosen_ = OutputPlace{fromFsPath(target.parent_path()), fromFsPath(target.filename())};
        }
    } else {
        const QString directory = QFileDialog::getExistingDirectory(
            this,
            QStringLiteral("选择位置：%1 个压缩包各解压到其中的同名文件夹").arg(paths_.size()),
            suggested.directory);
        if (!directory.isEmpty()) {
            chosen_ = OutputPlace{directory, {}};
        }
    }
    if (!chosen_ || cancelled_) {
        onCancelled();
        return;
    }
    clock_.start();
    elapsedTimer_->start();
    startNextArchive();
}

void QuickWindow::startNextArchive() {
    present();
    renames_ = 0;
    const QString archive = paths_[archiveIndex_];
    setHeading(QStringLiteral("正在解压 ") + fileNameOf(archive));
    if (overallText_ != nullptr) {
        overallText_->setText(
            QStringLiteral("总进度：第 %1 个，共 %2 个").arg(archiveIndex_ + 1).arg(paths_.size()));
    }
    details_->reset();
    bar_->setRange(0, 0);
    phase_->setText(QStringLiteral("识别格式…"));

    place_ = extractOutputPlace(archive);
    if (chosen_) {
        place_.directory = chosen_->directory;
        if (!chosen_->stem.isEmpty()) {
            place_.stem = chosen_->stem;
        }
    }
    extension_.clear();
    extract_ = {};
    extract_.archivePath = archive;
    extract_.runtime = settings_.runtime;
    extract_.targetDir = freeOutputPath(place_, extension_);
    if (extract_.targetDir.isEmpty()) {
        addProblem(fileNameOf(archive) +
                   QStringLiteral("：同名的文件夹太多，找不到可用的新名字。"));
        nextArchive();
        return;
    }
    runner_->startDetect(archive);
}

void QuickWindow::startExtract() {
    extract_.nextOutput = [place = place_, extension = extension_]() {
        return freeOutputPath(place, extension);
    };
    runner_->startExtract(extract_);
}

void QuickWindow::nextArchive() {
    forgetPassword();
    ++archiveIndex_;
    if (archiveIndex_ >= paths_.size() || cancelled_) {
        finish();
        return;
    }
    // From the event loop: a long list must not recurse.
    QTimer::singleShot(0, this, [this]() {
        if (cancelled_) {
            finish();
        } else {
            startNextArchive();
        }
    });
}

void QuickWindow::askPassword(bool wrong) {
    // After the runner's signal has returned: the dialog runs its own event loop.
    QTimer::singleShot(0, this, [this, wrong]() {
        if (cancelled_) {
            finish();
            return;
        }
        std::optional<QString> typed = askArchivePassword(this, extract_.archivePath, wrong);
        forgetPassword();
        if (!typed) {
            addProblem(fileNameOf(extract_.archivePath) + QStringLiteral("：需要密码，没有解压。"));
            nextArchive();
            return;
        }
        extract_.password = std::move(typed);
        startExtract();
    });
}

void QuickWindow::onFailed(OperationKind kind, seedarc::ErrorCode code, const QString &title,
                           const QString &message) {
    // The name was free when it was picked and taken when the work began: take the next one (taken
    // later, the finished output gets it: PackRequest::nextOutput). Other conflicts
    // (between the selected items) leave the output absent.
    const QString output = kind == OperationKind::Pack ? pack_.outputArchive : extract_.targetDir;
    if (code == seedarc::ErrorCode::output_conflict && kind != OperationKind::Detect &&
        !cancelled_ && renames_ < kMaxRenames && fsPathExists(output)) {
        ++renames_;
        const QString next = freeOutputPath(place_, extension_);
        if (!next.isEmpty()) {
            if (kind == OperationKind::Pack) {
                pack_.outputArchive = next;
                startPack();
            } else {
                extract_.targetDir = next;
                startExtract();
            }
            return;
        }
    }
    if (kind == OperationKind::Extract && code == seedarc::ErrorCode::invalid_argument) {
        const bool wrong =
            message == QLatin1StringView(seedarc::experimental::foreign_wrong_password);
        if (wrong || message == QLatin1StringView(seedarc::experimental::foreign_password_needed)) {
            askPassword(wrong);
            return;
        }
    }

    QString reason = message.isEmpty() ? title : title + QStringLiteral(" — ") + message;
    if (const auto plain = archiveProblem(code, message, true, extract_.password.has_value());
        plain && kind != OperationKind::Pack) {
        reason = *plain + QStringLiteral("\n详细信息：") + message;
    }
    if (code == seedarc::ErrorCode::io_error && kind != OperationKind::Detect &&
        refusesNewFiles(place_.directory)) {
        reason = QStringLiteral("不能在这个文件夹里新建文件，请检查它的权限：") +
                 QDir::toNativeSeparators(place_.directory) + QLatin1Char('\n') + reason;
    }
    if (kind == OperationKind::Pack) {
        addProblem(reason);
        finish();
        return;
    }
    addProblem(fileNameOf(extract_.archivePath) + QStringLiteral("：") + reason);
    nextArchive();
}

void QuickWindow::onCancelled() {
    cancelled_ = true;
    finish();
}

void QuickWindow::onExpansionPrompt(quint64 promptId, quint64 outputBytes, quint64 archiveBytes) {
    if (cancelled_) {
        runner_->respondToExpansionPrompt(promptId, false);
        return;
    }
    QPushButton *continueButton = nullptr;
    QMessageBox *box = makeExpansionWarning(this, outputBytes, archiveBytes, continueButton);
    box->setWindowModality(Qt::NonModal); // the window's own cancel button stays usable
    expansionDialog_ = box;
    connect(box, &QMessageBox::finished, this, [this, box, promptId, continueButton]() {
        runner_->respondToExpansionPrompt(promptId, box->clickedButton() == continueButton);
    });
    box->show();
    box->raise();
    box->activateWindow();
}

void QuickWindow::setHeading(const QString &text) { setElidedText(heading_, text); }

void QuickWindow::cancel() {
    cancelled_ = true;
    cancelButton_->setEnabled(false);
    phase_->setText(QStringLiteral("正在取消并清理…"));
    if (expansionDialog_ != nullptr) {
        expansionDialog_->close();
    }
    runner_->cancel();
}

void QuickWindow::addProblem(const QString &text) {
    failed_ = true;
    messages_ += text;
}

void QuickWindow::forgetPassword() {
    if (extract_.password) {
        extract_.password->fill(QChar(u'\0'));
        extract_.password.reset();
    }
}

void QuickWindow::forgetPackPassword() {
    if (pack_.password) {
        pack_.password->fill(QChar(u'\0'));
        pack_.password.reset();
    }
}

void QuickWindow::finish() {
    forgetPackPassword();
    elapsedTimer_->stop();
    elapsed_->setText(formatElapsedMs(clock_.elapsed()));
    forgetPassword();
    if (closeDialog_ != nullptr) {
        closeDialog_->close();
    }
    if (expansionDialog_ != nullptr) {
        expansionDialog_->close();
    }
    succeeded_ = !failed_ && !cancelled_;
    if (closing_ || messages_.isEmpty()) {
        QMetaObject::invokeMethod(this, &QuickWindow::leave, Qt::QueuedConnection);
        return;
    }

    setHeading(cancelled_ ? QStringLiteral("已取消")
               : failed_  ? QStringLiteral("没有全部完成")
                          : QStringLiteral("已完成，有几点要说明"));
    phase_->clear();
    bar_->setVisible(false);
    if (overall_ != nullptr) {
        overall_->setVisible(false);
        overallText_->setVisible(false);
    }
    details_->setVisible(false);
    detailsButton_->setVisible(false);
    result_->setPlainText(messages_.join(QStringLiteral("\n\n")));
    result_->setVisible(true);
    cancelButton_->setVisible(false);
    closeButton_->setVisible(true);
    closeButton_->setFocus();
    adjustSize();
    present();
}

// While something runs, closing asks first, then cancels and closes once the worker has cleaned
// up its temporary files (finish).
void QuickWindow::closeEvent(QCloseEvent *event) {
    if (!runner_->isRunning()) {
        cancelled_ = cancelled_ || !succeeded_;
        event->accept();
        emit closed();
        return;
    }
    event->ignore();
    if (closing_) {
        return;
    }
    if (closeDialog_ != nullptr) {
        closeDialog_->raise();
        closeDialog_->activateWindow();
        return;
    }
    auto *box = new QMessageBox(QMessageBox::Question, QStringLiteral("任务正在执行"),
                                QStringLiteral("还没有完成。是否取消并关闭？"),
                                QMessageBox::NoButton, this);
    QPushButton *abortButton =
        box->addButton(QStringLiteral("取消并关闭"), QMessageBox::DestructiveRole);
    QPushButton *keepButton = box->addButton(QStringLiteral("继续执行"), QMessageBox::RejectRole);
    box->setDefaultButton(keepButton);
    box->setEscapeButton(keepButton);
    styleThemedMessageBox(box, nullptr, abortButton);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    closeDialog_ = box;
    connect(box, &QMessageBox::finished, this, [this, box, abortButton]() {
        if (box->clickedButton() == abortButton) {
            closing_ = true;
            cancel();
        }
    });
    box->open();
}

} // namespace seedarc::gui
