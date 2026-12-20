// SPDX-License-Identifier: GPL-3.0-or-later
#include "pack_page.hpp"

#include "compression_strategy_widget.hpp"
#include "motion.hpp"
#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QSize>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>

namespace seedarc::gui {

namespace {

constexpr int kColKindWidth = 64;
constexpr int kColArchivePathWidth = 200;
constexpr int kColSizeWidth = 136;

void setCardOverridden(QFrame *card, bool overridden) {
    if (card == nullptr) {
        return;
    }
    if (card->property("overridden").toBool() == overridden) {
        return;
    }
    card->setProperty("overridden", overridden);
    repolish(card);
}

void showWarningDialog(QWidget *parent, const QString &title, const QString &text) {
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::NoButton, parent);
    box.setTextFormat(Qt::PlainText);
    auto *okBtn = box.addButton(QStringLiteral("确定"), QMessageBox::AcceptRole);
    box.setDefaultButton(okBtn);
    styleThemedMessageBox(&box, okBtn);
    box.exec();
}

// The output formats offered besides a SeedArc archive (ADR-0023 phase 4): the names of
// parse_foreign_format, and how the list shows them.
struct FormatChoice {
    const char *name;
    const char *shown;
};
constexpr std::array<FormatChoice, 11> kForeignFormats{{
    {"zip", "zip"},
    {"7z", "7z"},
    {"tar", "tar（只打包，不压缩）"},
    {"tar.gz", "tar.gz"},
    {"tar.bz2", "tar.bz2"},
    {"tar.xz", "tar.xz"},
    {"tar.zst", "tar.zst"},
    {"gz", "gz（单个文件）"},
    {"bz2", "bz2（单个文件）"},
    {"xz", "xz（单个文件）"},
    {"zst", "zst（单个文件）"},
}};

// Extensions replaced when the format changes, longest first (".tar.gz" before ".gz").
constexpr std::array<const char *, 17> kArchiveExtensions{
    ".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tgz", ".tbz2", ".tbz", ".txz", ".tzst",
    ".sarc",   ".zip",     ".7z",     ".tar",     ".gz",  ".bz2",  ".xz",  ".zst"};

bool isSingleStream(const seedarc::experimental::ForeignLayers &format) {
    using seedarc::experimental::ForeignFormat;
    return !format.inner &&
           (format.outer == ForeignFormat::gzip || format.outer == ForeignFormat::bzip2 ||
            format.outer == ForeignFormat::xz || format.outer == ForeignFormat::zstd);
}

QString formatLabel(const seedarc::experimental::ForeignLayers &format) {
    return QString::fromStdString(seedarc::experimental::foreign_format_label(format));
}

void wipe(QString &s) {
    s.fill(QChar(u'\0'));
    s.clear();
}

// Asks twice for the password to encrypt with; nullopt when the user cancels. zip takes
// printable ASCII of at most 99 characters (as 7-Zip does), 7z any non-empty text.
std::optional<QString> askNewPassword(QWidget *parent, bool zip) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("设置密码"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *note = new QLabel(zip ? QStringLiteral("zip 用 AES-256 加密内容；文件名与大小仍可见。\n"
                                                 "密码只能用英文字母、数字和符号（至多 99 个）。")
                                : QStringLiteral("7z 用 AES-256 加密。忘记密码将无法解压。"),
                            &dialog);
    note->setTextFormat(Qt::PlainText);
    note->setWordWrap(true);
    layout->addWidget(note);
    auto *form = new QFormLayout();
    auto *first = new QLineEdit(&dialog);
    first->setEchoMode(QLineEdit::Password);
    first->setAccessibleName(QStringLiteral("密码"));
    auto *again = new QLineEdit(&dialog);
    again->setEchoMode(QLineEdit::Password);
    again->setAccessibleName(QStringLiteral("再次输入密码"));
    form->addRow(QStringLiteral("密码"), first);
    form->addRow(QStringLiteral("再次输入"), again);
    layout->addLayout(form);
    auto *problem = new QLabel(&dialog);
    problem->setTextFormat(Qt::PlainText);
    problem->setProperty("role", QStringLiteral("muted"));
    problem->setWordWrap(true);
    layout->addWidget(problem);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("确定"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    layout->addWidget(buttons);
    const auto check = [&]() -> QString {
        const QString a = first->text();
        if (a.isEmpty()) {
            return QStringLiteral("请输入密码。");
        }
        if (zip && (a.size() > 99 || std::ranges::any_of(a, [](QChar c) {
                        return c.unicode() < 0x20 || c.unicode() >= 0x7F;
                    }))) {
            return QStringLiteral("zip 密码只能用英文字母、数字和符号，至多 99 个；"
                                  "中文等字符请改用 7z。");
        }
        if (a != again->text()) {
            return QStringLiteral("两次输入的密码不一致。");
        }
        return {};
    };
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
        const QString why = check();
        if (why.isEmpty()) {
            dialog.accept();
        } else {
            problem->setText(why);
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    std::optional<QString> out;
    if (dialog.exec() == QDialog::Accepted) {
        out = first->text();
    }
    // Best effort, as for the browse page's password: Qt does not zero what it frees.
    first->clear();
    again->clear();
    return out;
}

} // namespace

PackPage::PackPage(QWidget *parent)
    : QWidget(parent), queueModel_(new PackQueueModel(this)),
      tokens_(themeTokens(PaletteId::Cobalt, true)) {
    setAcceptDrops(true);
    setupUi();
    populateRuntimeCombos();
    initializeDefaults(SettingsStore::factoryDefaults());
    applyThemeColors(tokens_);
    updateQueueVisuals();
    updateActionStates();
}

void PackPage::setupUi() {
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(createLeftControlPane(), 0);
    root->addWidget(createRightCanvasPane(), 1);
}

QWidget *PackPage::createLeftControlPane() {
    auto *pane = new QWidget(this);
    pane->setObjectName(QStringLiteral("CtrlPane"));
    pane->setAttribute(Qt::WA_StyledBackground, true);
    pane->setFixedWidth(metrics::kCtrlPaneWidth);

    auto *paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);

    // Fixed top action header (never scrolls away)
    auto *ctrlTop = new QWidget(pane);
    ctrlTop->setObjectName(QStringLiteral("CtrlTop"));
    ctrlTop->setAttribute(Qt::WA_StyledBackground, true);

    auto *topLayout = new QVBoxLayout(ctrlTop);
    topLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                  metrics::kSpace3);
    topLayout->setSpacing(metrics::kSpace3);

    auto *headingRow = new QHBoxLayout();
    headingRow->setContentsMargins(0, 0, 0, 0);
    headingRow->setSpacing(metrics::kSpace2);

    auto *titleLabel = new QLabel(QStringLiteral("压缩打包"), ctrlTop);
    titleLabel->setProperty("role", QStringLiteral("pageTitle"));
    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);

    // Shown only when this run departs from the global defaults (with the reset button).
    overrideBadge_ = new QLabel(QStringLiteral("本次已覆盖默认"), ctrlTop);
    overrideBadge_->setProperty("badge", QStringLiteral("warn"));
    overrideBadge_->setVisible(false);
    headingRow->addWidget(overrideBadge_);

    resetJobButton_ = new QPushButton(QStringLiteral("重置"), ctrlTop);
    resetJobButton_->setProperty("variant", QStringLiteral("ghost"));
    resetJobButton_->setProperty("size", QStringLiteral("sm"));
    resetJobButton_->setVisible(false);
    headingRow->addWidget(resetJobButton_);
    topLayout->addLayout(headingRow);

    outputPathEdit_ = new ElidedPathEdit(ctrlTop);
    outputPathEdit_->setPlaceholderText(QStringLiteral("输出归档路径…"));
    configureLineEditClearIcon(outputPathEdit_, tokens_);
    outputPathEdit_->setAccessibleName(QStringLiteral("输出归档路径"));

    auto *outputGroup = new QVBoxLayout();
    outputGroup->setContentsMargins(0, 0, 0, 0);
    outputGroup->setSpacing(metrics::kSpace1);
    outputGroup->addWidget(makeFieldLabel(QStringLiteral("输出归档"), ctrlTop, outputPathEdit_));

    auto *outputRow = new QHBoxLayout();
    outputRow->setContentsMargins(0, 0, 0, 0);
    outputRow->setSpacing(metrics::kSpace2);

    browseOutputButton_ = new QPushButton(QStringLiteral("浏览…"), ctrlTop);
    browseOutputButton_->setAccessibleName(QStringLiteral("选择输出归档路径"));
    outputRow->addWidget(outputPathEdit_, 1);
    outputRow->addWidget(browseOutputButton_, 0);
    outputGroup->addLayout(outputRow);

    // The output format: a SeedArc archive, or one of another program (ADR-0023 phase 4).
    formatCombo_ = makeComboBox(ctrlTop);
    formatCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    formatCombo_->setMinimumWidth(0);
    formatCombo_->setAccessibleName(QStringLiteral("输出格式"));
    formatCombo_->addItem(QStringLiteral("SeedArc 归档 (.sarc)"), QString());
    for (const auto &choice : kForeignFormats) {
        formatCombo_->addItem(QString::fromUtf8(choice.shown), QString::fromLatin1(choice.name));
    }
    auto *formatRow = new QHBoxLayout();
    formatRow->setContentsMargins(0, 0, 0, 0);
    formatRow->setSpacing(metrics::kSpace2);
    formatRow->addWidget(makeFieldLabel(QStringLiteral("格式"), ctrlTop, formatCombo_), 0);
    formatRow->addWidget(formatCombo_, 1);
    outputGroup->addLayout(formatRow);

    formatHint_ = new QLabel(ctrlTop);
    formatHint_->setTextFormat(Qt::PlainText);
    formatHint_->setProperty("role", QStringLiteral("muted"));
    formatHint_->setWordWrap(true);
    formatHint_->setMinimumWidth(0);
    formatHint_->setVisible(false);
    outputGroup->addWidget(formatHint_);

    // zip and 7z: AES-256 under a password asked when packing starts (never stored).
    encryptCheck_ = new QCheckBox(QStringLiteral("加密（AES-256，开始时输入密码）"), ctrlTop);
    encryptCheck_->setAccessibleName(QStringLiteral("加密输出归档"));
    encryptCheck_->setVisible(false);
    outputGroup->addWidget(encryptCheck_);
    encryptNamesCheck_ =
        new QCheckBox(QStringLiteral("同时加密文件名（无密码时无法列出内容）"), ctrlTop);
    encryptNamesCheck_->setAccessibleName(QStringLiteral("加密文件名"));
    encryptNamesCheck_->setVisible(false);
    outputGroup->addWidget(encryptNamesCheck_);
    topLayout->addLayout(outputGroup);

    paneLayout->addWidget(ctrlTop, 0);

    // Scrollable options cards
    auto *scrollArea = new QScrollArea(pane);
    scrollArea->setObjectName(QStringLiteral("CtrlScroll"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    configureStableVerticalScrollBar(scrollArea);

    auto *scrollContent = new QWidget(scrollArea);
    auto *scrollLayout = new QVBoxLayout(scrollContent);
    scrollLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace2,
                                     metrics::kSpace3);
    scrollLayout->setSpacing(metrics::kSpace3);

    // Card 1: Compression Strategy (affects Seed)
    strategyCard_ = new QFrame(scrollContent);
    strategyCard_->setProperty("card", true);
    strategyCard_->setProperty("overridden", false);

    auto *card1Layout = new QVBoxLayout(strategyCard_);
    card1Layout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                    metrics::kSpace3);
    card1Layout->setSpacing(metrics::kSpace3);

    auto *card1Header = new QHBoxLayout();
    card1Header->setContentsMargins(0, 0, 0, 0);
    card1Header->setSpacing(metrics::kSpace1);

    auto *card1Title = new QLabel(QStringLiteral("本次压缩方式"), strategyCard_);
    card1Title->setProperty("role", QStringLiteral("cardTitle"));

    card1Title->setToolTip(QStringLiteral("决定 Seed 与归档的每一个字节"));

    strategyOverrideBadge_ = new QLabel(QStringLiteral("已覆盖"), strategyCard_);
    strategyOverrideBadge_->setProperty("badge", QStringLiteral("warn"));
    strategyOverrideBadge_->setVisible(false);

    card1Header->addWidget(card1Title);
    card1Header->addWidget(strategyOverrideBadge_);
    card1Header->addStretch(1);
    card1Layout->addLayout(card1Header);

    strategyWidget_ = new CompressionStrategyWidget(true, strategyCard_);
    card1Layout->addWidget(strategyWidget_);
    scrollLayout->addWidget(strategyCard_);

    // Card 2: Runtime options (never affects Seed)
    runtimeCard_ = new QFrame(scrollContent);
    runtimeCard_->setProperty("card", true);
    runtimeCard_->setProperty("overridden", false);

    auto *card2Layout = new QVBoxLayout(runtimeCard_);
    card2Layout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                    metrics::kSpace3);
    card2Layout->setSpacing(metrics::kSpace2);

    auto *card2Header = new QHBoxLayout();
    card2Header->setContentsMargins(0, 0, 0, 0);
    card2Header->setSpacing(metrics::kSpace1);

    runtimeFoldButton_ = new QPushButton(runtimeCard_);
    runtimeFoldButton_->setProperty("variant", QStringLiteral("ghost"));
    runtimeFoldButton_->setProperty("size", QStringLiteral("sm"));
    runtimeFoldButton_->setIconSize(QSize(12, 12));
    runtimeFoldButton_->setFixedSize(28, 24);
    runtimeFoldButton_->setCursor(Qt::PointingHandCursor);
    runtimeFoldButton_->setAccessibleName(QStringLiteral("展开或收起本次运行参数"));
    runtimeFoldButton_->setToolTip(QStringLiteral("展开或收起本次运行参数"));

    runtimeTitleLabel_ = new QLabel(QStringLiteral("本次运行参数"), runtimeCard_);
    runtimeTitleLabel_->setProperty("role", QStringLiteral("cardTitle"));
    runtimeTitleLabel_->setCursor(Qt::PointingHandCursor);
    runtimeTitleLabel_->installEventFilter(this);

    runtimeTitleLabel_->setToolTip(QStringLiteral("只影响速度与限额，不改变归档内容"));

    runtimeOverrideBadge_ = new QLabel(QStringLiteral("已覆盖"), runtimeCard_);
    runtimeOverrideBadge_->setProperty("badge", QStringLiteral("warn"));
    runtimeOverrideBadge_->setVisible(false);

    card2Header->addWidget(runtimeFoldButton_, 0, Qt::AlignVCenter);
    card2Header->addWidget(runtimeTitleLabel_, 0, Qt::AlignVCenter);
    card2Header->addStretch(1);
    card2Header->addWidget(runtimeOverrideBadge_, 0, Qt::AlignVCenter);
    card2Layout->addLayout(card2Header);

    auto *runtimeStack = new QVBoxLayout();
    runtimeStack->setContentsMargins(0, 0, 0, 0);
    runtimeStack->setSpacing(0);

    runtimeCollapsedHint_ = new QLabel(runtimeCard_);
    runtimeCollapsedHint_->setTextFormat(Qt::PlainText);
    runtimeCollapsedHint_->setProperty("role", QStringLiteral("muted"));
    runtimeCollapsedHint_->setWordWrap(true);
    runtimeCollapsedHint_->setMinimumWidth(0);
    runtimeStack->addWidget(runtimeCollapsedHint_);

    runtimeBody_ = new QWidget(runtimeCard_);
    auto *runtimeBodyLayout = new QVBoxLayout(runtimeBody_);
    runtimeBodyLayout->setContentsMargins(0, metrics::kSpace1, 0, 0);
    runtimeBodyLayout->setSpacing(metrics::kSpace3);

    auto *runtimeGrid = new QGridLayout();
    runtimeGrid->setContentsMargins(0, 0, 0, 0);
    runtimeGrid->setHorizontalSpacing(metrics::kSpace2);
    runtimeGrid->setVerticalSpacing(metrics::kSpace1);
    runtimeGrid->setColumnStretch(0, 1);
    runtimeGrid->setColumnStretch(1, 1);

    packJobsCombo_ = makeComboBox(runtimeBody_);
    packJobsCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    packJobsCombo_->setMinimumWidth(0);
    packJobsCombo_->setAccessibleName(QStringLiteral("本次打包线程数"));
    memBudgetCombo_ = makeComboBox(runtimeBody_);
    memBudgetCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    memBudgetCombo_->setMinimumWidth(0);
    memBudgetCombo_->setAccessibleName(QStringLiteral("本次内存预算"));

    auto *packJobsLabel =
        makeFieldLabel(QStringLiteral("打包线程 (--jobs)"), runtimeBody_, packJobsCombo_);
    packJobsLabel->setWordWrap(true);
    packJobsLabel->setMinimumWidth(0);
    packJobsLabel->setAlignment(Qt::AlignLeft | Qt::AlignBottom);
    auto *memBudgetLabel =
        makeFieldLabel(QStringLiteral("内存预算"), runtimeBody_, memBudgetCombo_);
    memBudgetLabel->setWordWrap(true);
    memBudgetLabel->setMinimumWidth(0);
    memBudgetLabel->setAlignment(Qt::AlignLeft | Qt::AlignBottom);

    runtimeGrid->addWidget(packJobsLabel, 0, 0);
    runtimeGrid->addWidget(memBudgetLabel, 0, 1);
    runtimeGrid->addWidget(packJobsCombo_, 1, 0);
    runtimeGrid->addWidget(memBudgetCombo_, 1, 1);
    runtimeBodyLayout->addLayout(runtimeGrid);

    maxFilesEdit_ = new QLineEdit(runtimeBody_);
    maxFilesEdit_->setFont(monoFont());
    maxFilesEdit_->setPlaceholderText(QString::number(seedarc::experimental::default_max_files));
    maxFilesEdit_->setAccessibleName(QStringLiteral("本次最大文件数"));

    maxFilesHintLabel_ = new QLabel(runtimeBody_);
    maxFilesHintLabel_->setTextFormat(Qt::PlainText);
    maxFilesHintLabel_->setProperty("role", QStringLiteral("errorHint"));
    maxFilesHintLabel_->setWordWrap(true);
    maxFilesHintLabel_->setMinimumWidth(0);
    maxFilesHintLabel_->setVisible(false);

    auto *maxFilesGroup =
        makeFieldGroup(QStringLiteral("本次最大文件数 (--max-files)"), maxFilesEdit_, runtimeBody_);
    maxFilesGroup->addWidget(maxFilesHintLabel_);
    runtimeBodyLayout->addLayout(maxFilesGroup);

    runtimeSection_ = new CollapsibleSection(runtimeBody_, runtimeCard_);
    connect(runtimeSection_, &CollapsibleSection::progressChanged, this, [this](qreal progress) {
        runtimeChevronProgress_ = progress;
        if (runtimeFoldButton_ != nullptr) {
            runtimeFoldButton_->setIcon(
                makeRotatedChevronIcon(runtimeChevronProgress_, tokens_.iconMuted, 12));
        }
        if (runtimeCollapsedHint_ != nullptr && !runtimeExpanded_ && progress <= 0.001) {
            runtimeCollapsedHint_->setVisible(true);
        }
    });
    runtimeSection_->setExpandedImmediate(runtimeExpanded_);
    runtimeCollapsedHint_->setVisible(!runtimeExpanded_);
    runtimeStack->addWidget(runtimeSection_);
    card2Layout->addLayout(runtimeStack);
    scrollLayout->addWidget(runtimeCard_);

    // Card 3: Compact result summary (hidden until pack completes)
    resultCard_ = new QFrame(scrollContent);
    resultCard_->setProperty("card", true);
    resultCard_->setVisible(false);

    auto *resultLayout = new QVBoxLayout(resultCard_);
    resultLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                     metrics::kSpace3);
    resultLayout->setSpacing(metrics::kSpace2);

    auto *resultHeader = new QHBoxLayout();
    resultHeader->setContentsMargins(0, 0, 0, 0);
    resultHeader->setSpacing(metrics::kSpace2);
    auto *resultTitle = new QLabel(QStringLiteral("最近压缩结果"), resultCard_);
    resultTitle->setProperty("role", QStringLiteral("cardTitle"));
    resultRatioBadge_ = new QLabel(QStringLiteral("—"), resultCard_);
    resultRatioBadge_->setProperty("role", QStringLiteral("metric"));
    resultRatioBadge_->setToolTip(QStringLiteral("相对输入大小节省的空间"));
    resultHeader->addWidget(resultTitle);
    resultHeader->addStretch(1);
    resultHeader->addWidget(resultRatioBadge_);
    resultLayout->addLayout(resultHeader);

    resultPathValue_ = makeKvValue(resultCard_, true);
    resultSeedValue_ = makeKvValue(resultCard_, true);
    resultCountsValue_ = makeKvValue(resultCard_, false);
    resultSizeValue_ = makeKvValue(resultCard_, true);
    resultWorkersValue_ = makeKvValue(resultCard_);

    resultLayout->addLayout(makeKvRow(QStringLiteral("归档文件"), resultPathValue_, resultCard_));
    auto *seedRow = makeKvRow(QStringLiteral("规范 Seed"), resultSeedValue_, resultCard_);
    resultSeedKey_ = qobject_cast<QLabel *>(seedRow->itemAt(0)->widget());
    resultLayout->addLayout(seedRow);
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("文件 / 目录"), resultCountsValue_, resultCard_));
    resultLayout->addLayout(
        makeKvRow(QStringLiteral("原始 → 归档"), resultSizeValue_, resultCard_));
    auto *workersRow = makeKvRow(QStringLiteral("工作线程"), resultWorkersValue_, resultCard_);
    resultWorkersKey_ = qobject_cast<QLabel *>(workersRow->itemAt(0)->widget());
    resultLayout->addLayout(workersRow);

    openPackedButton_ = new QPushButton(QStringLiteral("在浏览页打开"), resultCard_);
    openPackedButton_->setProperty("size", QStringLiteral("sm"));
    resultLayout->addWidget(openPackedButton_);
    scrollLayout->addWidget(resultCard_);

    scrollLayout->addStretch(1);
    scrollArea->setWidget(scrollContent);
    paneLayout->addWidget(scrollArea, 1);

    // Fixed bottom: the primary action comes after the settings it uses (read top to bottom:
    // output, how to compress, then start).
    auto *ctrlBottom = new QWidget(pane);
    ctrlBottom->setObjectName(QStringLiteral("CtrlBottom"));
    ctrlBottom->setAttribute(Qt::WA_StyledBackground, true);
    auto *bottomLayout = new QVBoxLayout(ctrlBottom);
    bottomLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                     metrics::kSpace3);
    startPackButton_ = new QPushButton(QStringLiteral("开始压缩"), ctrlBottom);
    startPackButton_->setProperty("variant", QStringLiteral("primary"));
    startPackButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);
    startPackButton_->setIconSize(QSize(16, 16));
    bottomLayout->addWidget(startPackButton_);
    paneLayout->addWidget(ctrlBottom, 0);

    // Wire left pane signals
    connect(resetJobButton_, &QPushButton::clicked, this, &PackPage::resetJobToDefaults);
    connect(browseOutputButton_, &QPushButton::clicked, this, &PackPage::onBrowseOutputClicked);
    connect(outputPathEdit_, &QLineEdit::textChanged, this, [this]() { updateActionStates(); });
    // A name typed with an archive extension picks that format, as the command line does.
    connect(outputPathEdit_, &QLineEdit::textEdited, this,
            [this](const QString &text) { selectFormatForName(text); });
    connect(formatCombo_, &QComboBox::currentIndexChanged, this, [this]() {
        if (!updatingUi_) {
            const QString path = outputPathEdit_->text().trimmed();
            if (!path.isEmpty()) {
                const QString renamed = QDir::toNativeSeparators(withFormatExtension(path));
                if (renamed != path) {
                    outputPathEdit_->setText(renamed);
                }
            }
        }
        updateFormatHint();
        updateEncryptionControls();
        updateActionStates();
        emit jobStateChanged();
    });
    connect(encryptCheck_, &QCheckBox::toggled, this, [this]() { updateEncryptionControls(); });
    connect(startPackButton_, &QPushButton::clicked, this, &PackPage::onStartPackClicked);
    connect(openPackedButton_, &QPushButton::clicked, this, [this]() {
        if (!running_ && !lastPackedArchivePath_.isEmpty()) {
            emit openArchiveRequested(lastPackedArchivePath_);
        }
    });

    connect(strategyWidget_, &CompressionStrategyWidget::configChanged, this, [this]() {
        updateFormatHint();
        updateOverrideVisuals();
        updateActionStates();
        emit jobStateChanged();
    });

    connect(runtimeFoldButton_, &QPushButton::clicked, this, [this]() {
        runtimeExpanded_ = !runtimeExpanded_;
        if (runtimeExpanded_) {
            runtimeCollapsedHint_->setVisible(false);
        }
        if (runtimeSection_ != nullptr) {
            runtimeSection_->setExpanded(runtimeExpanded_);
        } else {
            runtimeCollapsedHint_->setVisible(!runtimeExpanded_);
        }
        updateRuntimeToggleVisual();
    });

    auto onRuntimeEdited = [this]() {
        if (updatingUi_) {
            return;
        }
        const bool maxFilesValid = parsedMaxFiles().has_value();
        maxFilesEdit_->setProperty("invalid", !maxFilesValid);
        repolish(maxFilesEdit_);
        if (maxFilesValid) {
            maxFilesHintLabel_->setVisible(false);
        } else {
            maxFilesHintLabel_->setText(
                QStringLiteral("最大文件数无效：请输入 1 至 %1 之间的整数。")
                    .arg(seedarc::experimental::max_archive_files));
            maxFilesHintLabel_->setVisible(true);
        }
        updateOverrideVisuals();
        updateRuntimeToggleVisual();
        updateActionStates();
        emit jobStateChanged();
    };
    connect(packJobsCombo_, &QComboBox::currentIndexChanged, this,
            [onRuntimeEdited](int) { onRuntimeEdited(); });
    connect(memBudgetCombo_, &QComboBox::currentIndexChanged, this,
            [onRuntimeEdited](int) { onRuntimeEdited(); });
    connect(maxFilesEdit_, &QLineEdit::textChanged, this,
            [onRuntimeEdited](const QString &) { onRuntimeEdited(); });

    return pane;
}

QWidget *PackPage::createRightCanvasPane() {
    auto *canvas = new QWidget(this);
    canvas->setObjectName(QStringLiteral("CanvasPane"));
    canvas->setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(canvas);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Top action bar (controls left-aligned; middle-right stays open for window dragging)
    auto *bar = new QWidget(canvas);
    bar->setObjectName(QStringLiteral("CanvasBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(metrics::kTopBarMinHeight);

    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace1,
                                  metrics::kSpace3 + metrics::kCaptionControlsWidth,
                                  metrics::kSpace1);
    barLayout->setSpacing(metrics::kSpace2);

    addFilesButton_ = new QPushButton(QStringLiteral("添加文件…"), bar);
    addFilesButton_->setProperty("size", QStringLiteral("sm"));
    addFilesButton_->setIconSize(QSize(14, 14));

    addFolderButton_ = new QPushButton(QStringLiteral("添加文件夹…"), bar);
    addFolderButton_->setProperty("size", QStringLiteral("sm"));
    addFolderButton_->setIconSize(QSize(14, 14));

    queueActionSep_ = new QFrame(bar);
    queueActionSep_->setFrameShape(QFrame::VLine);
    queueActionSep_->setObjectName(QStringLiteral("NavSeparator"));
    queueActionSep_->setFixedHeight(18);

    removeSelectedButton_ = new QPushButton(QStringLiteral("移除所选"), bar);
    removeSelectedButton_->setProperty("variant", QStringLiteral("ghost"));
    removeSelectedButton_->setProperty("size", QStringLiteral("sm"));

    clearQueueButton_ = new QPushButton(QStringLiteral("清空"), bar);
    clearQueueButton_->setProperty("variant", QStringLiteral("ghost"));
    clearQueueButton_->setProperty("size", QStringLiteral("sm"));

    queueCountBadge_ = new QLabel(QStringLiteral("0 项"), bar);
    queueCountBadge_->setProperty("badge", QStringLiteral("neutral"));
    queueCountBadge_->setFont(uiFont());

    barLayout->addWidget(addFilesButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(addFolderButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(queueActionSep_, 0, Qt::AlignVCenter);
    barLayout->addWidget(removeSelectedButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(clearQueueButton_, 0, Qt::AlignVCenter);
    barLayout->addWidget(queueCountBadge_, 0, Qt::AlignVCenter);
    barLayout->addStretch(1);
    layout->addWidget(bar, 0);

    // Stacked empty prompt + queue table
    canvasStack_ = new QStackedWidget(canvas);

    auto *emptyPage = new QWidget(canvasStack_);
    auto *emptyLayout = new QVBoxLayout(emptyPage);
    emptyLayout->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                    metrics::kSpace8);

    dropFrame_ = new QFrame(emptyPage);
    dropFrame_->setProperty("dropWell", true);
    dropFrame_->setProperty("dragActive", false);
    dropFrame_->setMinimumWidth(360);
    dropFrame_->setMaximumWidth(460);
    auto *dropInner = new QVBoxLayout(dropFrame_);
    dropInner->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                  metrics::kSpace8);
    dropInner->setSpacing(metrics::kSpace3);

    emptyDropIconLabel_ = new QLabel(dropFrame_);
    emptyDropIconLabel_->setAlignment(Qt::AlignCenter);
    emptyDropIconLabel_->setFixedSize(36, 36);

    emptyDropTitle_ = new QLabel(QStringLiteral("拖放文件或文件夹到此处"), dropFrame_);
    emptyDropTitle_->setAlignment(Qt::AlignCenter);
    emptyDropTitle_->setProperty("role", QStringLiteral("title"));

    auto *emptySub = new QLabel(QStringLiteral("支持单文件、多文件与文件夹混合打包"), dropFrame_);
    emptySub->setAlignment(Qt::AlignCenter);
    emptySub->setProperty("role", QStringLiteral("muted"));
    emptySub->setWordWrap(true);

    auto *ctaRow = new QHBoxLayout();
    ctaRow->setContentsMargins(0, metrics::kSpace1, 0, 0);
    ctaRow->setSpacing(metrics::kSpace2);

    emptyAddFilesButton_ = new QPushButton(QStringLiteral("添加文件…"), dropFrame_);
    emptyAddFilesButton_->setProperty("variant", QStringLiteral("primary"));
    emptyAddFilesButton_->setIconSize(QSize(14, 14));

    emptyAddFolderButton_ = new QPushButton(QStringLiteral("添加文件夹…"), dropFrame_);
    emptyAddFolderButton_->setIconSize(QSize(14, 14));

    ctaRow->addStretch(1);
    ctaRow->addWidget(emptyAddFilesButton_);
    ctaRow->addWidget(emptyAddFolderButton_);
    ctaRow->addStretch(1);

    dropInner->addWidget(emptyDropIconLabel_, 0, Qt::AlignCenter);
    dropInner->addWidget(emptyDropTitle_);
    dropInner->addWidget(emptySub);
    dropInner->addLayout(ctaRow);

    emptyLayout->addStretch(1);
    emptyLayout->addWidget(dropFrame_, 0, Qt::AlignCenter);
    emptyLayout->addStretch(1);

    queueTable_ = new QTableView(canvasStack_);
    queueTable_->setProperty("dragActive", false);
    queueTable_->setModel(queueModel_);
    queueTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    queueTable_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    queueTable_->setAlternatingRowColors(true);
    queueTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    queueTable_->setWordWrap(false);
    queueTable_->setShowGrid(false);
    queueTable_->verticalHeader()->setVisible(false);
    queueTable_->verticalHeader()->setDefaultSectionSize(32);
    queueTable_->setAccessibleName(QStringLiteral("待压缩输入清单"));
    queueTable_->installEventFilter(this);
    installFullRowHover(queueTable_);

    auto *header = queueTable_->horizontalHeader();
    header->setStretchLastSection(false);
    header->setHighlightSections(false);
    header->setSectionResizeMode(PackQueueModel::ColumnKind, QHeaderView::Interactive);
    header->setSectionResizeMode(PackQueueModel::ColumnArchivePath, QHeaderView::Interactive);
    header->setSectionResizeMode(PackQueueModel::ColumnSourcePath, QHeaderView::Stretch);
    header->setSectionResizeMode(PackQueueModel::ColumnSize, QHeaderView::Interactive);

    queueTable_->setColumnWidth(PackQueueModel::ColumnKind, kColKindWidth);
    queueTable_->setColumnWidth(PackQueueModel::ColumnArchivePath, kColArchivePathWidth);
    queueTable_->setColumnWidth(PackQueueModel::ColumnSize, kColSizeWidth);

    canvasStack_->addWidget(emptyPage);
    canvasStack_->addWidget(queueTable_);
    canvasStack_->setCurrentIndex(0);
    layout->addWidget(canvasStack_, 1);

    // Bottom queue summary bar
    queueSummaryBar_ = new QWidget(canvas);
    queueSummaryBar_->setObjectName(QStringLiteral("QueueSummaryBar"));
    queueSummaryBar_->setAttribute(Qt::WA_StyledBackground, true);

    auto *summaryLayout = new QHBoxLayout(queueSummaryBar_);
    summaryLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace2, metrics::kSpace4,
                                      metrics::kSpace2);
    summaryLayout->setSpacing(metrics::kSpace3);

    queueRuleLabel_ = new QLabel(queueSummaryBar_);
    queueRuleLabel_->setTextFormat(Qt::PlainText);
    queueRuleLabel_->setProperty("role", QStringLiteral("secondary"));
    queueRuleLabel_->setWordWrap(true);

    queueTotalLabel_ = new QLabel(QStringLiteral("合计 0 B"), queueSummaryBar_);
    queueTotalLabel_->setTextFormat(Qt::PlainText);
    queueTotalLabel_->setFont(uiFont());
    queueTotalLabel_->setProperty("role", QStringLiteral("secondary"));

    summaryLayout->addWidget(queueRuleLabel_, 1);
    summaryLayout->addWidget(queueTotalLabel_, 0);
    layout->addWidget(queueSummaryBar_, 0);

    // Wire right canvas signals
    connect(addFilesButton_, &QPushButton::clicked, this, &PackPage::onAddFilesClicked);
    connect(addFolderButton_, &QPushButton::clicked, this, &PackPage::onAddFolderClicked);
    connect(emptyAddFilesButton_, &QPushButton::clicked, this, &PackPage::onAddFilesClicked);
    connect(emptyAddFolderButton_, &QPushButton::clicked, this, &PackPage::onAddFolderClicked);
    connect(removeSelectedButton_, &QPushButton::clicked, this, &PackPage::onRemoveSelectedClicked);
    connect(clearQueueButton_, &QPushButton::clicked, this, &PackPage::onClearQueueClicked);
    connect(queueModel_, &PackQueueModel::queueChanged, this, [this]() {
        updateQueueVisuals();
        updateActionStates();
    });
    connect(queueTable_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this]() { updateActionStates(); });

    return canvas;
}

void PackPage::populateRuntimeCombos() {
    populateJobCombo(packJobsCombo_, QStringLiteral("auto (自动)"));
    populateMemBudgetCombo(memBudgetCombo_);
}

void PackPage::applyRuntimeToWidgets(const RuntimeConfig &runtime) {
    updatingUi_ = true;

    selectJobCombo(packJobsCombo_, runtime.packJobs);
    selectMemBudgetCombo(memBudgetCombo_, runtime.memoryBudgetBytes);

    maxFilesEdit_->setText(QString::number(runtime.maxFiles));
    maxFilesEdit_->setProperty("invalid", false);
    repolish(maxFilesEdit_);
    maxFilesHintLabel_->setVisible(false);

    updatingUi_ = false;
}

void PackPage::initializeDefaults(const AppSettings &defaults) {
    defaultCompression_ = defaults.compression;
    defaultRuntime_ = defaults.runtime;
    strategyWidget_->setConfig(defaultCompression_);
    applyRuntimeToWidgets(defaultRuntime_);
    updateOverrideVisuals();
    updateRuntimeToggleVisual();
    updateActionStates();
}

void PackPage::syncDefaults(const AppSettings &previousDefaults, const AppSettings &newDefaults) {
    const bool compMatchedPrev = (strategyWidget_->config() == previousDefaults.compression);
    const bool runMatchedPrev = parsedMaxFiles().has_value() &&
                                currentRuntimeConfig().packRuntimeEquals(previousDefaults.runtime);

    defaultCompression_ = newDefaults.compression;
    defaultRuntime_ = newDefaults.runtime;

    if (compMatchedPrev) {
        strategyWidget_->setConfig(newDefaults.compression);
    }
    if (runMatchedPrev) {
        applyRuntimeToWidgets(newDefaults.runtime);
    }

    updateOverrideVisuals();
    updateRuntimeToggleVisual();
    updateActionStates();
    emit jobStateChanged();
}

void PackPage::resetJobToDefaults() {
    strategyWidget_->setConfig(defaultCompression_);
    applyRuntimeToWidgets(defaultRuntime_);
    updateOverrideVisuals();
    updateRuntimeToggleVisual();
    updateActionStates();
    emit jobStateChanged();
}

void PackPage::setRunning(bool running) {
    running_ = running;
    if (running) {
        setDragActive(false);
    }
    outputPathEdit_->setEnabled(!running);
    browseOutputButton_->setEnabled(!running);
    formatCombo_->setEnabled(!running);
    encryptCheck_->setEnabled(!running);
    encryptNamesCheck_->setEnabled(!running && encryptCheck_->isChecked());
    resetJobButton_->setEnabled(!running);
    strategyWidget_->setControlsEnabled(!running);
    packJobsCombo_->setEnabled(!running);
    memBudgetCombo_->setEnabled(!running);
    maxFilesEdit_->setEnabled(!running);
    addFilesButton_->setEnabled(!running);
    addFolderButton_->setEnabled(!running);
    emptyAddFilesButton_->setEnabled(!running);
    emptyAddFolderButton_->setEnabled(!running);
    openPackedButton_->setEnabled(!running && !lastPackedArchivePath_.isEmpty());
    updateActionStates();
}

void PackPage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    configureLineEditClearIcon(outputPathEdit_, tokens_);
    startPackButton_->setIcon(makeIcon(IconKind::Pack, tokens_.accentText, 16));
    addFilesButton_->setIcon(makeIcon(IconKind::Plus, tokens_.iconMuted, 14));
    addFolderButton_->setIcon(makeIcon(IconKind::Plus, tokens_.iconMuted, 14));
    emptyDropIconLabel_->setPixmap(makeIcon(IconKind::Archive, tokens_.iconMuted, 32)
                                       .pixmap(QSize(32, 32), devicePixelRatioF()));
    emptyAddFilesButton_->setIcon(makeIcon(IconKind::Plus, tokens_.accentText, 14));
    emptyAddFolderButton_->setIcon(makeIcon(IconKind::Folder, tokens_.iconMuted, 14));
    strategyWidget_->applyThemeColors(tokens_);
    updateRuntimeToggleVisual();
}

void PackPage::showPackResult(const QString &outputArchivePath,
                              const seedarc::experimental::PackSummary &summary) {
    lastPackedArchivePath_ = outputArchivePath;
    setResultLabels(true);
    const QString ratioText = QStringLiteral("节省 %1").arg(
        formatSavedPercent(summary.archive_bytes, summary.input_bytes));

    resultRatioBadge_->setText(ratioText);
    const QFileInfo fi(outputArchivePath);
    resultPathValue_->setText(fi.fileName().isEmpty() ? outputArchivePath : fi.fileName());
    resultPathValue_->setToolTip(plainToolTip(outputArchivePath));
    resultSeedValue_->setText(formatSeedHex(summary.recipe_seed));
    resultCountsValue_->setText(QStringLiteral("%1 文件 / %2 空目录 / %3 帧")
                                    .arg(summary.files)
                                    .arg(summary.empty_directories)
                                    .arg(summary.frames));
    resultSizeValue_->setText(QStringLiteral("%1 → %2").arg(formatBytes(summary.input_bytes),
                                                            formatBytes(summary.archive_bytes)));

    QString workersText = QStringLiteral("%1 线程").arg(summary.jobs.workers);
    if (summary.jobs.automatic && !summary.jobs.limited_by.empty()) {
        workersText.append(
            QStringLiteral("（自动 · %1）").arg(fromArchivePath(summary.jobs.limited_by)));
    }
    resultWorkersValue_->setText(workersText);

    openPackedButton_->setEnabled(!running_ && !lastPackedArchivePath_.isEmpty());
    resultCard_->setVisible(true);
}

void PackPage::showForeignPackResult(const QString &outputArchivePath,
                                     const seedarc::experimental::ForeignCreateSummary &summary) {
    lastPackedArchivePath_ = outputArchivePath;
    setResultLabels(false);
    resultRatioBadge_->setText(QStringLiteral("节省 %1").arg(
        formatSavedPercent(summary.archive_bytes, summary.input_bytes)));
    const QFileInfo fi(outputArchivePath);
    resultPathValue_->setText(fi.fileName().isEmpty() ? outputArchivePath : fi.fileName());
    resultPathValue_->setToolTip(plainToolTip(outputArchivePath));
    const QString label = formatLabel(summary.layers);
    resultSeedValue_->setText(summary.layers.outer == seedarc::experimental::ForeignFormat::tar &&
                                      !summary.layers.inner
                                  ? QStringLiteral("%1 · 不压缩").arg(label)
                                  : QStringLiteral("%1 · 级别 %2").arg(label).arg(summary.level));
    resultCountsValue_->setText(
        QStringLiteral("%1 文件 / %2 目录").arg(summary.files).arg(summary.directories));
    resultSizeValue_->setText(QStringLiteral("%1 → %2").arg(formatBytes(summary.input_bytes),
                                                            formatBytes(summary.archive_bytes)));
    resultWorkersValue_->setText(QStringLiteral("无（不是 SeedArc 归档）"));
    openPackedButton_->setEnabled(!running_ && !lastPackedArchivePath_.isEmpty());
    resultCard_->setVisible(true);
}

void PackPage::setResultLabels(bool seedArc) {
    if (resultSeedKey_ != nullptr) {
        resultSeedKey_->setText(seedArc ? QStringLiteral("规范 Seed") : QStringLiteral("格式"));
    }
    if (resultWorkersKey_ != nullptr) {
        resultWorkersKey_->setText(seedArc ? QStringLiteral("工作线程") : QStringLiteral("Seed"));
    }
}

void PackPage::updateEncryptionControls() {
    using seedarc::experimental::ForeignFormat;
    const auto format = currentForeignFormat();
    const bool zip = format && !format->inner && format->outer == ForeignFormat::zip;
    const bool seven = format && !format->inner && format->outer == ForeignFormat::seven_zip;
    encryptCheck_->setVisible(zip || seven);
    encryptNamesCheck_->setVisible(seven);
    encryptNamesCheck_->setEnabled(!running_ && encryptCheck_->isChecked());
}

bool PackPage::encryptionRequested() const {
    using seedarc::experimental::ForeignFormat;
    const auto format = currentForeignFormat();
    return format && !format->inner &&
           (format->outer == ForeignFormat::zip || format->outer == ForeignFormat::seven_zip) &&
           encryptCheck_->isChecked();
}

std::optional<seedarc::experimental::ForeignLayers> PackPage::currentForeignFormat() const {
    const QString name = formatCombo_->currentData().toString();
    if (name.isEmpty()) {
        return std::nullopt;
    }
    return seedarc::experimental::parse_foreign_format(name.toStdString());
}

QString PackPage::withFormatExtension(QString path) const {
    path = path.trimmed();
    if (path.isEmpty()) {
        return path;
    }
    const auto format = currentForeignFormat();
    if (format) {
        if (seedarc::experimental::foreign_format_for_name(toFsPath(path)) == format) {
            return path; // .tgz stays .tgz
        }
    } else if (path.endsWith(QStringLiteral(".sarc"), Qt::CaseInsensitive)) {
        return path;
    }
    for (const char *extension : kArchiveExtensions) {
        const QString ext = QString::fromLatin1(extension);
        if (path.size() > ext.size() && path.endsWith(ext, Qt::CaseInsensitive)) {
            path.chop(ext.size());
            break;
        }
    }
    return path + (format ? QStringLiteral(".") + formatLabel(*format) : QStringLiteral(".sarc"));
}

void PackPage::selectFormatForName(const QString &path) {
    const QString trimmed = path.trimmed();
    int index = -1;
    if (trimmed.endsWith(QStringLiteral(".sarc"), Qt::CaseInsensitive)) {
        index = 0;
    } else if (const auto format =
                   seedarc::experimental::foreign_format_for_name(toFsPath(trimmed));
               format) {
        index = formatCombo_->findData(formatLabel(*format));
    }
    if (index >= 0 && index != formatCombo_->currentIndex()) {
        updatingUi_ = true; // the name already has its extension
        formatCombo_->setCurrentIndex(index);
        updatingUi_ = false;
    }
}

void PackPage::updateFormatHint() {
    const auto format = currentForeignFormat();
    if (!format) {
        formatHint_->clear();
        formatHint_->setVisible(false);
        return;
    }
    const CompressionConfig config = strategyWidget_->config();
    QString text;
    bool problem = false;
    if (!config.customRecipeOrSeed.trimmed().isEmpty()) {
        text = QStringLiteral("自定义配方或 Seed 只用于 SeedArc 归档；%1 请改选一个档位。")
                   .arg(formatLabel(*format));
        problem = true;
    } else {
        const auto level =
            seedarc::experimental::foreign_level(*format, config.tierName.toStdString());
        if (format->outer == seedarc::experimental::ForeignFormat::tar && !format->inner) {
            text = QStringLiteral("tar 只打包不压缩。");
        } else if (level) {
            text = QStringLiteral("档位 %1 → %2 级别 %3。")
                       .arg(config.tierName, formatLabel(*format))
                       .arg(*level);
        }
        if (isSingleStream(*format)) {
            text +=
                QStringLiteral("只能压缩一个文件，文件夹请用 tar.%1。").arg(formatLabel(*format));
        }
        text += QStringLiteral(
            "不记录 Seed；约束、内存预算与精确时间只用于 SeedArc 归档。权限记为 0644 / 0755。");
    }
    formatHint_->setProperty("role",
                             problem ? QStringLiteral("errorHint") : QStringLiteral("muted"));
    repolish(formatHint_);
    formatHint_->setText(text);
    formatHint_->setVisible(true);
}

CompressionConfig PackPage::currentCompressionConfig() const { return strategyWidget_->config(); }

RuntimeConfig PackPage::currentRuntimeConfig() const {
    RuntimeConfig rt = defaultRuntime_;
    if (packJobsCombo_->currentIndex() > 0) {
        rt.packJobs = packJobsCombo_->currentData(Qt::UserRole).toUInt();
    } else {
        rt.packJobs = std::nullopt;
    }

    if (memBudgetCombo_->currentIndex() > 0) {
        rt.memoryBudgetBytes =
            static_cast<std::uint64_t>(memBudgetCombo_->currentData(Qt::UserRole).toULongLong());
    } else {
        rt.memoryBudgetBytes = std::nullopt;
    }

    if (const auto parsed = parsedMaxFiles(); parsed.has_value()) {
        rt.maxFiles = *parsed;
    }
    return rt;
}

CompressionResolution PackPage::currentCompressionResolution() const {
    return strategyWidget_->lastResolution();
}

bool PackPage::isCompressionOverridden() const {
    return strategyWidget_->config() != defaultCompression_;
}

bool PackPage::isRuntimeOverridden() const {
    return !parsedMaxFiles().has_value() ||
           !currentRuntimeConfig().packRuntimeEquals(defaultRuntime_);
}

std::optional<std::uint64_t> PackPage::parsedMaxFiles() const {
    const QString text = maxFilesEdit_->text().trimmed();
    if (text.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const qulonglong val = text.toULongLong(&ok);
    if (!ok || val < 1ULL || val > seedarc::experimental::max_archive_files) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(val);
}

void PackPage::setDragActive(bool active) {
    if (dragActive_ == active) {
        return;
    }
    dragActive_ = active;
    if (dropFrame_ != nullptr) {
        dropFrame_->setProperty("dragActive", active);
        repolish(dropFrame_);
    }
    if (queueTable_ != nullptr) {
        queueTable_->setProperty("dragActive", active);
        repolish(queueTable_);
    }
    if (emptyDropTitle_ != nullptr) {
        emptyDropTitle_->setText(active ? QStringLiteral("松开即可添加到待压缩清单")
                                        : QStringLiteral("拖放文件或文件夹到此处"));
    }
}

void PackPage::dragEnterEvent(QDragEnterEvent *event) {
    if (event == nullptr) {
        return;
    }
    if (running_ || !event->mimeData()->hasUrls()) {
        setDragActive(false);
        event->ignore();
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            event->acceptProposedAction();
            setDragActive(true);
            return;
        }
    }
    setDragActive(false);
    event->ignore();
}

void PackPage::dragLeaveEvent(QDragLeaveEvent *event) {
    setDragActive(false);
    QWidget::dragLeaveEvent(event);
}

void PackPage::dropEvent(QDropEvent *event) {
    setDragActive(false);
    if (running_ || event == nullptr || !event->mimeData()->hasUrls()) {
        return;
    }
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            const QString local = url.toLocalFile();
            if (!local.isEmpty()) {
                paths.push_back(QDir::toNativeSeparators(local));
            }
        }
    }
    if (!paths.isEmpty()) {
        addInputPaths(paths);
        event->acceptProposedAction();
    }
}

bool PackPage::eventFilter(QObject *watched, QEvent *event) {
    if (watched == runtimeTitleLabel_ && event != nullptr &&
        event->type() == QEvent::MouseButtonRelease) {
        const auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() == Qt::LeftButton && runtimeFoldButton_ != nullptr) {
            runtimeFoldButton_->click();
            return true;
        }
    }
    if (watched == queueTable_ && !running_ && event != nullptr &&
        event->type() == QEvent::KeyPress) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Delete || keyEvent->key() == Qt::Key_Backspace) {
            onRemoveSelectedClicked();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void PackPage::addInputPaths(const QStringList &paths) {
    const AddPathsResult res = queueModel_->addPathsDetailed(paths);
    QStringList skippedParts;
    if (res.skippedReparseOrSymlink > 0) {
        skippedParts.push_back(
            QStringLiteral("已忽略 %1 个符号链接或重解析点（SeedArc 拒绝此类输入）")
                .arg(res.skippedReparseOrSymlink));
    }
    if (res.skippedMissingOrUnsupported > 0) {
        skippedParts.push_back(QStringLiteral("已忽略 %1 个不存在或不支持的路径")
                                   .arg(res.skippedMissingOrUnsupported));
    }
    queueNotice_ = skippedParts.join(QStringLiteral("；"));

    if (res.added > 0) {
        maybeSuggestOutputPath();
    }
    updateQueueVisuals();
    updateActionStates();
}

void PackPage::maybeSuggestOutputPath() {
    if (!outputPathEdit_->text().trimmed().isEmpty() || queueModel_->rowCount() == 0) {
        return;
    }
    const auto &items = queueModel_->items();
    if (items.empty()) {
        return;
    }
    const QFileInfo firstInfo(items[0].sourcePath);
    const QString parentDir = firstInfo.absolutePath();
    if (parentDir.isEmpty()) {
        return;
    }
    const QString suggestedName = queueModel_->suggestedArchiveName();
    const std::filesystem::path candidate = toFsPath(parentDir) / toFsPath(suggestedName);
    const QString candidateStr =
        QDir::toNativeSeparators(withFormatExtension(fromFsPath(candidate)));
    if (!fsPathExists(candidateStr)) {
        outputPathEdit_->setText(candidateStr);
    }
}

void PackPage::updateOverrideVisuals() {
    const bool compOv = isCompressionOverridden();
    const bool runOv = isRuntimeOverridden();
    const bool anyOv = compOv || runOv;

    setCardOverridden(strategyCard_, compOv);
    setCardOverridden(runtimeCard_, runOv);
    // One label for the page (the heading badge); each card's left edge says which one.
    strategyOverrideBadge_->setVisible(false);
    runtimeOverrideBadge_->setVisible(false);
    overrideBadge_->setVisible(anyOv);

    resetJobButton_->setVisible(anyOv);
}

void PackPage::updateRuntimeToggleVisual() {
    runtimeFoldButton_->setIcon(
        makeRotatedChevronIcon(runtimeChevronProgress_, tokens_.iconMuted, 12));

    const RuntimeConfig rt = currentRuntimeConfig();
    const QString jobsText =
        rt.packJobs.has_value() ? QString::number(*rt.packJobs) : QStringLiteral("auto");
    const QString memText = rt.memoryBudgetBytes.has_value()
                                ? formatCompactByteLimit(*rt.memoryBudgetBytes)
                                : QStringLiteral("按档位默认");

    if (!parsedMaxFiles().has_value()) {
        runtimeCollapsedHint_->setProperty("role", QStringLiteral("errorHint"));
        repolish(runtimeCollapsedHint_);
        runtimeCollapsedHint_->setText(
            QStringLiteral("最大文件数无效（需 1–%1），请展开修正后才能开始压缩")
                .arg(seedarc::experimental::max_archive_files));
        return;
    }

    runtimeCollapsedHint_->setProperty("role", QStringLiteral("muted"));
    repolish(runtimeCollapsedHint_);
    runtimeCollapsedHint_->setText(QStringLiteral("线程 %1 · 内存 %2").arg(jobsText, memText));
}

void PackPage::updateQueueVisuals() {
    const int count = queueModel_->rowCount();
    const bool hasItems = (count > 0);
    queueCountBadge_->setText(QStringLiteral("%1 项").arg(count));
    queueCountBadge_->setVisible(hasItems);
    queueActionSep_->setVisible(hasItems);
    // While the empty state shows its own large add buttons, the bar's copies stay hidden.
    addFilesButton_->setVisible(hasItems);
    addFolderButton_->setVisible(hasItems);
    removeSelectedButton_->setVisible(hasItems);
    clearQueueButton_->setVisible(hasItems);
    queueSummaryBar_->setVisible(hasItems || !queueNotice_.isEmpty());
    queueTotalLabel_->setVisible(hasItems);
    canvasStack_->setCurrentIndex(hasItems ? 1 : 0);

    const bool scanning = queueModel_->isScanning();
    const QString totalStr = formatBytes(queueModel_->totalSizeBytes());
    if (scanning) {
        queueTotalLabel_->setText(QStringLiteral("合计 %1（统计中…）").arg(totalStr));
    } else {
        queueTotalLabel_->setText(queueModel_->anyScanTruncated()
                                      ? QStringLiteral("合计 %1+").arg(totalStr)
                                      : QStringLiteral("合计 %1").arg(totalStr));
    }

    if (queueModel_->hasCollisions()) {
        queueRuleLabel_->setProperty("role", QStringLiteral("errorHint"));
        repolish(queueRuleLabel_);
        queueRuleLabel_->setText(QStringLiteral(
            "检测到归档内路径冲突（存在同名条目或多项输入包含根目录），请先移除冲突项。"));
        queueRuleLabel_->setVisible(true);
    } else if (!queueNotice_.isEmpty()) {
        queueRuleLabel_->setProperty("role", QStringLiteral("errorHint"));
        repolish(queueRuleLabel_);
        queueRuleLabel_->setText(queueNotice_);
        queueRuleLabel_->setVisible(true);
    } else {
        queueRuleLabel_->clear();
        queueRuleLabel_->setVisible(false);
    }

    if (hasItems) {
        const QString suffix =
            scanning ? QStringLiteral("…")
                     : (queueModel_->anyScanTruncated() ? QStringLiteral("+") : QString());
        startPackButton_->setText(
            QStringLiteral("开始压缩 (%1 项 · %2%3)").arg(count).arg(totalStr, suffix));
    } else {
        startPackButton_->setText(QStringLiteral("开始压缩"));
    }
}

void PackPage::updateActionStates() {
    const int count = queueModel_->rowCount();
    const bool hasSelection =
        queueTable_->selectionModel() != nullptr &&
        !queueTable_->selectionModel()->selectedRows(PackQueueModel::ColumnKind).isEmpty();

    removeSelectedButton_->setEnabled(!running_ && hasSelection);
    clearQueueButton_->setEnabled(!running_ && count > 0);

    const bool ready = !running_ && count > 0 && !queueModel_->hasCollisions() &&
                       !outputPathEdit_->text().trimmed().isEmpty() && strategyWidget_->isValid() &&
                       parsedMaxFiles().has_value();
    startPackButton_->setEnabled(ready);
}

void PackPage::onBrowseOutputClicked() {
    QString startPath = outputPathEdit_->text().trimmed();
    if (startPath.isEmpty()) {
        if (!queueModel_->items().empty()) {
            const QFileInfo fi(queueModel_->items()[0].sourcePath);
            const QString parent = fi.absolutePath();
            if (!parent.isEmpty()) {
                startPath = QDir::toNativeSeparators(
                    fromFsPath(toFsPath(parent) / toFsPath(queueModel_->suggestedArchiveName())));
            }
        }
        if (startPath.isEmpty()) {
            startPath = QDir::toNativeSeparators(fromFsPath(
                toFsPath(QDir::homePath()) / toFsPath(queueModel_->suggestedArchiveName())));
        }
        startPath = withFormatExtension(startPath);
    }

    const auto format = currentForeignFormat();
    const QString filter = format ? QStringLiteral("%1 归档 (*.%1)").arg(formatLabel(*format))
                                  : QStringLiteral("SeedArc 归档 (*.sarc)");
    const QString selected =
        QFileDialog::getSaveFileName(this, QStringLiteral("选择输出归档路径（新文件）"), startPath,
                                     filter, nullptr, QFileDialog::DontConfirmOverwrite);
    if (selected.isEmpty()) {
        return;
    }

    selectFormatForName(selected);
    const QString normalized = QDir::toNativeSeparators(withFormatExtension(selected));
    if (fsPathExists(normalized)) {
        showWarningDialog(
            this, QStringLiteral("输出文件已存在"),
            QStringLiteral("输出文件已存在：\n%1\n\nSeedArc 不会覆盖已有文件，请选择新的文件名。")
                .arg(normalized));
        return;
    }
    outputPathEdit_->setText(normalized);
}

void PackPage::onAddFilesClicked() {
    const QString startDir = queueModel_->items().empty()
                                 ? QDir::homePath()
                                 : QFileInfo(queueModel_->items().back().sourcePath).absolutePath();
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择要压缩的文件"), startDir, QStringLiteral("所有文件 (*)"));
    if (!files.isEmpty()) {
        addInputPaths(files);
    }
}

void PackPage::onAddFolderClicked() {
    const QString startDir = queueModel_->items().empty()
                                 ? QDir::homePath()
                                 : QFileInfo(queueModel_->items().back().sourcePath).absolutePath();
    const QString dir =
        QFileDialog::getExistingDirectory(this, QStringLiteral("选择要压缩的文件夹"), startDir);
    if (!dir.isEmpty()) {
        addInputPaths({QDir::toNativeSeparators(dir)});
    }
}

void PackPage::onRemoveSelectedClicked() {
    if (queueTable_->selectionModel() == nullptr) {
        return;
    }
    const QModelIndexList selected =
        queueTable_->selectionModel()->selectedRows(PackQueueModel::ColumnKind);
    if (selected.isEmpty()) {
        return;
    }
    QList<int> rows;
    rows.reserve(selected.size());
    for (const QModelIndex &idx : selected) {
        rows.push_back(idx.row());
    }
    queueModel_->removeRowsByIndices(rows);
}

void PackPage::onClearQueueClicked() {
    queueNotice_.clear();
    queueModel_->clear();
}

void PackPage::onStartPackClicked() {
    if (running_) {
        return;
    }
    if (queueModel_->rowCount() == 0) {
        showWarningDialog(this, QStringLiteral("待压缩清单为空"),
                          QStringLiteral("请先添加至少一个文件或文件夹。"));
        return;
    }
    if (queueModel_->hasCollisions()) {
        showWarningDialog(
            this, QStringLiteral("归档内路径冲突"),
            QStringLiteral(
                "待压缩清单中存在同名条目（不区分大小写）或多项输入包含根目录，请先移除冲突项。"));
        return;
    }
    if (!strategyWidget_->isValid()) {
        showWarningDialog(this, QStringLiteral("压缩策略无效"),
                          strategyWidget_->lastResolution().errorMessage);
        return;
    }
    const auto maxFilesOpt = parsedMaxFiles();
    if (!maxFilesOpt.has_value()) {
        showWarningDialog(this, QStringLiteral("最大文件数无效"),
                          QStringLiteral("请输入 1 至 %1 之间的整数。")
                              .arg(seedarc::experimental::max_archive_files));
        maxFilesEdit_->setFocus();
        return;
    }

    const auto format = currentForeignFormat();
    if (format) {
        if (!strategyWidget_->config().customRecipeOrSeed.trimmed().isEmpty()) {
            showWarningDialog(this, QStringLiteral("自定义配方不适用"),
                              QStringLiteral("自定义配方或 Seed 只用于 SeedArc 归档。\n压缩成 %1 "
                                             "时请在“本次压缩方式”里选择一个档位。")
                                  .arg(formatLabel(*format)));
            return;
        }
        const auto &items = queueModel_->items();
        if (isSingleStream(*format) &&
            (items.size() != 1 || items.front().kind != PackItemKind::File)) {
            showWarningDialog(this, QStringLiteral("只能压缩一个文件"),
                              QStringLiteral("%1 文件只能放一个文件。\n文件夹或多个文件请改用 "
                                             "tar.%1 或 zip、7z。")
                                  .arg(formatLabel(*format)));
            return;
        }
    }

    const QString rawOutput = outputPathEdit_->text().trimmed();
    if (rawOutput.isEmpty()) {
        showWarningDialog(this, QStringLiteral("未指定输出路径"),
                          QStringLiteral("请指定输出归档的文件路径。"));
        outputPathEdit_->setFocus();
        return;
    }
    const QString outputArchive = QDir::toNativeSeparators(withFormatExtension(rawOutput));
    if (outputArchive != rawOutput) {
        outputPathEdit_->setText(outputArchive);
    }
    if (fsPathExists(outputArchive)) {
        showWarningDialog(
            this, QStringLiteral("输出文件已存在"),
            QStringLiteral("输出文件已存在：\n%1\n\nSeedArc 不会覆盖已有文件，请更换输出路径。")
                .arg(outputArchive));
        outputPathEdit_->setFocus();
        return;
    }

    PackRequest request;
    request.inputPaths = queueModel_->sourcePaths();
    request.outputArchive = outputArchive;
    request.compression = currentCompressionConfig();
    request.runtime = currentRuntimeConfig();
    request.runtime.maxFiles = *maxFilesOpt;
    request.foreignFormat = format;
    if (encryptionRequested()) {
        request.password =
            askNewPassword(this, format->outer == seedarc::experimental::ForeignFormat::zip);
        if (!request.password) {
            return;
        }
        request.encryptNames = encryptNamesCheck_->isVisible() && encryptNamesCheck_->isChecked();
    }

    emit packRequested(request);
    if (request.password) {
        wipe(*request.password);
    }
}

} // namespace seedarc::gui
