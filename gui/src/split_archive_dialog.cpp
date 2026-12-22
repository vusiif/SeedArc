// SPDX-License-Identifier: GPL-3.0-or-later
#include "split_archive_dialog.hpp"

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
#include <QStringList>
#include <QTextOption>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cstddef>

namespace seedarc::gui {

namespace {

constexpr int kSplitDialogMinWidth = 580;
constexpr int kDebounceMs = 250;
constexpr int kProgressBarHeight = 6;
constexpr int kMaxInlineGenerations = 12;

[[nodiscard]] bool isAllGenerationsSelected(const QList<std::uint32_t> &generations,
                                            std::uint32_t totalGenerations) {
    if (totalGenerations == 0 ||
        static_cast<std::uint64_t>(generations.size()) != totalGenerations) {
        return false;
    }
    QList<std::uint32_t> sorted = generations;
    std::sort(sorted.begin(), sorted.end());
    for (std::uint32_t i = 0; i < totalGenerations; ++i) {
        if (sorted[static_cast<qsizetype>(i)] != i) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] QString formatGenerationIndexList(const QList<std::uint32_t> &generations,
                                                bool truncate) {
    QList<std::uint32_t> sorted = generations;
    std::sort(sorted.begin(), sorted.end());

    QStringList items;
    if (!truncate || sorted.size() <= kMaxInlineGenerations) {
        items.reserve(sorted.size());
        for (const std::uint32_t genIdx : sorted) {
            items.push_back(QStringLiteral("#%1").arg(genIdx));
        }
        return items.join(QStringLiteral(", "));
    }

    items.reserve(kMaxInlineGenerations + 1);
    for (qsizetype i = 0; i < kMaxInlineGenerations - 2; ++i) {
        items.push_back(QStringLiteral("#%1").arg(sorted[i]));
    }
    items.push_back(QStringLiteral("…"));
    items.push_back(QStringLiteral("#%1").arg(sorted[sorted.size() - 2]));
    items.push_back(QStringLiteral("#%1").arg(sorted[sorted.size() - 1]));
    return items.join(QStringLiteral(", "));
}

} // namespace

SplitArchiveDialog::SplitArchiveDialog(const QString &archivePath,
                                       const QList<std::uint32_t> &generations,
                                       std::uint32_t totalGenerations, const ThemeTokens &tokens,
                                       QWidget *parent)
    : QDialog(parent), archivePath_(QDir::toNativeSeparators(archivePath.trimmed())),
      generations_(generations), totalGenerations_(totalGenerations), tokens_(tokens),
      debounceTimer_(new QTimer(this)) {
    setWindowTitle(QStringLiteral("按代拆包另存为新归档"));
    setWindowIcon(makeAppIcon());
    setMinimumWidth(kSplitDialogMinWidth);

    debounceTimer_->setSingleShot(true);
    debounceTimer_->setInterval(kDebounceMs);
    connect(debounceTimer_, &QTimer::timeout, this, &SplitArchiveDialog::requestPreflightCheck);

    setupUi();

    if (generations_.isEmpty()) {
        showEmptyGenerationsState();
    } else if (outputArchivePath().isEmpty()) {
        showWaitingPathState();
    } else {
        showPendingCheckState();
    }
    updateActionStates();
}

QString SplitArchiveDialog::outputArchivePath() const {
    if (outputEdit_ == nullptr) {
        return {};
    }
    const QString trimmed = outputEdit_->text().trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    return QDir::toNativeSeparators(ensureSarcExtension(trimmed));
}

void SplitArchiveDialog::setCheckBusy(bool busy) {
    checking_ = busy;
    if (busy) {
        hasMatchingValidCheck_ = false;
        lastCheckOk_ = false;
        showBusyState();
    } else if (!hasMatchingValidCheck_ && !generations_.isEmpty() &&
               !outputArchivePath().isEmpty() && !debounceTimer_->isActive() &&
               resultState_ == ResultState::Busy) {
        showIdleNeedRecheckState();
    }
    updateActionStates();
}

void SplitArchiveDialog::setCheckResult(const QString &archivePath,
                                        const QList<std::uint32_t> &generations,
                                        const QString &outputArchive,
                                        const seedarc::experimental::GenerationsCheck &check) {
    checking_ = false;
    const QString currentOutput = outputArchivePath();
    const bool matchesCurrent = normalizedArchivePathsEqual(archivePath, archivePath_) &&
                                generations == generations_ &&
                                normalizedArchivePathsEqual(outputArchive, currentOutput);

    if (!matchesCurrent) {
        hasMatchingValidCheck_ = false;
        lastCheckOk_ = false;
        lastCheckedOutput_.clear();
        updateActionStates();
        if (!generations_.isEmpty() && !currentOutput.isEmpty() && !debounceTimer_->isActive()) {
            scheduleRecheck();
        }
        return;
    }

    debounceTimer_->stop();
    hasMatchingValidCheck_ = true;
    lastCheckOk_ = check.ok() && !generations_.isEmpty();
    lastCheckedOutput_ = currentOutput;

    if (check.ok()) {
        showCheckSuccessState(check);
    } else {
        showCheckIssuesState(check);
    }
    updateActionStates();
}

void SplitArchiveDialog::setCheckCancelled() {
    checking_ = false;
    hasMatchingValidCheck_ = false;
    lastCheckOk_ = false;
    lastCheckedOutput_.clear();
    showCancelledState();
    updateActionStates();
}

void SplitArchiveDialog::setCheckFailed(const QString &message) {
    checking_ = false;
    hasMatchingValidCheck_ = false;
    lastCheckOk_ = false;
    lastCheckedOutput_.clear();
    showCheckFailedState(message);
    updateActionStates();
}

void SplitArchiveDialog::showEvent(QShowEvent *event) {
    QDialog::showEvent(event);
    growToFit();
    if (!initialCheckScheduled_) {
        initialCheckScheduled_ = true;
        if (!generations_.isEmpty() && !outputArchivePath().isEmpty()) {
            QTimer::singleShot(0, this, &SplitArchiveDialog::requestPreflightCheck);
        }
    }
}

void SplitArchiveDialog::setupUi() {
    const qreal dpr = devicePixelRatioF();
    const bool allSelected = isAllGenerationsSelected(generations_, totalGenerations_);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                                   metrics::kSpace4);
    rootLayout->setSpacing(metrics::kSpace3);

    // 1. Source archive & selected generations summary card
    auto *sourceCard = new QFrame(this);
    sourceCard->setProperty("card", true);
    sourceCard->setProperty("subtle", true);
    auto *sourceLayout = new QVBoxLayout(sourceCard);
    sourceLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                     metrics::kSpace3);
    sourceLayout->setSpacing(metrics::kSpace2);

    auto *sourceHeader = new QHBoxLayout();
    sourceHeader->setContentsMargins(0, 0, 0, 0);
    sourceHeader->setSpacing(metrics::kSpace2);

    auto *sourceIcon = new QLabel(sourceCard);
    sourceIcon->setFixedSize(16, 16);
    sourceIcon->setAlignment(Qt::AlignCenter);
    sourceIcon->setPixmap(
        makeIcon(IconKind::Archive, tokens_.accentFg, 16).pixmap(QSize(16, 16), dpr));

    auto *sourceTitle = new QLabel(QStringLiteral("源归档与所选代"), sourceCard);
    sourceTitle->setProperty("role", QStringLiteral("cardTitle"));

    auto *selectionBadge = new QLabel(sourceCard);
    if (generations_.isEmpty()) {
        selectionBadge->setText(QStringLiteral("未选择代"));
        selectionBadge->setProperty("badge", QStringLiteral("err"));
    } else if (allSelected) {
        selectionBadge->setText(QStringLiteral("全部 %1 代").arg(totalGenerations_));
        selectionBadge->setProperty("badge", QStringLiteral("accent"));
    } else if (totalGenerations_ > 0) {
        selectionBadge->setText(
            QStringLiteral("已选 %1 / %2 代").arg(generations_.size()).arg(totalGenerations_));
        selectionBadge->setProperty("badge", QStringLiteral("accent"));
    } else {
        selectionBadge->setText(QStringLiteral("已选 %1 代").arg(generations_.size()));
        selectionBadge->setProperty("badge", QStringLiteral("accent"));
    }
    selectionBadge->setFont(uiFont());

    sourceHeader->addWidget(sourceIcon, 0, Qt::AlignVCenter);
    sourceHeader->addWidget(sourceTitle, 0, Qt::AlignVCenter);
    sourceHeader->addStretch(1);
    sourceHeader->addWidget(selectionBadge, 0, Qt::AlignVCenter);
    sourceLayout->addLayout(sourceHeader);

    const QFileInfo archiveInfo(archivePath_);
    const QString archiveName =
        archiveInfo.fileName().isEmpty() ? archivePath_ : archiveInfo.fileName();
    auto *sourceNameValue = makeKvValue(sourceCard, false);
    sourceNameValue->setTextFormat(Qt::PlainText);
    sourceNameValue->setText(archiveName.isEmpty() ? QStringLiteral("—") : archiveName);
    sourceLayout->addLayout(makeKvRow(QStringLiteral("源归档名称"), sourceNameValue, sourceCard));

    auto *sourcePathLabel = makeRecipeLineLabel(sourceCard);
    sourcePathLabel->setTextFormat(Qt::PlainText);
    sourcePathLabel->setText(archivePath_.isEmpty() ? QStringLiteral("—") : archivePath_);
    sourceLayout->addWidget(sourcePathLabel);

    auto *genSummaryLabel = new QLabel(sourceCard);
    genSummaryLabel->setTextFormat(Qt::PlainText);
    genSummaryLabel->setFont(uiFont());
    genSummaryLabel->setWordWrap(true);
    genSummaryLabel->setMinimumWidth(0);
    genSummaryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    if (generations_.isEmpty()) {
        genSummaryLabel->setProperty("role", QStringLiteral("errorHint"));
        genSummaryLabel->setText(QStringLiteral("未选择任何代，无法开始拆包。"));
    } else if (allSelected) {
        genSummaryLabel->setProperty("role", QStringLiteral("secondary"));
        genSummaryLabel->setText(
            QStringLiteral("已选代号：全部 %1 代（与原包逐字节相同）").arg(totalGenerations_));
    } else {
        genSummaryLabel->setProperty("role", QStringLiteral("secondary"));
        const QString displayList = formatGenerationIndexList(generations_, true);
        const QString fullList = formatGenerationIndexList(generations_, false);
        if (totalGenerations_ > 0) {
            genSummaryLabel->setText(QStringLiteral("已选代号：%1（共 %2 代 / 总计 %3 代）")
                                         .arg(displayList)
                                         .arg(generations_.size())
                                         .arg(totalGenerations_));
        } else {
            genSummaryLabel->setText(QStringLiteral("已选代号：%1（共 %2 代）")
                                         .arg(displayList)
                                         .arg(generations_.size()));
        }
        if (displayList != fullList) {
            genSummaryLabel->setToolTip(
                plainToolTip(QStringLiteral("完整已选代号：%1").arg(fullList)));
        }
    }
    sourceLayout->addWidget(genSummaryLabel);
    rootLayout->addWidget(sourceCard);

    // 2. Output archive path selector
    outputEdit_ = new QLineEdit(this);
    outputEdit_->setFont(monoFont());
    outputEdit_->setPlaceholderText(QStringLiteral("选择或输入新归档保存路径 (.sarc)…"));
    outputEdit_->setAccessibleName(QStringLiteral("拆包输出归档路径"));
    configureLineEditClearIcon(outputEdit_, tokens_);

    if (!archivePath_.isEmpty()) {
        const QString suggested = suggestDerivedArchivePath(archivePath_, QStringLiteral(".split"));
        if (!suggested.isEmpty()) {
            outputEdit_->setText(suggested);
        }
    }

    browseOutputButton_ = new QPushButton(QStringLiteral("浏览…"), this);
    browseOutputButton_->setAccessibleName(QStringLiteral("选择拆包输出归档保存路径"));

    auto *outputGroup = new QVBoxLayout();
    outputGroup->setContentsMargins(0, 0, 0, 0);
    outputGroup->setSpacing(metrics::kSpace1);
    outputGroup->addWidget(makeFieldLabel(QStringLiteral("输出新归档 (.sarc)"), this, outputEdit_));

    auto *outputRow = new QHBoxLayout();
    outputRow->setContentsMargins(0, 0, 0, 0);
    outputRow->setSpacing(metrics::kSpace2);
    outputRow->addWidget(outputEdit_, 1);
    outputRow->addWidget(browseOutputButton_, 0);
    outputGroup->addLayout(outputRow);
    rootLayout->addLayout(outputGroup);

    // 3. Explicit ADR-0020 item 5 empty-directory rule notice right next to output selector
    auto *ruleNoticeCard = new QFrame(this);
    ruleNoticeCard->setProperty("noticeBanner", QStringLiteral("warn"));
    auto *ruleNoticeLayout = new QVBoxLayout(ruleNoticeCard);
    ruleNoticeLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace2, metrics::kSpace3,
                                         metrics::kSpace2);
    ruleNoticeLayout->setSpacing(metrics::kSpace1);

    auto *ruleHeader = new QHBoxLayout();
    ruleHeader->setContentsMargins(0, 0, 0, 0);
    ruleHeader->setSpacing(metrics::kSpace2);

    auto *ruleIcon = new QLabel(ruleNoticeCard);
    ruleIcon->setFixedSize(16, 16);
    ruleIcon->setAlignment(Qt::AlignCenter);
    ruleIcon->setPixmap(makeIcon(IconKind::Info, tokens_.warn, 16).pixmap(QSize(16, 16), dpr));

    auto *ruleTitle = new QLabel(QStringLiteral("空目录保留规则"), ruleNoticeCard);
    ruleTitle->setProperty("role", QStringLiteral("cardTitle"));

    auto *ruleBadge = new QLabel(QStringLiteral("ADR-0020 第 5 条"), ruleNoticeCard);
    ruleBadge->setProperty("badge", QStringLiteral("warn"));
    ruleBadge->setFont(uiFont());

    ruleHeader->addWidget(ruleIcon, 0, Qt::AlignVCenter);
    ruleHeader->addWidget(ruleTitle, 0, Qt::AlignVCenter);
    ruleHeader->addWidget(ruleBadge, 0, Qt::AlignVCenter);
    ruleHeader->addStretch(1);
    ruleNoticeLayout->addLayout(ruleHeader);

    auto *ruleBody = new QLabel(ruleNoticeCard);
    ruleBody->setWordWrap(true);
    ruleBody->setMinimumWidth(0);
    setProseText(ruleBody,
                 QStringLiteral("空目录保留规则（ADR-0020 第 5 条）：仅选择部分代时，只保留不在"
                                "顶层且所属顶层目录含有已选文件的空目录；全选所有代时完整保留全部"
                                "空目录，且新包与原包逐字节相同。拆包不重新压缩，原包不受影响。"));
    ruleNoticeLayout->addWidget(ruleBody);
    rootLayout->addWidget(ruleNoticeCard);

    // 4. Preflight result card
    auto *preflightCard = new QFrame(this);
    preflightCard->setProperty("card", true);
    auto *preflightLayout = new QVBoxLayout(preflightCard);
    preflightLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                        metrics::kSpace3);
    preflightLayout->setSpacing(metrics::kSpace2);

    auto *preflightHeader = new QHBoxLayout();
    preflightHeader->setContentsMargins(0, 0, 0, 0);
    preflightHeader->setSpacing(metrics::kSpace2);

    preflightIconLabel_ = new QLabel(preflightCard);
    preflightIconLabel_->setFixedSize(16, 16);
    preflightIconLabel_->setAlignment(Qt::AlignCenter);

    auto *preflightTitle = new QLabel(QStringLiteral("预检结果"), preflightCard);
    preflightTitle->setProperty("role", QStringLiteral("cardTitle"));

    preflightStatusBadge_ = new QLabel(QStringLiteral("待预检"), preflightCard);
    preflightStatusBadge_->setProperty("badge", QStringLiteral("neutral"));
    preflightStatusBadge_->setFont(uiFont());

    recheckButton_ = new QPushButton(QStringLiteral("重新预检"), preflightCard);
    recheckButton_->setProperty("variant", QStringLiteral("ghost"));
    recheckButton_->setProperty("size", QStringLiteral("sm"));
    recheckButton_->setIcon(makeIcon(IconKind::Refresh, tokens_.iconMuted, 14));
    recheckButton_->setIconSize(QSize(14, 14));
    recheckButton_->setAccessibleName(QStringLiteral("重新执行拆包预检"));

    preflightHeader->addWidget(preflightIconLabel_, 0, Qt::AlignVCenter);
    preflightHeader->addWidget(preflightTitle, 0, Qt::AlignVCenter);
    preflightHeader->addWidget(preflightStatusBadge_, 0, Qt::AlignVCenter);
    preflightHeader->addStretch(1);
    preflightHeader->addWidget(recheckButton_, 0, Qt::AlignVCenter);
    preflightLayout->addLayout(preflightHeader);

    preflightProgressBar_ = new QProgressBar(preflightCard);
    preflightProgressBar_->setRange(0, 1);
    preflightProgressBar_->setValue(0);
    preflightProgressBar_->setTextVisible(false);
    preflightProgressBar_->setFixedHeight(kProgressBarHeight);
    preflightProgressBar_->setVisible(false);
    preflightLayout->addWidget(preflightProgressBar_);

    preflightStatusLabel_ = new QLabel(preflightCard);
    preflightStatusLabel_->setTextFormat(Qt::PlainText);
    preflightStatusLabel_->setProperty("role", QStringLiteral("secondary"));
    preflightStatusLabel_->setWordWrap(true);
    preflightStatusLabel_->setMinimumWidth(0);
    preflightLayout->addWidget(preflightStatusLabel_);

    // Preflight OK preview widget
    preflightOkWidget_ = new QWidget(preflightCard);
    auto *okLayout = new QVBoxLayout(preflightOkWidget_);
    okLayout->setContentsMargins(0, 0, 0, 0);
    okLayout->setSpacing(metrics::kSpace2);

    previewCountsValue_ = makeKvValue(preflightOkWidget_, false);
    previewCountsValue_->setTextFormat(Qt::PlainText);
    previewSizeValue_ = makeKvValue(preflightOkWidget_, false);
    previewSizeValue_->setTextFormat(Qt::PlainText);
    okLayout->addLayout(
        makeKvRow(QStringLiteral("预计新包内容"), previewCountsValue_, preflightOkWidget_));
    okLayout->addLayout(
        makeKvRow(QStringLiteral("预计新包大小"), previewSizeValue_, preflightOkWidget_));

    preflightScopeNote_ = new QLabel(preflightOkWidget_);
    preflightScopeNote_->setProperty("role", QStringLiteral("warnHint"));
    preflightScopeNote_->setWordWrap(true);
    preflightScopeNote_->setMinimumWidth(0);
    setProseText(preflightScopeNote_,
                 QStringLiteral("注意：预检仅核对头部与索引，不解码帧内容；帧内损坏将在正式拆包时"
                                "校验并报告。"));
    okLayout->addWidget(preflightScopeNote_);
    preflightOkWidget_->setVisible(false);
    preflightLayout->addWidget(preflightOkWidget_);

    // Preflight issues widget
    preflightIssuesWidget_ = new QWidget(preflightCard);
    auto *issuesLayout = new QVBoxLayout(preflightIssuesWidget_);
    issuesLayout->setContentsMargins(0, 0, 0, 0);
    issuesLayout->setSpacing(metrics::kSpace1);

    conflictTotalLabel_ = new QLabel(preflightIssuesWidget_);
    conflictTotalLabel_->setTextFormat(Qt::PlainText);
    conflictTotalLabel_->setProperty("role", QStringLiteral("errorHint"));
    conflictTotalLabel_->setWordWrap(true);
    conflictTotalLabel_->setMinimumWidth(0);
    conflictTotalLabel_->setVisible(false);
    issuesLayout->addWidget(conflictTotalLabel_);

    issuesTextEdit_ = new QPlainTextEdit(preflightIssuesWidget_);
    issuesTextEdit_->setReadOnly(true);
    issuesTextEdit_->setFont(uiFont());
    issuesTextEdit_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    issuesTextEdit_->setMinimumHeight(96);
    issuesTextEdit_->setMaximumHeight(168);
    issuesTextEdit_->setAccessibleName(QStringLiteral("预检问题列表"));
    issuesLayout->addWidget(issuesTextEdit_);
    preflightIssuesWidget_->setVisible(false);
    preflightLayout->addWidget(preflightIssuesWidget_);

    rootLayout->addWidget(preflightCard);

    // 5. Footer action buttons
    auto *footerRow = new QHBoxLayout();
    footerRow->setContentsMargins(0, metrics::kSpace1, 0, 0);
    footerRow->setSpacing(metrics::kSpace2);

    cancelButton_ = new QPushButton(QStringLiteral("取消"), this);
    cancelButton_->setAutoDefault(false);
    cancelButton_->setDefault(false);

    startButton_ = new QPushButton(QStringLiteral("开始拆包"), this);
    startButton_->setProperty("variant", QStringLiteral("primary"));
    startButton_->setIcon(makeIcon(IconKind::Split, tokens_.accentText, 15));
    startButton_->setIconSize(QSize(15, 15));
    startButton_->setMinimumHeight(32);
    startButton_->setAutoDefault(false);
    startButton_->setDefault(false);
    startButton_->setEnabled(false);
    repolish(startButton_);

    footerRow->addStretch(1);
    footerRow->addWidget(cancelButton_);
    footerRow->addWidget(startButton_);
    rootLayout->addLayout(footerRow);

    connect(browseOutputButton_, &QPushButton::clicked, this,
            &SplitArchiveDialog::onBrowseOutputClicked);
    connect(outputEdit_, &QLineEdit::textChanged, this, &SplitArchiveDialog::onOutputPathChanged);
    connect(outputEdit_, &QLineEdit::returnPressed, this, [this]() {
        if (checking_) {
            return;
        }
        if (startButton_->isEnabled()) {
            onStartClicked();
        } else {
            requestPreflightCheck();
        }
    });
    connect(recheckButton_, &QPushButton::clicked, this, &SplitArchiveDialog::onRecheckClicked);
    connect(cancelButton_, &QPushButton::clicked, this, &QDialog::reject);
    connect(startButton_, &QPushButton::clicked, this, &SplitArchiveDialog::onStartClicked);

    setTabOrder(outputEdit_, browseOutputButton_);
    setTabOrder(browseOutputButton_, recheckButton_);
    setTabOrder(recheckButton_, cancelButton_);
    setTabOrder(cancelButton_, startButton_);
}

void SplitArchiveDialog::onBrowseOutputClicked() {
    QString startPath = outputArchivePath();
    if (startPath.isEmpty()) {
        startPath = suggestDerivedArchivePath(archivePath_, QStringLiteral(".split"));
    }
    if (startPath.isEmpty()) {
        const QFileInfo fi(archivePath_);
        startPath = fi.absolutePath().isEmpty() ? QDir::homePath() : fi.absolutePath();
    }
    const QString selected = QFileDialog::getSaveFileName(
        this, QStringLiteral("选择拆包输出归档路径（新文件）"), startPath,
        QStringLiteral("SeedArc 归档 (*.sarc)"), nullptr, QFileDialog::DontConfirmOverwrite);
    if (selected.isEmpty()) {
        return;
    }
    const QString normalized = QDir::toNativeSeparators(ensureSarcExtension(selected));
    outputEdit_->setText(normalized);
}

void SplitArchiveDialog::onOutputPathChanged() {
    debounceTimer_->stop();
    hasMatchingValidCheck_ = false;
    lastCheckOk_ = false;
    lastCheckedOutput_.clear();
    setOutputInvalid(false);
    updateActionStates();

    if (generations_.isEmpty()) {
        showEmptyGenerationsState();
        return;
    }
    if (outputArchivePath().isEmpty()) {
        showWaitingPathState();
        return;
    }
    showPendingCheckState();
    debounceTimer_->start();
}

void SplitArchiveDialog::onRecheckClicked() {
    debounceTimer_->stop();
    requestPreflightCheck();
}

void SplitArchiveDialog::onStartClicked() {
    if (checking_ || generations_.isEmpty() || !hasMatchingValidCheck_ || !lastCheckOk_) {
        return;
    }
    if (!normalizedArchivePathsEqual(outputArchivePath(), lastCheckedOutput_)) {
        hasMatchingValidCheck_ = false;
        lastCheckOk_ = false;
        updateActionStates();
        requestPreflightCheck();
        return;
    }
    accept();
}

void SplitArchiveDialog::requestPreflightCheck() {
    debounceTimer_->stop();
    if (generations_.isEmpty()) {
        showEmptyGenerationsState();
        updateActionStates();
        return;
    }
    const QString outPath = outputArchivePath();
    if (outPath.isEmpty()) {
        showWaitingPathState();
        updateActionStates();
        return;
    }

    hasMatchingValidCheck_ = false;
    lastCheckOk_ = false;
    lastCheckedOutput_.clear();
    setCheckBusy(true);

    SplitCheckRequest request;
    request.archivePath = archivePath_;
    request.generations = generations_;
    request.outputArchive = outPath;
    emit checkSplitRequested(request);
}

void SplitArchiveDialog::scheduleRecheck() {
    if (recheckQueued_) {
        return;
    }
    recheckQueued_ = true;
    QTimer::singleShot(0, this, [this]() {
        recheckQueued_ = false;
        if (!checking_ && !generations_.isEmpty() && !outputArchivePath().isEmpty() &&
            !debounceTimer_->isActive() && !hasMatchingValidCheck_) {
            requestPreflightCheck();
        }
    });
}

void SplitArchiveDialog::setOutputInvalid(bool invalid) {
    if (outputEdit_ == nullptr) {
        return;
    }
    if (outputEdit_->property("invalid").toBool() == invalid) {
        return;
    }
    outputEdit_->setProperty("invalid", invalid);
    repolish(outputEdit_);
}

void SplitArchiveDialog::setPreflightHeader(IconKind icon, const QColor &iconColor,
                                            const QString &badgeText, const char *badgeKind) {
    if (preflightIconLabel_ != nullptr) {
        preflightIconLabel_->setPixmap(
            makeIcon(icon, iconColor, 16).pixmap(QSize(16, 16), devicePixelRatioF()));
    }
    if (preflightStatusBadge_ != nullptr) {
        preflightStatusBadge_->setText(badgeText);
        preflightStatusBadge_->setProperty("badge", QString::fromLatin1(badgeKind));
        repolish(preflightStatusBadge_);
    }
}

void SplitArchiveDialog::showEmptyGenerationsState() {
    resultState_ = ResultState::EmptyGenerations;
    setOutputInvalid(false);
    setPreflightHeader(IconKind::Warning, tokens_.err, QStringLiteral("未选择代"), "err");
    preflightProgressBar_->setRange(0, 1);
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setProperty("role", QStringLiteral("errorHint"));
    repolish(preflightStatusLabel_);
    preflightStatusLabel_->setText(
        QStringLiteral("未选择任何代。请返回列表勾选至少一代后再执行拆包。"));
    preflightStatusLabel_->setVisible(true);
}

void SplitArchiveDialog::showWaitingPathState() {
    resultState_ = ResultState::WaitingPath;
    setOutputInvalid(false);
    setPreflightHeader(IconKind::Info, tokens_.iconMuted, QStringLiteral("待指定路径"), "neutral");
    preflightProgressBar_->setRange(0, 1);
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setProperty("role", QStringLiteral("muted"));
    repolish(preflightStatusLabel_);
    preflightStatusLabel_->setText(
        QStringLiteral("请选择或输入新的 .sarc 输出路径，输入后将自动执行只读预检。"));
    preflightStatusLabel_->setVisible(true);
}

void SplitArchiveDialog::showPendingCheckState() {
    resultState_ = ResultState::PendingDebounce;
    setOutputInvalid(false);
    setPreflightHeader(IconKind::Info, tokens_.iconMuted, QStringLiteral("等待预检"), "neutral");
    preflightProgressBar_->setRange(0, 1);
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setProperty("role", QStringLiteral("muted"));
    repolish(preflightStatusLabel_);
    preflightStatusLabel_->setText(QStringLiteral("输出路径已变更，即将自动重新预检…"));
    preflightStatusLabel_->setVisible(true);
}

void SplitArchiveDialog::showBusyState() {
    resultState_ = ResultState::Busy;
    setOutputInvalid(false);
    setPreflightHeader(IconKind::Info, tokens_.accentFg, QStringLiteral("预检中…"), "accent");
    preflightProgressBar_->setRange(0, 0);
    preflightProgressBar_->setVisible(true);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setProperty("role", QStringLiteral("secondary"));
    repolish(preflightStatusLabel_);
    preflightStatusLabel_->setText(
        QStringLiteral("正在执行只读预检（核对归档头、代索引与输出路径，不写入任何文件）…"));
    preflightStatusLabel_->setVisible(true);
}

void SplitArchiveDialog::showCheckSuccessState(
    const seedarc::experimental::GenerationsCheck &check) {
    resultState_ = ResultState::CheckedOk;
    setOutputInvalid(false);
    setPreflightHeader(IconKind::Check, tokens_.ok, QStringLiteral("预检通过"), "ok");
    preflightProgressBar_->setRange(0, 1);
    preflightProgressBar_->setVisible(false);
    preflightStatusLabel_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);

    previewCountsValue_->setText(QStringLiteral("%1 代 · %2 文件 · %3 空目录 · %4 帧")
                                     .arg(check.generations.size())
                                     .arg(check.files)
                                     .arg(check.empty_directories)
                                     .arg(check.frames));
    previewSizeValue_->setText(QStringLiteral("≥ %1（另含压缩索引与页尾）")
                                   .arg(formatBytesDetailed(check.bytes_before_trailer)));
    preflightOkWidget_->setVisible(true);
}

void SplitArchiveDialog::showCheckIssuesState(
    const seedarc::experimental::GenerationsCheck &check) {
    resultState_ = ResultState::CheckedIssues;
    const bool hasOutputConflict =
        std::ranges::any_of(check.issues, [](const seedarc::experimental::PlanIssue &issue) {
            return issue.code == seedarc::ErrorCode::output_conflict;
        });
    setOutputInvalid(hasOutputConflict);

    setPreflightHeader(IconKind::Warning, tokens_.err,
                       QStringLiteral("发现 %1 项问题").arg(check.issues.size()), "err");
    preflightProgressBar_->setRange(0, 1);
    preflightProgressBar_->setVisible(false);
    preflightStatusLabel_->setVisible(false);
    preflightOkWidget_->setVisible(false);

    if (check.path_conflicts > 0) {
        conflictTotalLabel_->setText(QStringLiteral("共检测到 %1 处路径冲突（最多列出前 %2 条）：")
                                         .arg(check.path_conflicts)
                                         .arg(seedarc::experimental::max_listed_conflicts));
        conflictTotalLabel_->setVisible(true);
    } else {
        conflictTotalLabel_->setVisible(false);
    }

    QStringList lines;
    lines.reserve(static_cast<qsizetype>(check.issues.size()));
    for (std::size_t i = 0; i < check.issues.size(); ++i) {
        const auto &issue = check.issues[i];
        const QString title = errorTitle(issue.code);
        const QString message = fromArchivePath(issue.message);
        if (issue.input.has_value()) {
            lines.push_back(QStringLiteral("%1. [%2 · 输入 #%3] %4")
                                .arg(i + 1)
                                .arg(title)
                                .arg(static_cast<qulonglong>(*issue.input) + 1ULL)
                                .arg(message));
        } else {
            lines.push_back(QStringLiteral("%1. [%2] %3").arg(i + 1).arg(title, message));
        }
    }
    issuesTextEdit_->setPlainText(lines.join(QLatin1Char('\n')));
    preflightIssuesWidget_->setVisible(true);
}

void SplitArchiveDialog::showCancelledState() {
    resultState_ = ResultState::Cancelled;
    setOutputInvalid(false);
    setPreflightHeader(IconKind::Warning, tokens_.warn, QStringLiteral("预检已取消"), "warn");
    preflightProgressBar_->setRange(0, 1);
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setProperty("role", QStringLiteral("warnHint"));
    repolish(preflightStatusLabel_);
    preflightStatusLabel_->setText(
        QStringLiteral("上次预检已取消。请点击“重新预检”确认输出路径与方案无误后再开始拆包。"));
    preflightStatusLabel_->setVisible(true);
}

void SplitArchiveDialog::showCheckFailedState(const QString &message) {
    resultState_ = ResultState::Failed;
    setOutputInvalid(false);
    setPreflightHeader(IconKind::Warning, tokens_.err, QStringLiteral("预检失败"), "err");
    preflightProgressBar_->setRange(0, 1);
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightStatusLabel_->setProperty("role", QStringLiteral("errorHint"));
    repolish(preflightStatusLabel_);
    preflightStatusLabel_->setText(
        QStringLiteral("预检未能完成，请检查源归档与输出路径后点击“重新预检”。"));
    preflightStatusLabel_->setVisible(true);

    const QString trimmed = message.trimmed();
    conflictTotalLabel_->setVisible(false);
    if (!trimmed.isEmpty()) {
        issuesTextEdit_->setPlainText(trimmed);
        preflightIssuesWidget_->setVisible(true);
    } else {
        issuesTextEdit_->clear();
        preflightIssuesWidget_->setVisible(false);
    }
}

void SplitArchiveDialog::showIdleNeedRecheckState() {
    resultState_ = ResultState::NeedRecheck;
    setOutputInvalid(false);
    setPreflightHeader(IconKind::Info, tokens_.iconMuted, QStringLiteral("待预检"), "neutral");
    preflightProgressBar_->setRange(0, 1);
    preflightProgressBar_->setVisible(false);
    preflightOkWidget_->setVisible(false);
    preflightIssuesWidget_->setVisible(false);
    preflightStatusLabel_->setProperty("role", QStringLiteral("secondary"));
    repolish(preflightStatusLabel_);
    preflightStatusLabel_->setText(
        QStringLiteral("预检尚未完成（当前可能有其他任务正在运行），请点击“重新预检”。"));
    preflightStatusLabel_->setVisible(true);
}

void SplitArchiveDialog::updateActionStates() {
    const bool hasGens = !generations_.isEmpty();
    const bool hasOutput = !outputArchivePath().isEmpty();

    if (recheckButton_ != nullptr) {
        recheckButton_->setEnabled(!checking_ && hasGens && hasOutput);
    }
    if (startButton_ != nullptr) {
        const bool canStart =
            !checking_ && hasGens && hasOutput && hasMatchingValidCheck_ && lastCheckOk_;
        startButton_->setEnabled(canStart);
    }
    if (isVisible()) {
        growToFit();
    }
}

void SplitArchiveDialog::growToFit() {
    layout()->activate();
    resize(width(), std::max(height(), layout()->totalHeightForWidth(width())));
}

} // namespace seedarc::gui
