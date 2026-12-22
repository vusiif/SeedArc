// SPDX-License-Identifier: GPL-3.0-or-later
#include "quick_window.hpp"

#include "compression_strategy_widget.hpp"
#include "extract_target_dialog.hpp"
#include "path_utils.hpp"
#include "seedarc/foreign_archive.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLatin1StringView>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QShowEvent>
#include <QStackedWidget>
#include <QTemporaryFile>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#endif

namespace seedarc::gui {

namespace {

constexpr int kWindowWidth = 520;
constexpr int kContentWidth = kWindowWidth - 2 * metrics::kSpace4;
constexpr int kProgressScale = 1000;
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

QVBoxLayout *makePageLayout(QWidget *page) {
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                               metrics::kSpace4);
    layout->setSpacing(metrics::kSpace3);
    return layout;
}

// One line that fits the window; the whole text is in the tool tip.
void setElidedText(QLabel *label, const QString &text) {
    label->ensurePolished(); // the style sheet sets the font
    label->setText(label->fontMetrics().elidedText(text, Qt::ElideMiddle, kContentWidth));
    label->setToolTip(plainToolTip(text));
}

// After an I/O error: whether `directory` takes no new file, which the core's message (an OS error
// number) does not say plainly.
bool refusesNewFiles(const QString &directory) {
    QTemporaryFile probe(QDir(directory).filePath(QStringLiteral(".seedarc-probe-XXXXXX")));
    return !probe.open();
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
    setObjectName(QStringLiteral("CanvasPane")); // the window background of the theme
    setAttribute(Qt::WA_StyledBackground, true);
    setWindowTitle(isExtraction(action) ? QStringLiteral("SeedArc — 解压")
                                        : QStringLiteral("SeedArc — 压缩"));
    setMinimumWidth(kWindowWidth);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    stack_ = new QStackedWidget(this);
    layout->addWidget(stack_);
    progressPage_ = createProgressPage();
    stack_->addWidget(progressPage_);

    elapsedTimer_->setInterval(kElapsedIntervalMs);
    connect(elapsedTimer_, &QTimer::timeout, this,
            [this]() { elapsed_->setText(formatElapsedMs(clock_.elapsed())); });
    connectRunner();
}

QWidget *QuickWindow::createProgressPage() {
    auto *page = new QWidget(stack_);
    auto *layout = makePageLayout(page);

    heading_ = makeTextLabel(page, "cardTitle");
    layout->addWidget(heading_);

    bar_ = new QProgressBar(page);
    bar_->setTextVisible(false);
    bar_->setRange(0, 0);
    bar_->setAccessibleName(QStringLiteral("进度"));
    layout->addWidget(bar_);

    auto *row = new QHBoxLayout();
    phase_ = makeTextLabel(page, "secondary");
    elapsed_ = makeTextLabel(page, "muted");
    row->addWidget(phase_, 1);
    row->addWidget(elapsed_);
    layout->addLayout(row);

    result_ = new QPlainTextEdit(page);
    result_->setReadOnly(true);
    result_->setAccessibleName(QStringLiteral("结果"));
    result_->setMinimumHeight(140);
    result_->setVisible(false);
    layout->addWidget(result_, 1);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    cancelButton_ = new QPushButton(QStringLiteral("取消"), page);
    connect(cancelButton_, &QPushButton::clicked, this, &QuickWindow::cancel);
    buttons->addWidget(cancelButton_);
    closeButton_ = new QPushButton(QStringLiteral("关闭"), page);
    closeButton_->setProperty("variant", QStringLiteral("primary"));
    closeButton_->setVisible(false);
    connect(closeButton_, &QPushButton::clicked, this, &QWidget::close);
    buttons->addWidget(closeButton_);
    layout->addLayout(buttons);
    return page;
}

QWidget *QuickWindow::createForm() {
    auto *page = new QWidget(stack_);
    auto *layout = makePageLayout(page);

    auto *title = makeTextLabel(page, "cardTitle");
    const QString what = paths_.size() == 1 ? QStringLiteral("压缩 ") +
                                                  (fileNameOf(paths_.front()).isEmpty()
                                                       ? QDir::toNativeSeparators(paths_.front())
                                                       : fileNameOf(paths_.front()))
                                            : QStringLiteral("压缩选中的 %1 项").arg(paths_.size());
    setElidedText(title, what);
    layout->addWidget(title);

    formNote_ = makeTextLabel(page, "secondary");
    formNote_->setWordWrap(true);
    layout->addWidget(formNote_);

    formatCombo_ = makeComboBox(page);
    formatCombo_->setAccessibleName(QStringLiteral("输出格式"));
    formatCombo_->addItem(QStringLiteral("SeedArc (.sarc)"), QStringLiteral("sarc"));
    formatCombo_->addItem(QStringLiteral("zip"), QStringLiteral("zip"));
    formatCombo_->addItem(QStringLiteral("7z"), QStringLiteral("7z"));
    formatCombo_->setCurrentIndex(
        std::max(0, formatCombo_->findData(settings_.shell.archiveFormat)));
    layout->addLayout(makeFieldGroup(QStringLiteral("格式"), formatCombo_, page));

    auto *outputRow = new QWidget(page);
    auto *outputLayout = new QHBoxLayout(outputRow);
    outputLayout->setContentsMargins(0, 0, 0, 0);
    outputLayout->setSpacing(metrics::kSpace2);
    outputEdit_ = new ElidedPathEdit(outputRow);
    outputEdit_->setAccessibleName(QStringLiteral("输出归档路径"));
    auto *browse = new QPushButton(QStringLiteral("浏览…"), outputRow);
    outputLayout->addWidget(outputEdit_, 1);
    outputLayout->addWidget(browse);
    layout->addLayout(makeFieldGroup(QStringLiteral("保存为"), outputRow, page));

    strategy_ = new CompressionStrategyWidget(true, page);
    strategy_->applyThemeColors(activeThemeTokens());
    strategy_->setConfig(shellCompression(settings_));
    layout->addWidget(strategy_);

    formHint_ = makeTextLabel(page, "secondary");
    formHint_->setWordWrap(true);
    layout->addWidget(formHint_);
    layout->addStretch(1);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto *cancelForm = new QPushButton(QStringLiteral("取消"), page);
    connect(cancelForm, &QPushButton::clicked, this, &QWidget::close);
    buttons->addWidget(cancelForm);
    startButton_ = new QPushButton(QStringLiteral("开始压缩"), page);
    startButton_->setProperty("variant", QStringLiteral("primary"));
    startButton_->setDefault(true);
    connect(startButton_, &QPushButton::clicked, this, &QuickWindow::onStartClicked);
    buttons->addWidget(startButton_);
    layout->addLayout(buttons);

    connect(browse, &QPushButton::clicked, this, &QuickWindow::onBrowseClicked);
    connect(strategy_, &CompressionStrategyWidget::configChanged, this, &QuickWindow::updateForm);
    connect(outputEdit_, &QLineEdit::textChanged, this, &QuickWindow::updateForm);
    // A name typed with another archive extension picks that format, as on the pack page.
    connect(outputEdit_, &QLineEdit::textEdited, this, [this](const QString &text) {
        const int index = formatCombo_->findData(QFileInfo(text.trimmed()).suffix().toLower());
        if (index >= 0) {
            formatCombo_->setCurrentIndex(index);
        }
    });
    connect(formatCombo_, &QComboBox::currentIndexChanged, this, [this]() {
        const QString path = outputEdit_->text().trimmed();
        const QString renamed =
            withArchiveExtension(path, formatOf(formatCombo_->currentData().toString()));
        if (renamed != path) {
            outputEdit_->setText(renamed);
        }
        updateForm();
    });
    return page;
}

void QuickWindow::connectRunner() {
    connect(runner_, &OperationRunner::progressChanged, this,
            [this](seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total) {
                phase_->setText(progressPhaseText(phase, runner_->currentOperation()));
                if (total == 0) {
                    bar_->setRange(0, 0);
                    return;
                }
                const double ratio =
                    static_cast<double>(std::min(done, total)) / static_cast<double>(total);
                bar_->setRange(0, kProgressScale);
                bar_->setValue(static_cast<int>(ratio * kProgressScale));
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

void QuickWindow::start() {
    clock_.start();
    if (action_ == ShellAction::ExtractDialog) {
        setHeading(QStringLiteral("解压到…"));
        phase_->setText(QStringLiteral("等待选择位置…"));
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
        addProblem(QStringLiteral("选中的项目里有整个盘符，不能和其他项目压成一个包。"));
        finish();
        return;
    }
    place_ = place.value_or(OutputPlace{QDir::homePath(), QStringLiteral("归档")});
    extension_ = QLatin1Char('.') + settings_.shell.archiveFormat;
    if (action_ == ShellAction::CompressDialog || !place) {
        showForm(place ? QString()
                       : QStringLiteral("选中的是整个盘符，旁边没有位置放归档，请选择保存位置"
                                        "（不要放在这个盘里）。"));
        return;
    }

    pack_.outputArchive = freeOutputPath(place_, extension_);
    pack_.compression = shellCompression(settings_);
    pack_.foreignFormat = formatOf(settings_.shell.archiveFormat);
    startPack();
}

void QuickWindow::showForm(const QString &note) {
    form_ = createForm();
    stack_->addWidget(form_);
    stack_->setCurrentWidget(form_);
    formNote_->setText(note);
    formNote_->setVisible(!note.isEmpty());
    outputEdit_->setText(freeOutputPath(place_, extension_));
    updateForm();
    startButton_->setFocus();
}

QString QuickWindow::formOutputPath() const {
    const QString path = QDir::fromNativeSeparators(withArchiveExtension(
        outputEdit_->text(), formatOf(formatCombo_->currentData().toString())));
    const QFileInfo info(path);
    if (path.isEmpty() || !info.isAbsolute() || !fsPathIsDirectory(info.absolutePath())) {
        return {};
    }
    const QString stem = stripArchiveExtension(info.fileName());
    return freeOutputPath({info.absolutePath(), stem}, info.fileName().sliced(stem.size()));
}

void QuickWindow::updateForm() {
    const QString output = formOutputPath();
    const bool foreign = formatOf(formatCombo_->currentData().toString()).has_value();
    QString problem;
    if (output.isEmpty()) {
        problem = QStringLiteral("请填写完整的保存路径，所在文件夹须已存在。");
    } else if (!strategy_->isValid()) {
        problem = strategy_->lastResolution().errorMessage;
    } else if (foreign && !strategy_->config().customRecipeOrSeed.trimmed().isEmpty()) {
        problem = QStringLiteral("自定义配方或 Seed 只用于 SeedArc 归档，请改选一个档位。");
    }
    QString text = problem;
    const QString typed = QDir::toNativeSeparators(outputEdit_->text().trimmed());
    if (problem.isEmpty() && output.compare(typed, Qt::CaseInsensitive) != 0) {
        text = QStringLiteral("将保存为 ") + fileNameOf(output);
    }
    formHint_->setProperty("role", problem.isEmpty() ? QStringLiteral("secondary")
                                                     : QStringLiteral("errorHint"));
    repolish(formHint_);
    formHint_->setText(text);
    formHint_->setVisible(!text.isEmpty());
    startButton_->setEnabled(problem.isEmpty());
}

void QuickWindow::onBrowseClicked() {
    const QString selected = QFileDialog::getSaveFileName(
        this, QStringLiteral("选择保存位置"), outputEdit_->text().trimmed(),
        QStringLiteral("归档 (*.%1)").arg(formatCombo_->currentData().toString()), nullptr,
        QFileDialog::DontConfirmOverwrite);
    if (!selected.isEmpty()) {
        outputEdit_->setText(QDir::toNativeSeparators(
            withArchiveExtension(selected, formatOf(formatCombo_->currentData().toString()))));
    }
}

void QuickWindow::onStartClicked() {
    updateForm(); // the folder may have changed since
    const QString output = formOutputPath();
    if (!startButton_->isEnabled() || output.isEmpty()) {
        return;
    }
    const QFileInfo info(output);
    place_ = {info.absolutePath(), stripArchiveExtension(info.fileName())};
    extension_ = info.fileName().sliced(place_.stem.size());
    pack_.outputArchive = output;
    pack_.compression = strategy_->config();
    pack_.foreignFormat = formatOf(formatCombo_->currentData().toString());
    stack_->setCurrentWidget(progressPage_);
    form_->hide();
    startPack();
}

void QuickWindow::startPack() {
    if (pack_.outputArchive.isEmpty()) {
        setHeading(QStringLiteral("无法压缩"));
        addProblem(QStringLiteral("同名的归档太多，找不到可用的新名字。"));
        finish();
        return;
    }
    setHeading(QStringLiteral("正在压缩到 ") + fileNameOf(pack_.outputArchive));
    pack_.inputPaths = paths_;
    pack_.runtime = settings_.runtime;
    clock_.start();
    elapsedTimer_->start();
    runner_->startPack(pack_);
}

void QuickWindow::askTarget() {
    const OutputPlace suggested = extractOutputPlace(paths_.front());
    if (paths_.size() == 1) {
        const QString free = freeOutputPath(suggested, {});
        ExtractTargetDialog dialog(QStringLiteral("解压到…"), suggested.directory,
                                   free.isEmpty() ? suggested.stem : fileNameOf(free), this);
        if (dialog.exec() == QDialog::Accepted) {
            const std::filesystem::path target = toFsPath(dialog.targetDirectory());
            chosen_ = OutputPlace{fromFsPath(target.parent_path()), fromFsPath(target.filename())};
        }
    } else {
        const QString directory = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择位置：%1 个归档各解压到其中的同名文件夹").arg(paths_.size()),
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
    renames_ = 0;
    const QString archive = paths_[archiveIndex_];
    QString heading = QStringLiteral("正在解压 ") + fileNameOf(archive);
    if (paths_.size() > 1) {
        heading.prepend(QStringLiteral("[%1/%2] ").arg(archiveIndex_ + 1).arg(paths_.size()));
    }
    setHeading(heading);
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

void QuickWindow::startExtract() { runner_->startExtract(extract_); }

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
    // The name was free when it was picked and is taken now: take the next one. Other conflicts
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

void QuickWindow::finish() {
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
        QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
        return;
    }

    setHeading(cancelled_ ? QStringLiteral("已取消")
               : failed_  ? QStringLiteral("没有全部完成")
                          : QStringLiteral("已完成，有几点要说明"));
    phase_->clear();
    bar_->setVisible(false);
    result_->setPlainText(messages_.join(QStringLiteral("\n\n")));
    result_->setVisible(true);
    cancelButton_->setVisible(false);
    closeButton_->setVisible(true);
    closeButton_->setFocus();
    adjustSize();
}

void QuickWindow::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
#ifdef _WIN32
    const BOOL dark = activeThemeTokens().darkMode ? TRUE : FALSE;
    constexpr DWORD kUseImmersiveDarkMode = 20;
    DwmSetWindowAttribute(reinterpret_cast<HWND>(winId()), kUseImmersiveDarkMode, &dark,
                          sizeof(dark));
#endif
}

// While something runs, closing asks first, then cancels and closes once the worker has cleaned
// up its temporary files (finish).
void QuickWindow::closeEvent(QCloseEvent *event) {
    if (!runner_->isRunning()) {
        cancelled_ = cancelled_ || !succeeded_;
        event->accept();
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
