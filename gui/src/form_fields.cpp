// SPDX-License-Identifier: GPL-3.0-or-later
#include "form_fields.hpp"

#include "motion.hpp"
#include "path_utils.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>
#include <initializer_list>

namespace seedarc::gui {

namespace {

constexpr std::uint64_t kMiB = 1ULL << 20;
constexpr std::uint64_t kGiB = 1ULL << 30;

QComboBox *makeLimitCombo(std::initializer_list<std::uint64_t> presets, QWidget *parent) {
    QComboBox *combo = makeComboBox(parent);
    combo->addItem(QStringLiteral("不限"));
    for (const std::uint64_t bytes : presets) {
        combo->addItem(formatCompactByteLimit(bytes), QVariant::fromValue<quint64>(bytes));
    }
    return combo;
}

void selectLimit(QComboBox *combo, std::optional<std::uint64_t> bytes) {
    if (!bytes) {
        combo->setCurrentIndex(0);
        return;
    }
    const QVariant wanted = QVariant::fromValue<quint64>(*bytes);
    if (combo->findData(wanted) < 0) {
        combo->addItem(formatCompactByteLimit(*bytes), wanted);
    }
    combo->setCurrentIndex(combo->findData(wanted));
}

} // namespace

void addSection(QVBoxLayout *column, const QString &title, QWidget *parent) {
    auto *label = new QLabel(title, parent);
    label->setProperty("role", QStringLiteral("cardTitle"));
    if (column->count() > 0) {
        column->addSpacing(metrics::kSpace3);
    }
    column->addWidget(label);
}

void addRow(QVBoxLayout *column, const QString &name, QWidget *field, QWidget *parent) {
    auto *row = new QHBoxLayout();
    row->setSpacing(metrics::kSpace4);
    auto *label = new QLabel(name, parent);
    label->setBuddy(field);
    field->setAccessibleName(name);
    field->setFixedWidth(field->fontMetrics().averageCharWidth() * 34);
    row->addWidget(label, 1);
    row->addWidget(field);
    column->addLayout(row);
}

QLabel *addHint(QVBoxLayout *column, QWidget *parent) {
    auto *label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->hide();
    column->addWidget(label);
    return label;
}

void setHint(QLabel *label, const QString &text, bool problem) {
    label->setProperty("role", problem ? QStringLiteral("errorHint") : QStringLiteral("muted"));
    repolish(label);
    label->setText(text);
    label->setVisible(!text.isEmpty());
}

void markInvalid(QWidget *field, bool invalid) {
    field->setProperty("invalid", invalid);
    repolish(field);
}

bool isInvalid(const QWidget *field) { return field->property("invalid").toBool(); }

int tallestForm(int available, int frame) noexcept { return std::clamp(available - frame, 0, 720); }

int tallestForm(const QWidget *window) {
    // The frame is known only once the window is shown.
    const QScreen *screen = window->screen();
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen == nullptr) {
        return 720;
    }
    const int title = window->style()->pixelMetric(QStyle::PM_TitleBarHeight, nullptr, window);
    const int frame = std::max(window->frameGeometry().height() - window->height(), title);
    return tallestForm(screen->availableGeometry().height(), frame);
}

void fitFormHeight(QWidget *window, QScrollArea *scroll, QWidget *content, QWidget *footer,
                   bool mayShrink) {
    const auto heightOf = [window](QWidget *part) {
        // What came or went further inside counts only once the layouts around it know, one by one.
        const auto inside = part->findChildren<QWidget *>(); // parents before their children
        for (auto it = inside.rbegin(); it != inside.rend(); ++it) {
            if (QLayout *layout = (*it)->layout()) {
                layout->activate();
            }
        }
        QLayout *layout = part->layout();
        layout->activate();
        return layout->hasHeightForWidth() ? layout->totalHeightForWidth(window->width())
                                           : layout->totalSizeHint().height();
    };
    const int wanted = heightOf(content) + heightOf(footer);
    const int least = mayShrink ? window->minimumHeight() : finalHeight(window);
    animateHeight(window, scroll, std::max(least, std::min(wanted, tallestForm(window))));
}

std::optional<std::uint64_t> numberOf(const QComboBox *combo) {
    if (combo->currentIndex() <= 0) {
        return std::nullopt;
    }
    return combo->currentData().toULongLong();
}

CompressionResolution resolveSeed(const QString &text) {
    return resolveCompressionConfig({.tierName = {}, .customRecipeOrSeed = text});
}

QString invalidNameText() {
    return QStringLiteral("这个名称不能用。名称里不能有 \\ / : * ? \" < > |，也不能是 CON、NUL "
                          "这类系统保留的名字。");
}

QString seedPlaceholder(const CompressionConfig &config) {
    const CompressionResolution resolved = resolveCompressionConfig(config);
    return resolved.canonicalSeed
               ? QStringLiteral("留空：按压缩程度，%1").arg(formatSeedHex(*resolved.canonicalSeed))
               : QStringLiteral("留空：按压缩程度");
}

QString seedMeaning(const CompressionResolution &resolved) {
    return resolved.canonicalSeed
               ? QStringLiteral("规范 Seed %1 · %2")
                     .arg(formatSeedHex(*resolved.canonicalSeed), resolved.effectiveRecipe)
               : resolved.effectiveRecipe;
}

// ---- where a new archive goes -------------------------------------------------------------------

OutputFields::OutputFields(QWidget *parent) : QWidget(parent) {
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace3);
    const auto addPair = [this, column](const QString &title, QLineEdit *field, QWidget *beside) {
        auto *row = new QWidget(this);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(metrics::kSpace2);
        field->setAccessibleName(title);
        layout->addWidget(field, 1);
        layout->addWidget(beside);
        column->addLayout(makeFieldGroup(title, row, this));
        connect(field, &QLineEdit::textChanged, this, &OutputFields::changed);
    };
    name_ = new QLineEdit(this);
    configureLineEditClearIcon(name_, activeThemeTokens());
    addPair(QStringLiteral("新压缩包的名称"), name_, new QLabel(QStringLiteral(".sarc"), this));
    folder_ = new ElidedPathEdit(this);
    auto *browse = new QPushButton(QStringLiteral("更改…"), this);
    browse->setAutoDefault(false);
    addPair(QStringLiteral("保存到"), folder_, browse);
    connect(browse, &QPushButton::clicked, this, &OutputFields::chooseFolder);
}

void OutputFields::suggest(const OutputPlace &place) {
    if (!name_->isModified()) {
        name_->setText(place.stem);
    }
    if (!folder_->isModified() && !folderChosen_) {
        folder_->setText(QDir::toNativeSeparators(place.directory));
    }
}

void OutputFields::chooseFolder() {
    const QString chosen = QFileDialog::getExistingDirectory(this, QStringLiteral("保存到"),
                                                             folder_->text().trimmed());
    if (!chosen.isEmpty()) {
        folderChosen_ = true;
        folder_->setText(QDir::toNativeSeparators(chosen));
    }
}

void OutputFields::invalidateProbe() { probed_.reset(); }

void OutputFields::ensureProbed() const {
    const QString extension = QStringLiteral(".sarc");
    const QString rawFolder = folder_->text().trimmed();
    const QString rawName = name_->text().trimmed();
    if (probed_ && probed_->folder == rawFolder && probed_->name == rawName) {
        return;
    }
    const QFileInfo folder(QDir::fromNativeSeparators(rawFolder));
    const bool folderValid = folder.isAbsolute() && fsPathIsDirectory(folder.filePath());
    QString name = rawName;
    if (name.size() > extension.size() && name.endsWith(extension, Qt::CaseInsensitive)) {
        name.chop(extension.size());
    }
    QString freePath;
    if (folderValid && !rawName.isEmpty() && isValidNewFileName(rawName + extension)) {
        freePath = freeOutputPath({folder.filePath(), name}, extension);
    }
    probed_ = Probed{rawFolder, rawName, folderValid, std::move(freePath)};
}

FormProblem OutputFields::check() {
    const QString name = name_->text().trimmed();
    markInvalid(name_, !name.isEmpty() && !isValidNewFileName(name + QStringLiteral(".sarc")));
    ensureProbed();
    markInvalid(folder_, !probed_->folderValid);
    if (name.isEmpty()) {
        return {QStringLiteral("请填写新压缩包的名称。")};
    }
    if (isInvalid(name_)) {
        return {invalidNameText(), true};
    }
    if (isInvalid(folder_)) {
        return {QStringLiteral("找不到要保存到的文件夹。"), true};
    }
    if (path().isEmpty()) {
        return {QStringLiteral("同名的压缩包太多了，请换一个名称。"), true};
    }
    return {};
}

// "照片.sarc" typed as the name does not become 照片.sarc.sarc.
QString OutputFields::path() const {
    if (isInvalid(name_) || isInvalid(folder_) || name_->text().trimmed().isEmpty()) {
        return {};
    }
    ensureProbed();
    return probed_->path;
}

QString OutputFields::note() const {
    const QString file = fromFsPath(toFsPath(path()).filename());
    const QString name = name_->text().trimmed();
    return file.isEmpty() || file == name || file == name + QStringLiteral(".sarc")
               ? QString()
               : QStringLiteral("已经有同名的，会存成“%1”。").arg(file);
}

// ---- limits -------------------------------------------------------------------------------------

LimitFields::LimitFields(QWidget *parent, bool times) : QWidget(parent) {
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace3);
    fastDecode_ = makeCheckBox(QStringLiteral("解压更快，压缩包会大一些"), this);
    column->addWidget(fastDecode_);
    maxExtract_ = makeLimitCombo({16 * kMiB, 32 * kMiB, 64 * kMiB, 128 * kMiB, 256 * kMiB}, this);
    addRow(column, QStringLiteral("取一个文件最多要解多少数据"), maxExtract_, this);
    maxDecodeMemory_ = makeLimitCombo({64 * kMiB, 128 * kMiB, 256 * kMiB, 512 * kMiB, kGiB}, this);
    addRow(column, QStringLiteral("解压时每块最多用多少内存"), maxDecodeMemory_, this);
    maxPackMemory_ = makeLimitCombo({512 * kMiB, kGiB, 2 * kGiB, 4 * kGiB, 8 * kGiB}, this);
    addRow(column, QStringLiteral("压缩时每个线程最多用多少内存"), maxPackMemory_, this);
    hint_ = addHint(column, this);
    exactTimes_ = makeCheckBox(QStringLiteral("修改时间保留到 1 纳秒（平时是 100 纳秒）"), this);
    column->addWidget(exactTimes_);
    exactTimes_->setVisible(times);
    setFocusProxy(maxExtract_);

    for (QComboBox *combo : {maxExtract_, maxDecodeMemory_, maxPackMemory_}) {
        connect(combo, &QComboBox::currentIndexChanged, this, &LimitFields::changed);
    }
    for (QCheckBox *check : {fastDecode_, exactTimes_}) {
        connect(check, &QCheckBox::toggled, this, &LimitFields::changed);
    }
}

void LimitFields::setConfig(const CompressionConfig &config) {
    fastDecode_->setChecked(config.fastDecode);
    selectLimit(maxExtract_, config.maxExtractBytes);
    selectLimit(maxDecodeMemory_, config.maxDecodeMemory);
    selectLimit(maxPackMemory_, config.maxPackMemory);
    exactTimes_->setChecked(config.exactTimes);
}

void LimitFields::setLimitsEnabled(bool enabled) {
    for (QWidget *field : std::initializer_list<QWidget *>{fastDecode_, maxExtract_,
                                                           maxDecodeMemory_, maxPackMemory_}) {
        field->setEnabled(enabled);
    }
}

void LimitFields::check(const QString &tier, const QString &lead) {
    QString problem;
    if (!tier.isEmpty()) {
        CompressionConfig wanted;
        wanted.tierName = tier;
        readLimits(wanted);
        if (const auto result = resolveCompressionConfig(wanted); !result.valid) {
            problem = lead + result.errorMessage;
        }
    }
    setHint(hint_, problem, true);
}

bool LimitFields::areValid() const { return hint_->text().isEmpty(); }

void LimitFields::readLimits(CompressionConfig &config) const {
    config.fastDecode = fastDecode_->isChecked();
    config.maxExtractBytes = numberOf(maxExtract_);
    config.maxDecodeMemory = numberOf(maxDecodeMemory_);
    config.maxPackMemory = numberOf(maxPackMemory_);
}

bool LimitFields::exactTimes() const { return exactTimes_->isChecked(); }

} // namespace seedarc::gui
