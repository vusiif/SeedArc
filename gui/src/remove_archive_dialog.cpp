// SPDX-License-Identifier: GPL-3.0-or-later
#include "remove_archive_dialog.hpp"

#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "ui_helpers.hpp"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QShowEvent>
#include <QSize>
#include <QTextOption>
#include <QTimer>
#include <QVBoxLayout>

#include <cstddef>

namespace seedarc::gui {

namespace {

constexpr int kRemoveDialogMinWidth = 600;
constexpr int kDebounceMs = 250;
constexpr int kProgressBarHeight = 6;
constexpr int kMaxInlinePaths = 6;

[[nodiscard]] QString formatSelectedPathsPreview(const QStringList &paths) {
    if (paths.isEmpty()) {
        return QStringLiteral("（未选择路径）");
    }
    if (paths.size() <= kMaxInlinePaths) {
        return paths.join(QStringLiteral("\n"));
    }
    QStringList shown = paths.mid(0, kMaxInlinePaths);
    shown.append(QStringLiteral("… 共 %1 项").arg(paths.size()));
    return shown.join(QStringLiteral("\n"));
}

} // namespace

RemoveArchiveDialog::RemoveArchiveDialog(const QString &archivePath,
                                         const QStringList &selectedPaths,
                                         const ThemeTokens &tokens, QWidget *parent)
    : QDialog(parent), archivePath_(QDir::toNativeSeparators(archivePath.trimmed())),
      selectedPaths_(selectedPaths), tokens_(tokens), debounceTimer_(new QTimer(this)) {
    setWindowTitle(QStringLiteral("从归档中删除所选路径（写出新包）"));
    setWindowIcon(makeAppIcon());
    setMinimumWidth(kRemoveDialogMinWidth);

    debounceTimer_->setSingleShot(true);
    debounceTimer_->setInterval(kDebounceMs);
    connect(debounceTimer_, &QTimer::timeout, this, &RemoveArchiveDialog::requestPreflightCheck);

    setupUi();

    if (selectedPaths_.isEmpty()) {
        showEmptySelectionState();
    } else if (outputArchivePath().isEmpty()) {
        showWaitingPathState();
    } else {
        showPendingCheckState();
    }
    updateActionStates();
}

QString RemoveArchiveDialog::outputArchivePath() const {
    if (outputEdit_ == nullptr) {
        return {};
    }
    const QString trimmed = outputEdit_->text().trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    return QDir::toNativeSeparators(ensureSarcExtension(trimmed));
}

void RemoveArchiveDialog::setCheckBusy(bool busy) {
    checking_ = busy;
    if (busy) {
        hasMatchingValidCheck_ = false;
        lastCheckOk_ = false;
        showBusyState();
    } else if (!hasMatchingValidCheck_ && !selectedPaths_.isEmpty() &&
               !outputArchivePath().isEmpty() && !debounceTimer_->isActive() &&
               resultState_ == ResultState::Busy) {
        showIdleNeedRecheckState();
    }
    updateActionStates();
}

void RemoveArchiveDialog::setCheckResult(const QString &archivePath,
                                         const QStringList &selectedPaths,
                                         const QString &outputArchive,
                                         const seedarc::experimental::RemovePlan &plan) {
    checking_ = false;
    const QString currentOutput = outputArchivePath();
    const bool matchesCurrent = normalizedArchivePathsEqual(archivePath, archivePath_) &&
                                selectedPaths == selectedPaths_ &&
                                normalizedArchivePathsEqual(outputArchive, currentOutput);

    if (!matchesCurrent) {
        hasMatchingValidCheck_ = false;
        lastCheckOk_ = false;
        lastCheckedOutput_.clear();
        updateActionStates();
        if (!selectedPaths_.isEmpty() && !currentOutput.isEmpty() && !debounceTimer_->isActive()) {
            scheduleRecheck();
        }
        return;
    }

    debounceTimer_->stop();
    hasMatchingValidCheck_ = true;
    lastCheckOk_ = plan.ok() && !selectedPaths_.isEmpty();
    lastCheckedOutput_ = currentOutput;

    if (plan.ok()) {
        showCheckSuccessState(plan);
    } else {
        showCheckIssuesState(plan);
    }
    updateActionStates();
}

void RemoveArchiveDialog::setCheckCancelled() {
    checking_ = false;
    hasMatchingValidCheck_ = false;
    lastCheckOk_ = false;
    showCancelledState();
    updateActionStates();
}

void RemoveArchiveDialog::setCheckFailed(const QString &message) {
    checking_ = false;
    hasMatchingValidCheck_ = false;
    lastCheckOk_ = false;
    showCheckFailedState(message);
    updateActionStates();
}

void RemoveArchiveDialog::showEvent(QShowEvent *event) {
    QDialog::showEvent(event);
    if (!initialCheckScheduled_) {
        initialCheckScheduled_ = true;
        if (!selectedPaths_.isEmpty() && !outputArchivePath().isEmpty()) {
            QTimer::singleShot(0, this, &RemoveArchiveDialog::requestPreflightCheck);
        }
    }
}

void RemoveArchiveDialog::setupUi() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                             metrics::kSpace4);
    root->setSpacing(metrics::kSpace3);

    // Source archive & selected paths summary card
    auto *srcCard = new QFrame(this);
    srcCard->setProperty("card", true);
    srcCard->setProperty("subtle", true);
    auto *srcLayout = new QVBoxLayout(srcCard);
    srcLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                  metrics::kSpace3);
    srcLayout->setSpacing(metrics::kSpace2);

    auto *srcHeader = new QHBoxLayout();
    srcHeader->setContentsMargins(0, 0, 0, 0);
    srcHeader->setSpacing(metrics::kSpace2);
    auto *srcTitle = new QLabel(QStringLiteral("待删除路径"), srcCard);
    srcTitle->setProperty("role", QStringLiteral("cardTitle"));
    auto *countBadge = new QLabel(QStringLiteral("共 %1 项").arg(selectedPaths_.size()), srcCard);
    countBadge->setProperty("badge", QStringLiteral("warn"));
    srcHeader->addWidget(srcTitle);
    srcHeader->addStretch(1);
    srcHeader->addWidget(countBadge);
    srcLayout->addLayout(srcHeader);

    auto *pathsLabel = new QLabel(formatSelectedPathsPreview(selectedPaths_), srcCard);
    pathsLabel->setTextFormat(Qt::PlainText);
    pathsLabel->setFont(monoFont(8.5));
    pathsLabel->setProperty("role", QStringLiteral("secondary"));
    pathsLabel->setWordWrap(true);
    pathsLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    srcLayout->addWidget(pathsLabel);

    auto *d2Note = new QLabel(
        QStringLiteral("规则说明（ADR-0021）：原包不变，结果写入新 .sarc 包；未受影响的代原样复制"
                       "帧字节，受影响的代按本代原配方重建。删空上级目录时该目录会保留为空目录"
                       "（要连根删目录链请选顶层目录）；删完为空将被拒绝。"),
        srcCard);
    d2Note->setTextFormat(Qt::PlainText);
    d2Note->setProperty("role", QStringLiteral("muted"));
    d2Note->setFont(uiFont(8.5));
    d2Note->setWordWrap(true);
    srcLayout->addWidget(d2Note);
    root->addWidget(srcCard);

    // Output archive picker
    outputEdit_ = new QLineEdit(this);
    outputEdit_->setFont(monoFont());
    outputEdit_->setText(suggestedRemoveOutputPath(archivePath_));
    outputEdit_->setPlaceholderText(QStringLiteral("选择新归档输出路径 (.sarc)…"));
    outputEdit_->setAccessibleName(QStringLiteral("输出归档路径"));

    browseOutputButton_ = new QPushButton(QStringLiteral("浏览…"), this);
    browseOutputButton_->setAccessibleName(QStringLiteral("选择删除后的新归档路径"));

    auto *outGroup = new QVBoxLayout();
    outGroup->setContentsMargins(0, 0, 0, 0);
    outGroup->setSpacing(metrics::kSpace1);
    outGroup->addWidget(
        makeFieldLabel(QStringLiteral("新输出归档 (.sarc，不覆盖原包)"), this, outputEdit_));

    auto *outRow = new QHBoxLayout();
    outRow->setContentsMargins(0, 0, 0, 0);
    outRow->setSpacing(metrics::kSpace2);
    outRow->addWidget(outputEdit_, 1);
    outRow->addWidget(browseOutputButton_, 0);
    outGroup->addLayout(outRow);
    root->addLayout(outGroup);

    // Preflight status card
    auto *pfCard = new QFrame(this);
    pfCard->setProperty("card", true);
    auto *pfLayout = new QVBoxLayout(pfCard);
    pfLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                 metrics::kSpace3);
    pfLayout->setSpacing(metrics::kSpace2);

    auto *pfHeader = new QHBoxLayout();
    pfHeader->setContentsMargins(0, 0, 0, 0);
    pfHeader->setSpacing(metrics::kSpace2);

    preflightIconLabel_ = new QLabel(pfCard);
    preflightIconLabel_->setFixedSize(16, 16);

    auto *pfTitle = new QLabel(QStringLiteral("只读预检结果"), pfCard);
    pfTitle->setProperty("role", QStringLiteral("cardTitle"));

    preflightStatusBadge_ = new QLabel(QStringLiteral("待预检"), pfCard);
    preflightStatusBadge_->setProperty("badge", QStringLiteral("neutral"));

    recheckButton_ = new QPushButton(QStringLiteral("重新预检"), pfCard);
    recheckButton_->setProperty("variant", QStringLiteral("ghost"));
    recheckButton_->setProperty("size", QStringLiteral("sm"));
    recheckButton_->setIcon(makeIcon(IconKind::Refresh, tokens_.textSecondary, 13));
    recheckButton_->setIconSize(QSize(13, 13));

    pfHeader->addWidget(preflightIconLabel_);
    pfHeader->addWidget(pfTitle);
    pfHeader->addWidget(preflightStatusBadge_);
    pfHeader->addStretch(1);
    pfHeader->addWidget(recheckButton_);
    pfLayout->addLayout(pfHeader);

    preflightProgressBar_ = new QProgressBar(pfCard);
    preflightProgressBar_->setRange(0, 0);
    preflightProgressBar_->setTextVisible(false);
    preflightProgressBar_->setFixedHeight(kProgressBarHeight);
    preflightProgressBar_->setVisible(false);
    pfLayout->addWidget(preflightProgressBar_);

    preflightStatusLabel_ = new QLabel(pfCard);
    preflightStatusLabel_->setTextFormat(Qt::PlainText);
    preflightStatusLabel_->setProperty("role", QStringLiteral("secondary"));
    preflightStatusLabel_->setWordWrap(true);
    pfLayout->addWidget(preflightStatusLabel_);

    // Preflight OK details
    preflightOkWidget_ = new QWidget(pfCard);
    auto *okLayout = new QVBoxLayout(preflightOkWidget_);
    okLayout->setContentsMargins(0, metrics::kSpace1, 0, 0);
    okLayout->setSpacing(metrics::kSpace1);

    previewRemovalValue_ = new QLabel(preflightOkWidget_);
    previewKeptValue_ = new QLabel(preflightOkWidget_);
    previewGensValue_ = new QLabel(preflightOkWidget_);
    previewStagingValue_ = new QLabel(preflightOkWidget_);

    auto addRow = [&](const QString &key, QLabel *val) {
        auto *row = new QHBoxLayout();
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(metrics::kSpace2);
        auto *k = new QLabel(key, preflightOkWidget_);
        k->setProperty("role", QStringLiteral("muted"));
        val->setTextFormat(Qt::PlainText);
        val->setFont(monoFont(8.5));
        val->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(k);
        row->addStretch(1);
        row->addWidget(val);
        okLayout->addLayout(row);
    };
    addRow(QStringLiteral("将删除"), previewRemovalValue_);
    addRow(QStringLiteral("新包保留"), previewKeptValue_);
    addRow(QStringLiteral("各代处理"), previewGensValue_);
    addRow(QStringLiteral("预计暂存空间"), previewStagingValue_);

    preflightScopeNote_ = new QLabel(
        QStringLiteral(
            "注：只读预检仅检查归档头与索引，不解码帧数据；若某帧存在损坏将在执行阶段检出。"),
        preflightOkWidget_);
    preflightScopeNote_->setTextFormat(Qt::PlainText);
    preflightScopeNote_->setProperty("role", QStringLiteral("muted"));
    preflightScopeNote_->setFont(uiFont(8.2));
    preflightScopeNote_->setWordWrap(true);
    okLayout->addWidget(preflightScopeNote_);
    preflightOkWidget_->setVisible(false);
    pfLayout->addWidget(preflightOkWidget_);

    // Preflight issues list
    preflightIssuesWidget_ = new QWidget(pfCard);
    auto *issLayout = new QVBoxLayout(preflightIssuesWidget_);
    issLayout->setContentsMargins(0, metrics::kSpace1, 0, 0);
    issLayout->setSpacing(metrics::kSpace1);

    issuesTextEdit_ = new QPlainTextEdit(preflightIssuesWidget_);
    issuesTextEdit_->setReadOnly(true);
    issuesTextEdit_->setFont(monoFont(8.5));
    issuesTextEdit_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    issuesTextEdit_->setFixedHeight(110);
    issLayout->addWidget(issuesTextEdit_);
    preflightIssuesWidget_->setVisible(false);
    pfLayout->addWidget(preflightIssuesWidget_);

    root->addWidget(pfCard);

    // Dialog buttons
    auto *btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, metrics::kSpace1, 0, 0);
    btnRow->setSpacing(metrics::kSpace2);
    btnRow->addStretch(1);

    cancelButton_ = new QPushButton(QStringLiteral("取消"), this);
    startButton_ = new QPushButton(QStringLiteral("开始删除并写出新包"), this);
    startButton_->setProperty("variant", QStringLiteral("destructive"));
    startButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);
    startButton_->setIcon(makeIcon(IconKind::Remove, tokens_.err, 14));
    startButton_->setIconSize(QSize(14, 14));

    btnRow->addWidget(cancelButton_);
    btnRow->addWidget(startButton_);
    root->addLayout(btnRow);

    connect(browseOutputButton_, &QPushButton::clicked, this,
            &RemoveArchiveDialog::onBrowseOutputClicked);
    connect(outputEdit_, &QLineEdit::textChanged, this, &RemoveArchiveDialog::onOutputPathChanged);
    connect(recheckButton_, &QPushButton::clicked, this, &RemoveArchiveDialog::onRecheckClicked);
    connect(cancelButton_, &QPushButton::clicked, this, &QDialog::reject);
    connect(startButton_, &QPushButton::clicked, this, &RemoveArchiveDialog::onStartClicked);
}

void RemoveArchiveDialog::onBrowseOutputClicked() {
    const QString initial = outputArchivePath().isEmpty() ? suggestedRemoveOutputPath(archivePath_)
                                                          : outputArchivePath();
    const QString chosen =
        QFileDialog::getSaveFileName(this, QStringLiteral("选择删除后的新归档路径"), initial,
                                     QStringLiteral("SeedArc 归档 (*.sarc);;所有文件 (*)"));
    if (!chosen.isEmpty()) {
        outputEdit_->setText(QDir::toNativeSeparators(ensureSarcExtension(chosen)));
    }
}

void RemoveArchiveDialog::onOutputPathChanged() {
    hasMatchingValidCheck_ = false;
    lastCheckOk_ = false;
    setOutputInvalid(false);
    if (selectedPaths_.isEmpty()) {
        showEmptySelectionState();
    } else if (outputArchivePath().isEmpty()) {
        debounceTimer_->stop();
        showWaitingPathState();
    } else {
        scheduleRecheck();
    }
    updateActionStates();
}

void RemoveArchiveDialog::onRecheckClicked() {
    if (!selectedPaths_.isEmpty() && !outputArchivePath().isEmpty()) {
        requestPreflightCheck();
    }
}

void RemoveArchiveDialog::onStartClicked() {
    if (hasMatchingValidCheck_ && lastCheckOk_ && !checking_) {
        accept();
    }
}

void RemoveArchiveDialog::scheduleRecheck() {
    showPendingCheckState();
    debounceTimer_->start();
}

void RemoveArchiveDialog::requestPreflightCheck() {
    debounceTimer_->stop();
    const QString outPath = outputArchivePath();
    if (selectedPaths_.isEmpty() || outPath.isEmpty()) {
        updateActionStates();
        return;
    }
    RemoveCheckRequest req;
    req.archivePath = archivePath_;
    req.archivePaths = selectedPaths_;
    req.outputArchive = outPath;
    setCheckBusy(true);
    emit checkRemoveRequested(req);
}

void RemoveArchiveDialog::setOutputInvalid(bool invalid) {
    outputEdit_->setProperty("invalid", invalid);
    repolish(outputEdit_);
}

void RemoveArchiveDialog::setPreflightHeader(IconKind icon, const QColor &iconColor,
                                             const QString &badgeText, const char *badgeKind) {
    preflightIconLabel_->setPixmap(makeIcon(icon, iconColor, 16).pixmap(16, 16));
    preflightStatusBadge_->setText(badgeText);
    preflightStatusBadge_->setProperty("badge", QLatin1StringView(badgeKind));
    repolish(preflightStatusBadge_);
}

void RemoveArchiveDialog::showEmptySelectionState() {
    resultState_ = ResultState::EmptySelection;
    setPreflightHeader(IconKind::Warning, tokens_.warn, QStringLiteral("未选择路径"), "warn");
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setText(QStringLiteral("未选择要从归档中删除的文件或目录。"));
}

void RemoveArchiveDialog::showWaitingPathState() {
    resultState_ = ResultState::WaitingPath;
    setPreflightHeader(IconKind::Info, tokens_.textSecondary, QStringLiteral("待指定输出"),
                       "neutral");
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setText(QStringLiteral("请先指定尚不存在的新输出 .sarc 路径。"));
}

void RemoveArchiveDialog::showPendingCheckState() {
    resultState_ = ResultState::PendingDebounce;
    setPreflightHeader(IconKind::Info, tokens_.accentFg, QStringLiteral("准备预检"), "accent");
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setText(QStringLiteral("即将对源归档与输出路径执行只读预检…"));
}

void RemoveArchiveDialog::showBusyState() {
    resultState_ = ResultState::Busy;
    setPreflightHeader(IconKind::Info, tokens_.accentFg, QStringLiteral("预检中…"), "accent");
    preflightProgressBar_->setVisible(true);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setText(QStringLiteral("正在只读校验索引与删除计划…"));
}

void RemoveArchiveDialog::showCheckSuccessState(const seedarc::experimental::RemovePlan &plan) {
    resultState_ = ResultState::CheckedOk;
    setOutputInvalid(false);
    setPreflightHeader(IconKind::Check, tokens_.ok, QStringLiteral("预检通过"), "ok");
    preflightProgressBar_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightOkWidget_->setVisible(true);

    std::size_t copied = 0, rebuilt = 0, dropped = 0;
    for (const auto &g : plan.generations) {
        if (g.action == seedarc::experimental::RemoveAction::copy) {
            ++copied;
        } else if (g.action == seedarc::experimental::RemoveAction::rebuild) {
            ++rebuilt;
        } else {
            ++dropped;
        }
    }

    preflightStatusLabel_->setText(
        QStringLiteral("删除计划合法，点击下方按钮将写出新归档（原包保持不变）。"));
    previewRemovalValue_->setText(QStringLiteral("%1 文件（%2），%3 空目录")
                                      .arg(plan.removed_files)
                                      .arg(formatBytes(plan.removed_bytes))
                                      .arg(plan.removed_empty_directories));
    previewKeptValue_->setText(QStringLiteral("%1 文件（%2），%3 空目录（含新增 %4）")
                                   .arg(plan.kept_files)
                                   .arg(formatBytes(plan.kept_bytes))
                                   .arg(plan.kept_empty_directories)
                                   .arg(plan.added_empty_directories));
    previewGensValue_->setText(QStringLiteral("原样复制 %1 代 · 重建 %2 代 · 丢弃 %3 代")
                                   .arg(copied)
                                   .arg(rebuilt)
                                   .arg(dropped));
    previewStagingValue_->setText(plan.staging_bytes == 0 ? QStringLiteral("0 B（无需暂存解压）")
                                                          : formatBytes(plan.staging_bytes));
}

void RemoveArchiveDialog::showCheckIssuesState(const seedarc::experimental::RemovePlan &plan) {
    resultState_ = ResultState::CheckedIssues;
    setPreflightHeader(IconKind::Warning, tokens_.err, QStringLiteral("存在问题"), "err");
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(true);

    bool hasOutputConflict = false;
    QStringList lines;
    lines.reserve(static_cast<qsizetype>(plan.issues.size()));
    for (const auto &issue : plan.issues) {
        if (issue.code == seedarc::ErrorCode::output_conflict) {
            hasOutputConflict = true;
        }
        lines.append(QStringLiteral("• [%1] %2")
                         .arg(errorTitle(issue.code), fromArchivePath(issue.message)));
    }
    setOutputInvalid(hasOutputConflict);
    preflightStatusLabel_->setText(
        QStringLiteral("预检发现 %1 项问题，请调整输出路径或删除范围后重试。")
            .arg(plan.issues.size()));
    issuesTextEdit_->setPlainText(lines.join(QStringLiteral("\n")));
}

void RemoveArchiveDialog::showCancelledState() {
    resultState_ = ResultState::Cancelled;
    setPreflightHeader(IconKind::Warning, tokens_.warn, QStringLiteral("预检已取消"), "warn");
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setText(QStringLiteral("预检已取消，点击「重新预检」可重新检查。"));
}

void RemoveArchiveDialog::showCheckFailedState(const QString &message) {
    resultState_ = ResultState::Failed;
    setPreflightHeader(IconKind::Warning, tokens_.err, QStringLiteral("预检失败"), "err");
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(true);
    preflightStatusLabel_->setText(QStringLiteral("预检未能完成："));
    issuesTextEdit_->setPlainText(message);
}

void RemoveArchiveDialog::showIdleNeedRecheckState() {
    resultState_ = ResultState::NeedRecheck;
    setPreflightHeader(IconKind::Info, tokens_.textSecondary, QStringLiteral("需重新预检"),
                       "neutral");
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setText(QStringLiteral("请点击「重新预检」确认删除计划。"));
}

void RemoveArchiveDialog::updateActionStates() {
    const bool canCheck = !selectedPaths_.isEmpty() && !outputArchivePath().isEmpty() && !checking_;
    recheckButton_->setEnabled(canCheck);
    startButton_->setEnabled(!checking_ && hasMatchingValidCheck_ && lastCheckOk_);
}

} // namespace seedarc::gui
