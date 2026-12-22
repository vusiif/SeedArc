// SPDX-License-Identifier: GPL-3.0-or-later
#include "compress_dialog.hpp"

#include "form_fields.hpp"
#include "motion.hpp"
#include "pack_queue_model.hpp"
#include "path_utils.hpp"
#include "seedarc/foreign_archive.hpp"
#include "shell_request.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kTallest = 720;
constexpr qsizetype kLongestZipPassword = 99;

// "sarc", then names parse_foreign_format knows. The last ones hold one file and nothing else.
constexpr std::array<const char *, 8> kFormats{"sarc",   "zip",     "7z",      "tar.gz",
                                               "tar.xz", "tar.zst", "tar.bz2", "tar"};
constexpr std::array<const char *, 4> kSingleFileFormats{"gz", "xz", "zst", "bz2"};

QString fileNameOf(const QString &path) { return fromFsPath(toFsPath(path).filename()); }

QString titleFor(const QStringList &paths) {
    if (paths.size() > 1) {
        return QStringLiteral("压缩 %1 个项目").arg(paths.size());
    }
    const QString name = fileNameOf(paths.front());
    return QStringLiteral("压缩“") +
           (name.isEmpty() ? QDir::toNativeSeparators(paths.front()) : name) + QStringLiteral("”");
}

// As 7-Zip: other characters have no agreed encoding in a zip password.
bool fitsZip(const QString &password) {
    return password.size() <= kLongestZipPassword && std::ranges::all_of(password, [](QChar c) {
               return c.unicode() >= 0x20 && c.unicode() < 0x7F;
           });
}

// Best effort: Qt does not zero what it frees.
void wipe(QString &text) {
    text.fill(QChar(u'\0'));
    text.clear();
}

} // namespace

CompressDialog::CompressDialog(const QStringList &paths, const AppSettings &settings,
                               QWidget *parent, const QString &format)
    : QDialog(parent), paths_(paths), settings_(settings), inputs_(new PackQueueModel(this)) {
    setObjectName(QStringLiteral("CompressDialog"));
    setWindowTitle(QStringLiteral("压缩"));
    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);

    scroll_ = new QScrollArea(this);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    content_ = new QWidget(scroll_);
    auto *column = new QVBoxLayout(content_);
    column->setContentsMargins(metrics::kSpace6, metrics::kSpace4, metrics::kSpace6,
                               metrics::kSpace3);
    column->setSpacing(metrics::kSpace3);
    column->addWidget(createMain(content_));
    moreButton_ = new QPushButton(QStringLiteral("更多选项"), content_);
    moreButton_->setCheckable(true);
    moreButton_->setAutoDefault(false);
    column->addWidget(moreButton_, 0, Qt::AlignLeft);
    more_ = createMore(content_);
    more_->hide();
    column->addWidget(more_);
    column->addStretch(1);
    scroll_->setWidget(content_);
    page->addWidget(scroll_, 1);

    footer_ = new QWidget(this);
    auto *bottom = new QVBoxLayout(footer_);
    bottom->setContentsMargins(metrics::kSpace6, metrics::kSpace2, metrics::kSpace6,
                               metrics::kSpace4);
    bottom->setSpacing(metrics::kSpace3);
    hint_ = addHint(bottom, footer_);
    auto *buttons = new QHBoxLayout();
    auto *cancel = new QPushButton(QStringLiteral("取消"), footer_);
    cancel->setAutoDefault(false);
    start_ = new QPushButton(QStringLiteral("开始压缩"), footer_);
    start_->setProperty("variant", QStringLiteral("primary"));
    start_->setDefault(true);
    buttons->addStretch(1);
    buttons->addWidget(cancel);
    buttons->addWidget(start_);
    bottom->addLayout(buttons);
    page->addWidget(footer_);

    const auto place = compressOutputPlace(paths_);
    name_->setText(place ? place->stem : QStringLiteral("归档"));
    wholeDrive_ = !place;
    folder_->setText(QDir::toNativeSeparators(place ? place->directory : QDir::homePath()));
    format_->setCurrentIndex(std::max(0, format_->findData(format)));
    const auto tiers = seedarc::experimental::tiers();
    const auto known = [&tiers](const QString &name) {
        const std::string wanted = name.toStdString();
        const auto it =
            std::ranges::find(tiers, std::string_view(wanted), &seedarc::experimental::Tier::name);
        return it == tiers.end() ? -1 : static_cast<int>(it - tiers.begin());
    };
    int tier = known(settings_.compression.tierName);
    if (tier < 0) {
        tier = known(fromArchivePath(seedarc::experimental::default_tier));
    }
    level_->setValue(level_->maximum() - tier);
    seed_->setText(settings_.compression.customRecipeOrSeed);
    limits_->setConfig(settings_.compression);
    for (QLineEdit *edit : {name_, seed_, password_, again_}) {
        configureLineEditClearIcon(edit, activeThemeTokens());
    }

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connectFields();
    (void)inputs_->addPathsDetailed(paths_);
    showTotal();

    // Wide enough for the longest row, whatever the font.
    const int width = std::max(content_->minimumSizeHint().width(),
                               more_->minimumSizeHint().width() + 2 * metrics::kSpace6) +
                      metrics::kSpace4; // the scroll bar
    scroll_->setMinimumWidth(width);
    resize(width, 0);
    refresh();
    name_->setFocus();
    name_->selectAll();
}

QWidget *CompressDialog::createMain(QWidget *parent) {
    auto *box = new QWidget(parent);
    auto *column = new QVBoxLayout(box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace3);

    auto *title = new QLabel(box);
    title->setTextFormat(Qt::PlainText);
    title->setProperty("role", QStringLiteral("cardTitle"));
    title->setWordWrap(true);
    // Broken anywhere: a file name may be one long word.
    QString text = titleFor(paths_);
    title->setToolTip(plainToolTip(text));
    title->ensurePolished();
    text = title->fontMetrics().elidedText(text, Qt::ElideMiddle,
                                           title->fontMetrics().averageCharWidth() * 60);
    title->setWordWrap(false);
    title->setText(text);
    column->addWidget(title);
    total_ = new QLabel(box);
    total_->setTextFormat(Qt::PlainText);
    total_->setProperty("role", QStringLiteral("muted"));
    column->addWidget(total_);

    auto *nameRow = new QWidget(box);
    auto *nameLayout = new QHBoxLayout(nameRow);
    nameLayout->setContentsMargins(0, 0, 0, 0);
    nameLayout->setSpacing(metrics::kSpace2);
    name_ = new QLineEdit(nameRow);
    name_->setAccessibleName(QStringLiteral("名称"));
    format_ = makeComboBox(nameRow);
    format_->setAccessibleName(QStringLiteral("格式"));
    const auto offer = [this](const char *format) {
        const QString name = QString::fromLatin1(format);
        format_->addItem(QLatin1Char('.') + name, name);
    };
    std::ranges::for_each(kFormats, offer);
    if (paths_.size() == 1 && QFileInfo(paths_.front()).isFile()) {
        std::ranges::for_each(kSingleFileFormats, offer);
    }
    nameLayout->addWidget(name_, 1);
    nameLayout->addWidget(format_);
    column->addLayout(makeFieldGroup(QStringLiteral("名称"), nameRow, box));

    auto *folderRow = new QWidget(box);
    auto *folderLayout = new QHBoxLayout(folderRow);
    folderLayout->setContentsMargins(0, 0, 0, 0);
    folderLayout->setSpacing(metrics::kSpace2);
    folder_ = new ElidedPathEdit(folderRow);
    folder_->setAccessibleName(QStringLiteral("保存到"));
    browse_ = new QPushButton(QStringLiteral("更改…"), folderRow);
    browse_->setAutoDefault(false);
    folderLayout->addWidget(folder_, 1);
    folderLayout->addWidget(browse_);
    column->addLayout(makeFieldGroup(QStringLiteral("保存到"), folderRow, box));

    auto *levelBox = new QVBoxLayout();
    levelBox->setSpacing(metrics::kSpace1);
    auto *levelRow = new QHBoxLayout();
    levelRow->addWidget(new QLabel(QStringLiteral("压缩程度"), box), 1);
    levelName_ = new QLabel(box);
    levelName_->setObjectName(QStringLiteral("LevelName"));
    levelRow->addWidget(levelName_);
    levelBox->addLayout(levelRow);
    level_ = new QSlider(Qt::Horizontal, box);
    level_->setAccessibleName(QStringLiteral("压缩程度"));
    level_->setRange(0, static_cast<int>(seedarc::experimental::tiers().size()) - 1);
    level_->setPageStep(1);
    levelBox->addWidget(level_);
    auto *ends = new QHBoxLayout();
    auto *faster = new QLabel(QStringLiteral("更快"), box);
    auto *smaller = new QLabel(QStringLiteral("更小"), box);
    for (QLabel *end : {faster, smaller}) {
        end->setProperty("role", QStringLiteral("muted"));
    }
    ends->addWidget(faster);
    ends->addStretch(1);
    ends->addWidget(smaller);
    levelBox->addLayout(ends);
    column->addLayout(levelBox);
    levelHint_ = addHint(column, box);
    return box;
}

QWidget *CompressDialog::createMore(QWidget *parent) {
    auto *box = new QWidget(parent);
    auto *column = new QVBoxLayout(box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    sarcOptions_ = new QWidget(box);
    auto *sarc = new QVBoxLayout(sarcOptions_);
    sarc->setContentsMargins(0, 0, 0, 0);
    sarc->setSpacing(metrics::kSpace3);
    seed_ = new QLineEdit(sarcOptions_);
    seed_->setPlaceholderText(QStringLiteral("留空：按压缩程度"));
    addRow(sarc, QStringLiteral("Seed 或配方"), seed_, sarcOptions_);
    seedHint_ = addHint(sarc, sarcOptions_);
    limits_ = new LimitFields(sarcOptions_);
    sarc->addWidget(limits_);
    column->addWidget(sarcOptions_);

    lockOptions_ = new QWidget(box);
    auto *lock = new QVBoxLayout(lockOptions_);
    lock->setContentsMargins(0, 0, 0, 0);
    lock->setSpacing(metrics::kSpace3);
    encrypt_ = makeCheckBox(QStringLiteral("用密码加密"), lockOptions_);
    lock->addWidget(encrypt_);
    passwords_ = new QWidget(lockOptions_);
    auto *typed = new QVBoxLayout(passwords_);
    typed->setContentsMargins(0, 0, 0, 0);
    typed->setSpacing(metrics::kSpace3);
    password_ = new QLineEdit(passwords_);
    again_ = new QLineEdit(passwords_);
    for (QLineEdit *edit : {password_, again_}) {
        edit->setEchoMode(QLineEdit::Password);
    }
    addRow(typed, QStringLiteral("密码"), password_, passwords_);
    addRow(typed, QStringLiteral("再输一次"), again_, passwords_);
    encryptNames_ = makeCheckBox(QStringLiteral("文件名也加密"), passwords_);
    typed->addWidget(encryptNames_);
    lockHint_ = addHint(typed, passwords_);
    passwords_->hide();
    lock->addWidget(passwords_);
    column->addWidget(lockOptions_);
    return box;
}

void CompressDialog::connectFields() {
    for (QLineEdit *edit : {name_, folder_, seed_, password_, again_}) {
        connect(edit, &QLineEdit::textChanged, this, &CompressDialog::refresh);
    }
    connect(name_, &QLineEdit::editingFinished, this, &CompressDialog::takeExtensionFromName);
    connect(format_, &QComboBox::currentIndexChanged, this, &CompressDialog::refresh);
    connect(level_, &QSlider::valueChanged, this, &CompressDialog::refresh);
    connect(limits_, &LimitFields::changed, this, &CompressDialog::refresh);
    connect(encrypt_, &QCheckBox::toggled, this, [this](bool on) {
        refresh();
        if (on) {
            password_->setFocus();
        }
    });
    connect(encryptNames_, &QCheckBox::toggled, this, &CompressDialog::refresh);
    connect(moreButton_, &QPushButton::toggled, this, &CompressDialog::showMore);
    connect(browse_, &QPushButton::clicked, this, &CompressDialog::chooseFolder);
    connect(start_, &QPushButton::clicked, this, &CompressDialog::start);
    connect(inputs_, &PackQueueModel::queueChanged, this, &CompressDialog::showTotal);
    connect(inputs_, &PackQueueModel::scanningChanged, this, &CompressDialog::showTotal);
}

void CompressDialog::showTotal() {
    std::uint64_t files = 0;
    for (const PackQueueItem &item : inputs_->items()) {
        files += item.fileCount;
    }
    const QString found =
        QStringLiteral("%1 个文件，共 %2").arg(files).arg(formatBytes(inputs_->totalSizeBytes()));
    total_->setText(inputs_->isScanning()         ? QStringLiteral("正在数有多少文件…")
                    : inputs_->anyScanTruncated() ? QStringLiteral("至少 ") + found
                                                  : found);
}

void CompressDialog::showMore(bool shown) {
    more_->setVisible(shown);
    moreButton_->setText(shown ? QStringLiteral("收起更多选项") : QStringLiteral("更多选项"));
    fitHeight(!shown);
}

void CompressDialog::fitHeight(bool mayShrink) {
    const auto heightOf = [this](QWidget *part) {
        QLayout *layout = part->layout();
        layout->activate();
        return layout->hasHeightForWidth() ? layout->totalHeightForWidth(width())
                                           : layout->totalSizeHint().height();
    };
    const int wanted = heightOf(content_) + heightOf(footer_);
    const int least = mayShrink ? minimumHeight() : finalHeight(this);
    animateHeight(this, scroll_, std::max(least, std::min(wanted, kTallest)));
}

void CompressDialog::chooseFolder() {
    const QString chosen = QFileDialog::getExistingDirectory(this, QStringLiteral("保存到"),
                                                             folder_->text().trimmed());
    if (!chosen.isEmpty()) {
        folder_->setText(QDir::toNativeSeparators(chosen));
    }
}

// "照片.zip" typed as the name means that format, not 照片.zip.sarc.
void CompressDialog::takeExtensionFromName() {
    if (!name_->isModified()) {
        return; // the name of a file to compress may well end that way
    }
    const QString name = name_->text().trimmed();
    const QString stem = stripArchiveExtension(name);
    const int format = format_->findData(name.sliced(stem.size()).mid(1).toLower());
    if (stem != name && !stem.isEmpty() && format >= 0) {
        name_->setText(stem);
        format_->setCurrentIndex(format);
    }
}

void CompressDialog::setBusy(bool busy) {
    busy_ = busy;
    refresh();
}

QString CompressDialog::formatName() const { return format_->currentData().toString(); }

QString CompressDialog::tierName() const {
    const auto tiers = seedarc::experimental::tiers();
    return fromArchivePath(
        tiers[static_cast<std::size_t>(level_->maximum() - level_->value())].name);
}

bool CompressDialog::canEncrypt() const {
    return formatName() == QStringLiteral("zip") || formatName() == QStringLiteral("7z");
}

QString CompressDialog::outputPath() const {
    const QFileInfo folder(QDir::fromNativeSeparators(folder_->text().trimmed()));
    const QString name = name_->text().trimmed();
    const QString extension = QLatin1Char('.') + formatName();
    if (!folder.isAbsolute() || !fsPathIsDirectory(folder.filePath()) ||
        !isValidNewFileName(name + extension)) {
        return {};
    }
    return freeOutputPath({folder.filePath(), name}, extension);
}

CompressDialog::Problem CompressDialog::problem() const {
    const QString name = name_->text().trimmed();
    if (name.isEmpty()) {
        return {QStringLiteral("请填写名称。")};
    }
    if (isInvalid(name_)) {
        return {
            QStringLiteral("这个名称不能用。名称里不能有 \\ / : * ? \" < > |，也不能是 CON、NUL "
                           "这类系统保留的名字。"),
            true};
    }
    if (isInvalid(folder_)) {
        return {QStringLiteral("找不到要保存到的文件夹。"), true};
    }
    if (outputPath().isEmpty()) {
        return {QStringLiteral("同名的压缩包太多了，请换一个名称。"), true};
    }
    if (formatName() == QStringLiteral("sarc")) {
        if (isInvalid(seed_)) {
            return {QStringLiteral("“更多选项”里的 Seed 或配方不对。"), true};
        }
        if (!limits_->areValid()) {
            return {QStringLiteral("“更多选项”里的几项限制合不到一起。"), true};
        }
    }
    if (canEncrypt() && encrypt_->isChecked()) {
        if (password_->text().isEmpty()) {
            return {QStringLiteral("请输入密码。")};
        }
        if (isInvalid(password_)) {
            return {QStringLiteral("这个密码不能用于 .zip。"), true};
        }
        if (again_->text().isEmpty()) {
            return {QStringLiteral("请再输一次密码。")};
        }
        if (isInvalid(again_)) {
            return {QStringLiteral("两次输入的密码不一样。"), true};
        }
    }
    return {};
}

void CompressDialog::refresh() {
    const QString format = formatName();
    const bool sarc = format == QStringLiteral("sarc");
    const bool plainTar = format == QStringLiteral("tar");
    const QString seed = seed_->text().trimmed();
    const bool own = sarc && !seed.isEmpty();

    // Each format shows only what it knows.
    moreButton_->setVisible(sarc || canEncrypt());
    more_->setVisible(moreButton_->isChecked() && (sarc || canEncrypt()));
    sarcOptions_->setVisible(sarc);
    lockOptions_->setVisible(canEncrypt());
    passwords_->setVisible(encrypt_->isChecked());
    encryptNames_->setVisible(format == QStringLiteral("7z"));

    level_->setEnabled(!own && !plainTar);
    levelName_->setText(own        ? QStringLiteral("按 Seed 或配方")
                        : plainTar ? QStringLiteral("不压缩")
                                   : tierDisplayName(tierName().toStdString()));
    setHint(levelHint_, plainTar ? QStringLiteral(".tar 只把文件放到一起，不会变小。") : QString());

    const CompressionResolution resolved = resolveSeed(seed);
    markInvalid(seed_, own && !resolved.valid);
    setHint(seedHint_,
            !own             ? QString()
            : resolved.valid ? seedMeaning(resolved)
                             : QStringLiteral("这不是有效的 Seed 或配方。"),
            isInvalid(seed_));
    limits_->setLimitsEnabled(!own);
    limits_->check(own ? QString() : tierName(), QStringLiteral("这几项合不到一起："));

    const bool zip = format == QStringLiteral("zip");
    markInvalid(password_, zip && !fitsZip(password_->text()));
    markInvalid(again_, !again_->text().isEmpty() && again_->text() != password_->text());
    setHint(lockHint_,
            zip ? QStringLiteral("只加密内容，文件名和大小仍然看得到。密码只能用英文字母、数字和"
                                 "符号，最多 99 个。忘了密码就打不开了。")
                : QStringLiteral("忘了密码就打不开了。"),
            isInvalid(password_));

    const QString name = name_->text().trimmed();
    markInvalid(name_, !name.isEmpty() && !isValidNewFileName(name + QLatin1Char('.') + format));
    const QFileInfo folder(QDir::fromNativeSeparators(folder_->text().trimmed()));
    markInvalid(folder_, !folder.isAbsolute() || !fsPathIsDirectory(folder.filePath()));

    const Problem found = problem();
    QString text = found.text;
    if (text.isEmpty() && busy_) {
        text = QStringLiteral("正在做别的，等它做完再开始。");
    } else if (text.isEmpty()) {
        const QString output = fileNameOf(outputPath());
        if (output != name + QLatin1Char('.') + format) {
            text = QStringLiteral("已经有同名的，会存成“%1”。").arg(output);
        } else if (wholeDrive_ && !folder_->isModified()) {
            text = QStringLiteral("选中的是整个盘，旁边放不下压缩包，请看看要保存到哪里。");
        }
    }
    setHint(hint_, text, found.wrong);
    start_->setEnabled(found.text.isEmpty() && !busy_);
    fitHeight(false);
}

void CompressDialog::start() {
    takeExtensionFromName();
    refresh(); // the folder may have changed since
    if (!start_->isEnabled()) {
        return;
    }
    const QString format = formatName();
    PackRequest request;
    request.inputPaths = paths_;
    request.outputArchive = outputPath();
    request.runtime = settings_.runtime;
    request.compression.tierName = tierName();
    if (format == QStringLiteral("sarc")) {
        request.compression.customRecipeOrSeed = seed_->text().trimmed();
        limits_->readLimits(request.compression);
        request.compression.exactTimes = limits_->exactTimes();
    } else {
        request.foreignFormat = seedarc::experimental::parse_foreign_format(format.toStdString());
    }
    if (canEncrypt() && encrypt_->isChecked()) {
        request.password = password_->text();
        request.encryptNames = format == QStringLiteral("7z") && encryptNames_->isChecked();
    }
    emit packRequested(request);
    if (request.password) {
        wipe(*request.password);
    }
    accept();
}

void CompressDialog::done(int result) {
    password_->clear();
    again_->clear();
    QDialog::done(result);
}

} // namespace seedarc::gui
