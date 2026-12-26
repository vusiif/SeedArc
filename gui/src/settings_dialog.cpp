// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings_dialog.hpp"

#include "form_fields.hpp"
#include "level_field.hpp"
#include "motion.hpp"
#include "path_utils.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <initializer_list>
#include <optional>

namespace seedarc::gui {

namespace {

constexpr int kFollowSystem = 0;
constexpr int kLight = 1;
constexpr int kDark = 2;

} // namespace

SettingsDialog::SettingsDialog(const AppSettings &settings, QWidget *parent) : QDialog(parent) {
    setObjectName(QStringLiteral("SettingsDialog"));
    setWindowTitle(QStringLiteral("设置"));
    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);

    scroll_ = new QScrollArea(this);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *content = new QWidget(scroll_);
    auto *column = new QVBoxLayout(content);
    column->setContentsMargins(metrics::kSpace6, metrics::kSpace4, metrics::kSpace6,
                               metrics::kSpace4);
    column->setSpacing(metrics::kSpace3);
    column->addWidget(createCommon(content));
    moreButton_ = new QPushButton(QStringLiteral("更多选项"), content);
    moreButton_->setCheckable(true);
    moreButton_->setAutoDefault(false);
    column->addWidget(moreButton_, 0, Qt::AlignLeft);
    more_ = createMore(content);
    more_->hide();
    column->addWidget(more_);
    column->addStretch(1);
    scroll_->setWidget(content);
    page->addWidget(scroll_, 1);

    auto *buttons = new QHBoxLayout();
    buttons->setContentsMargins(metrics::kSpace6, metrics::kSpace3, metrics::kSpace6,
                                metrics::kSpace4);
    auto *reset = new QPushButton(QStringLiteral("恢复默认…"), this);
    reset->setAutoDefault(false);
    auto *finish = new QPushButton(QStringLiteral("完成"), this);
    finish->setProperty("variant", QStringLiteral("primary"));
    finish->setDefault(true);
    buttons->addWidget(reset);
    buttons->addStretch(1);
    buttons->addWidget(finish);
    page->addLayout(buttons);

    connect(moreButton_, &QPushButton::toggled, this, &SettingsDialog::showMore);
    connect(reset, &QPushButton::clicked, this, &SettingsDialog::askReset);
    connect(finish, &QPushButton::clicked, this, &SettingsDialog::accept);
    connectFields();
    setSettings(settings);
    applyColors();

    // Wide enough for the longest row, whatever the font; as high as the common part.
    const int width = std::max(content->minimumSizeHint().width(),
                               more_->minimumSizeHint().width() + 2 * metrics::kSpace6) +
                      metrics::kSpace4; // the scroll bar
    scroll_->setMinimumWidth(width);
    resize(width, std::min(content->sizeHint().height() + buttons->sizeHint().height(),
                           tallestForm(this)));
    look_->setFocus();
}

QWidget *SettingsDialog::createCommon(QWidget *parent) {
    auto *box = new QWidget(parent);
    auto *column = new QVBoxLayout(box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace3);

    addSection(column, QStringLiteral("外观"), box);
    look_ = makeComboBox(box);
    look_->addItem(QStringLiteral("跟随系统"), kFollowSystem);
    look_->addItem(QStringLiteral("浅色"), kLight);
    look_->addItem(QStringLiteral("深色"), kDark);
    addRow(column, QStringLiteral("颜色"), look_, box);
    utc_ = makeCheckBox(QStringLiteral("修改时间按 UTC 显示"), box);
    column->addWidget(utc_);

    addSection(column, QStringLiteral("压缩"), box);
    level_ = new LevelField(box);
    column->addWidget(level_);
    byHabit_ = makeCheckBox(QStringLiteral("压缩窗口按文件和我的习惯选压缩程度"), box);
    column->addWidget(byHabit_);
    habitHint_ = addHint(column, box);
    forgetHabit_ = new QPushButton(QStringLiteral("忘掉我的习惯"), box);
    forgetHabit_->setAutoDefault(false);
    forgetHabit_->hide();
    column->addWidget(forgetHabit_, 0, Qt::AlignLeft);
    shellFormat_ = makeComboBox(box);
    shellFormat_->addItem(QStringLiteral(".sarc"), QStringLiteral("sarc"));
    shellFormat_->addItem(QStringLiteral(".zip"), QStringLiteral("zip"));
    shellFormat_->addItem(QStringLiteral(".7z"), QStringLiteral("7z"));
    addRow(column, QStringLiteral("右键“直接压缩”存成"), shellFormat_, box);
    memory_ = makeComboBox(box);
    populateMemBudgetCombo(memory_);
    memory_->setItemText(0, QStringLiteral("自动"));
    addRow(column, QStringLiteral("最多用多少内存"), memory_, box);

    addSection(column, QStringLiteral("解压"), box);
    recheck_ = makeCheckBox(QStringLiteral("解压后再读一遍，确认文件写对了"), box);
    column->addWidget(recheck_);
    return box;
}

QWidget *SettingsDialog::createMore(QWidget *parent) {
    auto *box = new QWidget(parent);
    auto *column = new QVBoxLayout(box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace3);

    addSection(column, QStringLiteral("Seed 或配方"), box);
    seed_ = new QLineEdit(box);
    seed_->setPlaceholderText(QStringLiteral("留空：按压缩程度"));
    addRow(column, QStringLiteral("默认使用"), seed_, box);
    seedHint_ = addHint(column, box);
    shellSeed_ = new QLineEdit(box);
    shellSeed_->setPlaceholderText(QStringLiteral("留空：和上面一样"));
    addRow(column, QStringLiteral("右键“直接压缩”使用"), shellSeed_, box);
    shellSeedHint_ = addHint(column, box);

    addSection(column, QStringLiteral("压缩时的取舍"), box);
    limits_ = new LimitFields(box);
    column->addWidget(limits_);

    addSection(column, QStringLiteral("线程和上限"), box);
    packJobs_ = makeComboBox(box);
    populateJobCombo(packJobs_, QStringLiteral("自动"));
    addRow(column, QStringLiteral("压缩线程"), packJobs_, box);
    extractJobs_ = makeComboBox(box);
    populateJobCombo(extractJobs_, QStringLiteral("自动"));
    addRow(column, QStringLiteral("解压线程"), extractJobs_, box);
    maxFiles_ = new QLineEdit(box);
    addRow(column, QStringLiteral("一次最多处理多少个文件"), maxFiles_, box);
    maxFilesHint_ = addHint(column, box);
    maxOutput_ = new QLineEdit(box);
    maxOutput_->setPlaceholderText(QStringLiteral("留空：不限；例如 4 GiB"));
    addRow(column, QStringLiteral("一次最多解压出多少"), maxOutput_, box);
    maxOutputHint_ = addHint(column, box);
    return box;
}

void SettingsDialog::connectFields() {
    for (QComboBox *combo : {look_, shellFormat_, memory_, packJobs_, extractJobs_}) {
        connect(combo, &QComboBox::currentIndexChanged, this, &SettingsDialog::take);
    }
    for (QCheckBox *check : {utc_, recheck_, byHabit_}) {
        connect(check, &QCheckBox::toggled, this, &SettingsDialog::take);
    }
    connect(level_, &LevelField::changed, this, [this]() {
        if (!filling_) {
            byHabit_->setChecked(false); // a fixed level is wanted
        }
        take();
    });
    connect(forgetHabit_, &QPushButton::clicked, this, &SettingsDialog::forgetHabitRequested);
    connect(limits_, &LimitFields::changed, this, &SettingsDialog::take);
    // Half a Seed is a Seed as well: it counts only when the field is left.
    for (QLineEdit *edit : {seed_, shellSeed_, maxFiles_, maxOutput_}) {
        connect(edit, &QLineEdit::textChanged, this, &SettingsDialog::updateHints);
        connect(edit, &QLineEdit::editingFinished, this, &SettingsDialog::take);
    }
}

void SettingsDialog::setSettings(const AppSettings &settings) {
    settings_ = settings;
    filling_ = true;
    const AppearanceConfig &look = settings.appearance;
    look_->setCurrentIndex(
        look_->findData(look.followSystem ? kFollowSystem : (look.darkMode ? kDark : kLight)));
    utc_->setChecked(look.utcTimes);
    const CompressionConfig &how = settings.compression;
    level_->setLevel(how.tierName);
    byHabit_->setChecked(settings.levelByHabit);
    seed_->setText(how.customRecipeOrSeed);
    limits_->setConfig(how);
    const RuntimeConfig &run = settings.runtime;
    selectMemBudgetCombo(memory_, run.memoryBudgetBytes);
    recheck_->setChecked(run.recheckContents);
    selectJobCombo(packJobs_, run.packJobs);
    selectJobCombo(extractJobs_, run.extractJobs ? std::optional<unsigned>(
                                                       static_cast<unsigned>(*run.extractJobs))
                                                 : std::nullopt);
    maxFiles_->setText(QString::number(run.maxFiles));
    maxOutput_->setText(run.maxOutputBytes ? formatCompactByteLimit(*run.maxOutputBytes)
                                           : QString());
    shellFormat_->setCurrentIndex(
        std::max(0, shellFormat_->findData(settings.shell.archiveFormat)));
    shellSeed_->setText(settings.shell.recipeOrSeed);
    filling_ = false;
    updateHints();
}

void SettingsDialog::applyColors() {
    for (QLineEdit *edit : {seed_, shellSeed_, maxFiles_, maxOutput_}) {
        configureLineEditClearIcon(edit, activeThemeTokens());
    }
}

void SettingsDialog::setHabitKnown(bool known) {
    habitKnown_ = known;
    updateHints();
}

void SettingsDialog::showMore(bool shown) {
    more_->setVisible(shown);
    moreButton_->setText(shown ? QStringLiteral("收起更多选项") : QStringLiteral("更多选项"));
    if (shown) {
        // Room for it, as far as the screen goes; the rest scrolls.
        const int now = finalHeight(this);
        const int wanted = now + more_->sizeHint().height() + metrics::kSpace3;
        animateHeight(this, scroll_, std::min(wanted, std::max(now, tallestForm(this))));
    }
}

void SettingsDialog::updateHints() {
    if (filling_) {
        return;
    }
    const QString unusable = QStringLiteral("这不是有效的 Seed 或配方，没有保存。");
    const QString seed = seed_->text().trimmed();
    const bool own = !seed.isEmpty();
    const CompressionResolution resolved = resolveSeed(seed);
    markInvalid(seed_, own && !resolved.valid);
    setHint(seedHint_,
            !own             ? QString()
            : resolved.valid ? seedMeaning(resolved)
                             : unusable,
            own && !resolved.valid);

    const bool sarc = shellFormat_->currentData().toString() == QStringLiteral("sarc");
    const QString shellSeed = shellSeed_->text().trimmed();
    const CompressionResolution shell = resolveSeed(shellSeed);
    shellSeed_->setEnabled(sarc);
    markInvalid(shellSeed_, sarc && !shellSeed.isEmpty() && !shell.valid);
    setHint(shellSeedHint_,
            !sarc                 ? QStringLiteral("只用于 .sarc。")
            : shellSeed.isEmpty() ? QString()
            : shell.valid         ? seedMeaning(shell)
                                  : unusable,
            isInvalid(shellSeed_));

    // A Seed says everything the tier and its limits would.
    level_->setAdjustable(!own, QStringLiteral("按 Seed 或配方"));
    byHabit_->setEnabled(!own);
    setHint(habitHint_,
            byHabit_->isChecked() && !own
                ? QStringLiteral("只用于 .sarc，只记在这台电脑上。上面选的用在其他地方，"
                                 "例如右键“直接压缩”。")
                : QString());
    forgetHabit_->setVisible(habitKnown_);
    limits_->setLimitsEnabled(!own);
    limits_->check(own ? QString() : level_->level(),
                   QStringLiteral("这几项合不到一起，没有保存："));

    bool number = false;
    const qulonglong files = maxFiles_->text().trimmed().toULongLong(&number);
    markInvalid(maxFiles_,
                !number || files < 1 || files > seedarc::experimental::max_archive_files);
    setHint(maxFilesHint_,
            isInvalid(maxFiles_) ? QStringLiteral("要填 1 到 %1 的整数，没有保存。")
                                       .arg(seedarc::experimental::max_archive_files)
                                 : QString(),
            true);
    const QString output = maxOutput_->text().trimmed();
    const auto bytes = parseByteSize(output);
    markInvalid(maxOutput_, !output.isEmpty() && (!bytes || *bytes == 0));
    setHint(maxOutputHint_,
            isInvalid(maxOutput_)
                ? QStringLiteral("看不懂这个大小，没有保存。例如 512 MiB、4 GiB。")
                : QString(),
            true);
}

void SettingsDialog::take() {
    if (filling_) {
        return;
    }
    updateHints();
    AppSettings next = settings_;
    const int look = look_->currentData().toInt();
    next.appearance.followSystem = look == kFollowSystem;
    if (look != kFollowSystem) {
        next.appearance.darkMode = look == kDark;
    }
    next.appearance.utcTimes = utc_->isChecked();
    next.levelByHabit = byHabit_->isChecked();

    CompressionConfig &how = next.compression;
    how.exactTimes = limits_->exactTimes();
    if (!isInvalid(seed_)) {
        how.customRecipeOrSeed = seed_->text().trimmed();
    }
    if (limits_->areValid()) {
        how.tierName = level_->level();
        limits_->readLimits(how);
    }

    RuntimeConfig &run = next.runtime;
    const auto packJobs = numberOf(packJobs_);
    run.packJobs = packJobs ? std::optional(static_cast<unsigned>(*packJobs)) : std::nullopt;
    const auto extractJobs = numberOf(extractJobs_);
    run.extractJobs =
        extractJobs ? std::optional(static_cast<std::size_t>(*extractJobs)) : std::nullopt;
    run.memoryBudgetBytes = numberOf(memory_);
    run.recheckContents = recheck_->isChecked();
    if (!isInvalid(maxFiles_)) {
        run.maxFiles = maxFiles_->text().trimmed().toULongLong();
    }
    if (!isInvalid(maxOutput_)) {
        const QString output = maxOutput_->text().trimmed();
        run.maxOutputBytes = output.isEmpty() ? std::nullopt : parseByteSize(output);
    }
    next.shell.archiveFormat = shellFormat_->currentData().toString();
    if (!isInvalid(shellSeed_)) {
        next.shell.recipeOrSeed = shellSeed_->text().trimmed();
    }

    if (next != settings_) {
        settings_ = next;
        emit settingsChanged(settings_);
    }
}

void SettingsDialog::askReset() {
    QMessageBox box(QMessageBox::Question, QStringLiteral("恢复默认设置"),
                    QStringLiteral("所有设置都会恢复成默认值，最近打开的记录和压缩习惯也会清空。"),
                    QMessageBox::NoButton, this);
    QPushButton *reset = box.addButton(QStringLiteral("恢复默认"), QMessageBox::DestructiveRole);
    QPushButton *keep = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(keep);
    box.setEscapeButton(keep);
    styleThemedMessageBox(&box, nullptr, reset);
    box.exec();
    if (box.clickedButton() == reset) {
        emit resetRequested();
    }
}

void SettingsDialog::accept() {
    take();
    QWidget *wrong = nullptr;
    for (QWidget *field :
         std::initializer_list<QWidget *>{seed_, shellSeed_, maxFiles_, maxOutput_}) {
        if (wrong == nullptr && isInvalid(field)) {
            wrong = field;
        }
    }
    if (wrong == nullptr && !limits_->areValid()) {
        wrong = limits_;
    }
    if (wrong == nullptr) {
        QDialog::accept();
        return;
    }
    moreButton_->setChecked(true);
    wrong->setFocus();
    scroll_->ensureWidgetVisible(wrong);
}

void SettingsDialog::done(int result) {
    take(); // text whose field was not left yet
    QDialog::done(result);
}

} // namespace seedarc::gui
