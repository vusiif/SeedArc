// SPDX-License-Identifier: GPL-3.0-or-later
#include "compress_dialog.hpp"

#include "compression_axis.hpp"
#include "form_fields.hpp"
#include "level_field.hpp"
#include "pack_queue_model.hpp"
#include "path_utils.hpp"
#include "seedarc/foreign_archive.hpp"
#include "shell_request.hpp"
#include "size_estimator.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr qsizetype kLongestZipPassword = 99;
constexpr int kListedRows = 5; // the rest scrolls

// "sarc", then names parse_foreign_format knows. The last ones hold one file and nothing else.
constexpr std::array<const char *, 8> kFormats{"sarc",   "zip",     "7z",      "tar.gz",
                                               "tar.xz", "tar.zst", "tar.bz2", "tar"};
constexpr std::array<const char *, 4> kSingleFileFormats{"gz", "xz", "zst", "bz2"};

QString fileNameOf(const QString &path) { return fromFsPath(toFsPath(path).filename()); }

QString titleFor(const QStringList &paths) {
    if (paths.isEmpty()) {
        return QStringLiteral("压缩");
    }
    if (paths.size() > 1) {
        return QStringLiteral("压缩 %1 个项目").arg(paths.size());
    }
    const QString name = fileNameOf(paths.front());
    return QStringLiteral("压缩“") +
           (name.isEmpty() ? QDir::toNativeSeparators(paths.front()) : name) + QStringLiteral("”");
}

QString leftOutText(const AddPathsResult &result) {
    QStringList parts;
    if (result.skippedDuplicates > 0) {
        parts += QStringLiteral("%1 个已经在里面").arg(result.skippedDuplicates);
    }
    if (result.skippedReparseOrSymlink > 0) {
        parts += QStringLiteral("%1 个是指向别处的链接").arg(result.skippedReparseOrSymlink);
    }
    if (result.skippedMissingOrUnsupported > 0) {
        parts += QStringLiteral("%1 个找不到或者读不了").arg(result.skippedMissingOrUnsupported);
    }
    return parts.isEmpty() ? QString()
                           : QStringLiteral("没有加进来的：") + parts.join(QStringLiteral("，")) +
                                 QStringLiteral("。");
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
    : QDialog(parent), settings_(settings), inputs_(new PackQueueModel(this)),
      estimator_(new SizeEstimator(this)) {
    setObjectName(QStringLiteral("CompressDialog"));
    setWindowTitle(QStringLiteral("压缩"));
    setAcceptDrops(true);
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
    column->addWidget(createInputs(content_));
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

    level_->setLevel(settings_.compression.tierName);
    seed_->setText(settings_.compression.customRecipeOrSeed);
    limits_->setConfig(settings_.compression);
    for (QLineEdit *edit : {name_, seed_, password_, again_}) {
        configureLineEditClearIcon(edit, activeThemeTokens());
    }
    for (QLineEdit *edit : {name_, folder_, seed_}) {
        edit->setAcceptDrops(false); // or a dropped file would become text in it
    }
    setHint(leftOut_, leftOutText(inputs_->addPathsDetailed(paths)));
    showInputs();
    offerFormats(format);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connectFields();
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

QWidget *CompressDialog::createInputs(QWidget *parent) {
    auto *box = new QWidget(parent);
    auto *column = new QVBoxLayout(box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace2);
    title_ = new QLabel(box);
    title_->setTextFormat(Qt::PlainText);
    title_->setProperty("role", QStringLiteral("cardTitle"));
    column->addWidget(title_);

    auto *row = new QHBoxLayout();
    row->setSpacing(metrics::kSpace2);
    total_ = new QLabel(box);
    total_->setTextFormat(Qt::PlainText);
    total_->setProperty("role", QStringLiteral("muted"));
    row->addWidget(total_, 1);
    remove_ = new QPushButton(QStringLiteral("移除"), box);
    remove_->setAutoDefault(false);
    connect(remove_, &QPushButton::clicked, this, &CompressDialog::removeSelected);
    row->addWidget(remove_);
    add_ = new QPushButton(QStringLiteral("添加"), box);
    add_->setAutoDefault(false);
    auto *menu = new QMenu(add_);
    menu->addAction(QStringLiteral("添加文件…"), this, &CompressDialog::addFiles);
    menu->addAction(QStringLiteral("添加文件夹…"), this, &CompressDialog::addFolder);
    add_->setMenu(menu);
    add_->setProperty("noArrow", true);
    add_->setToolTip(QStringLiteral("也可以直接拖进来"));
    row->addWidget(add_);
    column->addLayout(row);

    list_ = new QListWidget(box);
    list_->setObjectName(QStringLiteral("CompressList"));
    list_->setAccessibleName(QStringLiteral("要压缩的文件"));
    list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setUniformItemSizes(true);
    connect(list_, &QListWidget::itemSelectionChanged, this,
            [this]() { remove_->setEnabled(!list_->selectedItems().isEmpty()); });
    auto *del = new QShortcut(QKeySequence::Delete, list_);
    del->setContext(Qt::WidgetShortcut);
    connect(del, &QShortcut::activated, this, &CompressDialog::removeSelected);
    remove_->hide();
    list_->hide(); // before the layout asks for its size
    column->addWidget(list_);
    leftOut_ = addHint(column, box);
    return box;
}

QWidget *CompressDialog::createMain(QWidget *parent) {
    auto *box = new QWidget(parent);
    auto *column = new QVBoxLayout(box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace3);

    auto *nameRow = new QWidget(box);
    auto *nameLayout = new QHBoxLayout(nameRow);
    nameLayout->setContentsMargins(0, 0, 0, 0);
    nameLayout->setSpacing(metrics::kSpace2);
    name_ = new QLineEdit(nameRow);
    name_->setAccessibleName(QStringLiteral("名称"));
    format_ = makeComboBox(nameRow);
    format_->setAccessibleName(QStringLiteral("格式"));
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

    level_ = new LevelField(box);
    column->addWidget(level_);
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
    connect(name_, &QLineEdit::textEdited, this, [this]() { nameChosen_ = true; });
    connect(folder_, &QLineEdit::textEdited, this, [this]() { folderChosen_ = true; });
    connect(name_, &QLineEdit::editingFinished, this, &CompressDialog::takeExtensionFromName);
    connect(format_, &QComboBox::currentIndexChanged, this, [this]() {
        placeLevel();
        refresh();
        fitHeight(true); // the axes come and go
    });
    connect(level_, &LevelField::changed, this, [this]() {
        levelChosen_ = levelChosen_ || !placing_;
        refresh();
    });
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
    connect(estimator_, &SizeEstimator::finished, this,
            [this](const std::optional<SizeEstimate> &estimate) {
                level_->setEstimating(false);
                level_->setEstimate(estimate);
                estimate_ = estimate;
                placeLevel();
                fitHeight(false);
            });
    connect(inputs_, &PackQueueModel::queueChanged, this, &CompressDialog::showTotal);
    connect(inputs_, &PackQueueModel::scanningChanged, this, &CompressDialog::showTotal);
}

// ---- what to compress
// ----------------------------------------------------------------------------

void CompressDialog::addFiles() {
    const auto &items = inputs_->items();
    addInputs(QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择要加进来的文件"),
        items.empty() ? QString() : QFileInfo(items.back().sourcePath).path()));
}

void CompressDialog::addFolder() {
    const auto &items = inputs_->items();
    const QString folder = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择要加进来的文件夹"),
        items.empty() ? QString() : QFileInfo(items.back().sourcePath).path());
    if (!folder.isEmpty()) {
        addInputs({folder});
    }
}

void CompressDialog::addInputs(const QStringList &paths) {
    if (paths.isEmpty()) {
        return;
    }
    const AddPathsResult result = inputs_->addPathsDetailed(paths);
    setHint(leftOut_, leftOutText(result));
    if (result.added > 0) {
        showInputs();
        list_->scrollToBottom();
    }
    refresh();
}

void CompressDialog::removeSelected() {
    QList<int> rows;
    for (const QModelIndex &index : list_->selectionModel()->selectedIndexes()) {
        rows += index.row();
    }
    if (rows.isEmpty()) {
        return;
    }
    inputs_->removeRowsByIndices(rows);
    setHint(leftOut_, {});
    showInputs();
    refresh();
    fitHeight(true);
}

void CompressDialog::dragEnterEvent(QDragEnterEvent *event) {
    if (!localPaths(event->mimeData()).isEmpty()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
}

void CompressDialog::dropEvent(QDropEvent *event) {
    event->setDropAction(Qt::CopyAction);
    event->accept();
    // After the drop has returned: the program dragged from waits for it.
    QTimer::singleShot(0, this,
                       [this, paths = localPaths(event->mimeData())]() { addInputs(paths); });
}

void CompressDialog::showInputs() {
    const QStringList paths = inputs_->sourcePaths();
    const QString title = titleFor(paths);
    title_->setToolTip(plainToolTip(title));
    title_->ensurePolished();
    int room = title_->fontMetrics().averageCharWidth() * 60;
    if (const int width = scroll_->minimumWidth(); width > 0) { // it stays that wide
        room = std::min(room, width - 2 * metrics::kSpace6 - metrics::kSpace4);
    }
    title_->setText(title_->fontMetrics().elidedText(title, Qt::ElideMiddle, room));

    list_->clear();
    for (const PackQueueItem &item : inputs_->items()) {
        const QString path = QDir::toNativeSeparators(item.sourcePath);
        // The folder tells files of the same name apart.
        auto *row = new QListWidgetItem(
            item.displayName.isEmpty()
                ? path
                : QStringLiteral("%1　%2").arg(
                      item.displayName,
                      QDir::toNativeSeparators(QFileInfo(item.sourcePath).path())),
            list_);
        row->setToolTip(plainToolTip(path));
    }
    const bool several = paths.size() > 1;
    if (several) {
        list_->ensurePolished();
        const int rows = std::min<int>(list_->count(), kListedRows);
        list_->setFixedHeight(rows * list_->sizeHintForRow(0) + 2 * metrics::kSpace1 + 2);
    }
    list_->setVisible(several);
    remove_->setVisible(several);
    remove_->setEnabled(false);

    if (!paths.isEmpty()) {
        const auto place = compressOutputPlace(paths);
        wholeDrive_ = !place;
        if (!nameChosen_) {
            name_->setText(place ? place->stem : QStringLiteral("归档"));
        }
        if (!folderChosen_) {
            folder_->setText(QDir::toNativeSeparators(place ? place->directory : QDir::homePath()));
        }
    }
    offerFormats(formatName());
}

void CompressDialog::offerFormats(const QString &wanted) {
    const auto &items = inputs_->items();
    const bool single = items.size() == 1 && items.front().kind == PackItemKind::File;
    const QSignalBlocker quiet(format_);
    format_->clear();
    const auto offer = [this](const char *format) {
        const QString name = QString::fromLatin1(format);
        format_->addItem(QLatin1Char('.') + name, name);
    };
    std::ranges::for_each(kFormats, offer);
    if (single) {
        std::ranges::for_each(kSingleFileFormats, offer);
    }
    int index = format_->findData(wanted);
    if (index < 0) { // .gz holds one file: .tar.gz for more
        index = format_->findData(QStringLiteral("tar.") + wanted);
    }
    format_->setCurrentIndex(std::max(0, index));
}

QString CompressDialog::inputsProblem() const {
    const QStringList paths = inputs_->sourcePaths();
    if (paths.size() > 1 && !compressOutputPlace(paths)) {
        return QStringLiteral("里面有整个盘，不能和其他项目压成一个包，请移除一些。");
    }
    const auto &items = inputs_->items();
    const auto twice = std::ranges::find_if(items, &PackQueueItem::hasNameCollision);
    return twice == items.end() ? QString()
                                : QStringLiteral("有几个项目都叫“%1”，放不进同一个包，请移除一些。")
                                      .arg(twice->displayName);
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
    placeLevel();
    updateEstimate();
}

void CompressDialog::placeByHabit(const std::optional<LevelHabit> &learned) {
    byHabit_ = true;
    learned_ = learned;
    placeLevel();
    refresh(); // room for the note before the window is shown
}

// Other formats know the five tiers only and keep the one of the settings.
void CompressDialog::placeLevel() {
    if (!byHabit_ || levelChosen_ || inputs_->isScanning()) {
        return;
    }
    const bool sarc = formatName() == QStringLiteral("sarc");
    const LevelHabit habit = learned_.value_or(LevelHabit{});
    const std::size_t guessed = startingPoint(habit, inputs_->packedShare());
    const bool known = estimate_ && estimatedFor_ == inputs_->sourcePaths();
    const std::size_t point = known ? startingPoint(habit, guessed, *estimate_) : guessed;
    placedBySize_ = known && point != guessed;
    placed_ = sarc ? fromArchivePath(axisPoints()[point].name) : QString();
    placing_ = true;
    level_->setLevel(sarc ? placed_ : settings_.compression.tierName);
    placing_ = false;
    refresh(); // it may stay at the same level for another reason
}

QString CompressDialog::placeNote() const {
    if (levelChosen_ || placed_.isEmpty() || axisIndex(placed_) == axisIndex({}) ||
        !seed_->text().trimmed().isEmpty()) {
        return {};
    }
    if (placedBySize_ && sameSize(static_cast<double>(estimate_->bytes[axisIndex(placed_)]),
                                  static_cast<double>(estimate_->bytes[axisIndex({})]))) {
        return QStringLiteral("试过了，再慢也差不多一样大，先放在这里。");
    }
    return learned_ ? QStringLiteral("按你以前的选择和这些文件，先放在这里。")
                    : QStringLiteral("已按这些文件，先放在快一点的位置。");
}

void CompressDialog::learnHabit() {
    // Left where it was put, or put back there: nothing new. Nor do small files tell anything:
    // every point is quick with them.
    if (byHabit_ && levelChosen_ && !inputs_->isScanning() &&
        inputs_->totalSizeBytes() > kPackedWhole && formatName() == QStringLiteral("sarc") &&
        seed_->text().trimmed().isEmpty() && tierName() != placed_) {
        emit habitLearned(learnedHabit(learned_.value_or(LevelHabit{}), axisIndex(tierName()),
                                       inputs_->packedShare()));
    }
}

// Only a .sarc has the axes the size is shown on; one estimate for the same files is enough.
void CompressDialog::updateEstimate() {
    const QStringList paths = inputs_->sourcePaths();
    if (paths != estimatedFor_) { // what is known is about other files
        estimator_->cancel();
        estimatedFor_.clear();
        estimate_.reset();
        level_->setEstimate(std::nullopt);
        level_->setEstimating(false);
    }
    if (estimatedFor_.isEmpty() && !paths.isEmpty() && !inputs_->isScanning() &&
        formatName() == QStringLiteral("sarc") && seed_->text().trimmed().isEmpty()) {
        estimatedFor_ = paths;
        level_->setEstimating(true);
        estimator_->start(paths);
    }
}

void CompressDialog::showMore(bool shown) {
    more_->setVisible(shown);
    moreButton_->setText(shown ? QStringLiteral("收起更多选项") : QStringLiteral("更多选项"));
    fitHeight(!shown);
}

void CompressDialog::fitHeight(bool mayShrink) {
    fitFormHeight(this, scroll_, content_, footer_, mayShrink);
}

void CompressDialog::chooseFolder() {
    const QString chosen = QFileDialog::getExistingDirectory(this, QStringLiteral("保存到"),
                                                             folder_->text().trimmed());
    if (!chosen.isEmpty()) {
        folder_->setText(QDir::toNativeSeparators(chosen));
        folderChosen_ = true;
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

QString CompressDialog::tierName() const { return level_->level(); }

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

FormProblem CompressDialog::problem() const {
    if (inputs_->items().empty()) {
        return {QStringLiteral("请添加要压缩的文件，可以直接拖进来。")};
    }
    if (const QString why = inputsProblem(); !why.isEmpty()) {
        return {why, true};
    }
    const QString name = name_->text().trimmed();
    if (name.isEmpty()) {
        return {QStringLiteral("请填写名称。")};
    }
    if (isInvalid(name_)) {
        return {invalidNameText(), true};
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

    level_->setAxesShown(sarc);
    updateEstimate();
    level_->setAdjustable(!own && !plainTar,
                          own ? QStringLiteral("按 Seed 或配方") : QStringLiteral("不压缩"));
    QString note = plainTar ? QStringLiteral(".tar 只把文件放到一起，不会变小。") : placeNote();
    if (note.isEmpty() && byHabit_ && sarc) {
        // An empty line for what it may say once the files are counted: the window must not grow
        // by itself.
        note = QChar(0x3000); // as high as the words
    }
    setHint(levelHint_, note);

    const CompressionResolution resolved = resolveSeed(seed);
    markInvalid(seed_, own && !resolved.valid);
    setHint(seedHint_,
            !own             ? QString()
            : resolved.valid ? seedMeaning(resolved)
                             : QStringLiteral("这不是有效的 Seed 或配方。"),
            isInvalid(seed_));
    limits_->setLimitsEnabled(!own);
    CompressionConfig byLevel;
    byLevel.tierName = tierName();
    limits_->readLimits(byLevel);
    seed_->setPlaceholderText(seedPlaceholder(byLevel));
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

    const FormProblem found = problem();
    QString text = found.text;
    if (text.isEmpty() && busy_) {
        text = QStringLiteral("正在做别的，等它做完再开始。");
    } else if (text.isEmpty()) {
        const QString output = fileNameOf(outputPath());
        if (output != name + QLatin1Char('.') + format) {
            text = QStringLiteral("已经有同名的，会存成“%1”。").arg(output);
        } else if (wholeDrive_ && !folderChosen_) {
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
    request.inputPaths = inputs_->sourcePaths();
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
    learnHabit();
    emit packRequested(request);
    if (request.password) {
        wipe(*request.password);
    }
    accept();
}

void CompressDialog::done(int result) {
    estimator_->cancel();
    password_->clear();
    again_->clear();
    QDialog::done(result);
}

} // namespace seedarc::gui
