// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse_page.hpp"

#include "motion.hpp"
#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QBrush>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLayoutItem>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QModelIndex>
#include <QMouseEvent>
#include <QPoint>
#include <QProgressBar>
#include <QPushButton>
#include <QRect>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QTableView>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::gui {

namespace {

constexpr int kCtrlPaneWidth = metrics::kCtrlPaneWidth;
constexpr int kCanvasBarMinHeight = metrics::kTopBarMinHeight;
constexpr int kNavBarMinHeight = 36;
constexpr int kFilterEditMinWidth = 140;
constexpr int kFilterEditMaxWidth = 220;
constexpr int kRatioBarHeight = 8;
constexpr int kRatioScale = 1000;
constexpr int kIconBtnWidth = 28;
constexpr int kMinTouchTargetWidth = 24;

// Names the page offers to open: .sarc, and the suffixes of the formats read through
// seedarc/foreign_archive.hpp. The format itself is always decided from the file's bytes.
constexpr std::array<const char *, 13> kForeignSuffixes{".zip", ".7z",   ".tar", ".gz", ".tgz",
                                                        ".bz2", ".tbz2", ".tbz", ".xz", ".txz",
                                                        ".zst", ".tzst", ".rar"};

QString foreignArchivePatterns() {
    QStringList patterns;
    for (const char *suffix : kForeignSuffixes) {
        patterns << QStringLiteral("*") + QString::fromLatin1(suffix);
    }
    return patterns.join(QLatin1Char(' '));
}

// A dropped file is opened whatever its name: an archive may follow an image in a .jpg, or a
// self-extractor in an .exe, and the bytes decide (a file that holds none says so).
bool isOpenableArchiveName(const QString &path) { return !fsPathIsDirectory(path); }

// A foreign entry's name as the file table shows it: separators kept, empty and "." components
// dropped (as extraction drops them). Other checks, ".." included, come only at extraction.
std::string tablePath(std::string_view path) {
    std::string out;
    while (!path.empty()) {
        const auto slash = path.find('/');
        const auto part = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
        if (part.empty() || part == ".") {
            continue;
        }
        if (!out.empty()) {
            out += '/';
        }
        out += part;
    }
    return out;
}

struct ForeignView {
    seedarc::experimental::ArchiveListing listing;
    std::uint64_t files = 0;
    std::uint64_t directories = 0;
    std::uint64_t skipped = 0; // links, devices and the like: listed, never written
    std::uint64_t encrypted = 0;
    std::uint64_t bytes = 0;
    bool allSizesKnown = true;
};

ForeignView foreignView(const seedarc::experimental::ForeignListing &listing) {
    using Kind = seedarc::experimental::ForeignEntryKind;
    ForeignView view;
    for (const auto &e : listing.entries) {
        view.encrypted += e.encrypted ? 1 : 0;
        // Shown as extraction will write it: NFC, so a decomposed "é" reads as one letter.
        auto path = QString::fromStdString(tablePath(e.path))
                        .normalized(QString::NormalizationForm_C)
                        .toStdString();
        if (e.kind == Kind::directory) {
            ++view.directories;
            if (!path.empty()) {
                view.listing.empty_directories.push_back(std::move(path));
            }
        } else if (e.kind == Kind::file) {
            ++view.files;
            if (e.size) {
                view.bytes += std::min(*e.size, UINT64_MAX - view.bytes);
            } else {
                view.allSizesKnown = false;
            }
            seedarc::experimental::ListedFile file;
            file.path = path.empty() ? std::string{"(no name)"} : std::move(path);
            file.size = e.size.value_or(0);
            file.modified = e.modified.value_or(ArchiveBrowserModel::kNoTime);
            view.listing.files.push_back(std::move(file));
        } else {
            ++view.skipped;
        }
    }
    return view;
}

constexpr int kStackEmptyUnloaded = 0;
constexpr int kStackFileTable = 1;
constexpr int kStackEmptyOrNoMatch = 2;
constexpr int kStackLoading = 3;

constexpr int kColSizeWidth = 104;
constexpr int kColModifiedWidth = 176;
constexpr int kColGenerationWidth = 36;
constexpr int kColFramesWidth = 56;
constexpr int kColAliasWidth = 72;

constexpr int kGenRowHeight = 28;
constexpr int kGenTableMinHeight = 64;
constexpr int kGenTableMaxHeight = 176;
constexpr int kGenColIndexWidth = 80;
constexpr int kGenColFilesWidth = 72;
constexpr int kGenColFramesWidth = 56;
constexpr int kGenColRawBytesWidth = 112;
constexpr int kGenColSeedWidth = 112;

QString tierLabelFromRecipe(std::string_view canonicalRecipe) {
    for (const auto &tier : seedarc::experimental::tiers()) {
        if (tier.recipe == canonicalRecipe) {
            return tierDisplayName(tier.name);
        }
    }
    return QStringLiteral("自定义配方");
}

void showThemedDialog(QWidget *parent, QMessageBox::Icon icon, const QString &title,
                      const QString &text) {
    QMessageBox box(icon, title, text, QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    styleThemedMessageBox(&box, box.button(QMessageBox::Ok));
    box.exec();
}

bool isUncOrNetworkPath(const QString &path) {
    return path.startsWith(QStringLiteral("\\\\")) || path.startsWith(QStringLiteral("//"));
}

} // namespace

class ExplorerSortProxyModel final : public ArchiveSortProxyModel {
  public:
    explicit ExplorerSortProxyModel(QObject *parent = nullptr) : ArchiveSortProxyModel(parent) {}

    void setThemeVisuals(const QIcon &folderIcon, const QIcon &fileIcon, const QColor &accentFg) {
        folderIcon_ = folderIcon;
        fileIcon_ = fileIcon;
        accentFg_ = accentFg;
        if (rowCount() > 0) {
            emit dataChanged(index(0, ArchiveBrowserModel::ColumnName),
                             index(rowCount() - 1, ArchiveBrowserModel::ColumnName),
                             {Qt::DecorationRole});
            emit dataChanged(index(0, ArchiveBrowserModel::ColumnFrames),
                             index(rowCount() - 1, ArchiveBrowserModel::ColumnAlias),
                             {Qt::ForegroundRole});
        }
    }

    [[nodiscard]] QVariant data(const QModelIndex &proxyIndex,
                                int role = Qt::DisplayRole) const override {
        if (!proxyIndex.isValid()) {
            return ArchiveSortProxyModel::data(proxyIndex, role);
        }
        if (role == Qt::DecorationRole && proxyIndex.column() == ArchiveBrowserModel::ColumnName) {
            const bool isDir =
                ArchiveSortProxyModel::data(proxyIndex, ArchiveBrowserModel::RoleIsDirectory)
                    .toBool();
            return isDir ? folderIcon_ : fileIcon_;
        }
        if (role == Qt::FontRole) {
            const bool isDir =
                ArchiveSortProxyModel::data(proxyIndex, ArchiveBrowserModel::RoleIsDirectory)
                    .toBool();
            const bool isParent =
                ArchiveSortProxyModel::data(proxyIndex, ArchiveBrowserModel::RoleIsParentNav)
                    .toBool();
            switch (proxyIndex.column()) {
            case ArchiveBrowserModel::ColumnSize:
            case ArchiveBrowserModel::ColumnModified:
                if (!isParent) {
                    return monoFont();
                }
                break;
            case ArchiveBrowserModel::ColumnGeneration:
            case ArchiveBrowserModel::ColumnFrames:
                if (!isParent && !isDir) {
                    return monoFont();
                }
                break;
            default:
                break;
            }
        }
        if (role == Qt::ForegroundRole &&
            (proxyIndex.column() == ArchiveBrowserModel::ColumnAlias ||
             proxyIndex.column() == ArchiveBrowserModel::ColumnFrames)) {
            if (ArchiveSortProxyModel::data(proxyIndex, Qt::DisplayRole).toString() ==
                QStringLiteral("去重副本")) {
                return QBrush(accentFg_);
            }
        }
        return ArchiveSortProxyModel::data(proxyIndex, role);
    }

  private:
    QIcon folderIcon_;
    QIcon fileIcon_;
    QColor accentFg_;
};

GenerationDisplayProxyModel::GenerationDisplayProxyModel(QObject *parent)
    : QIdentityProxyModel(parent) {}

void GenerationDisplayProxyModel::setThemeVisuals(const QColor &accentFg) {
    accentFg_ = accentFg;
    emitVisualsChanged();
}

void GenerationDisplayProxyModel::setActiveGeneration(std::optional<std::uint32_t> generation) {
    if (activeGeneration_ == generation) {
        return;
    }
    activeGeneration_ = generation;
    emitVisualsChanged();
}

void GenerationDisplayProxyModel::checkAllGenerations() {
    const int rows = rowCount();
    if (rows <= 0) {
        return;
    }
    QSet<std::uint32_t> nextChecked;
    nextChecked.reserve(rows);
    for (int r = 0; r < rows; ++r) {
        const QVariant genVar =
            QIdentityProxyModel::data(index(r, ArchiveGenerationsModel::ColumnIndex),
                                      ArchiveGenerationsModel::RoleGenerationIndex);
        if (genVar.isValid()) {
            nextChecked.insert(static_cast<std::uint32_t>(genVar.toUInt()));
        }
    }
    if (nextChecked == checkedGenerations_) {
        return;
    }
    checkedGenerations_ = std::move(nextChecked);
    emitCheckStatesChanged();
    emit checkedGenerationsChanged();
}

void GenerationDisplayProxyModel::clearCheckedGenerations() {
    checkboxToggledFlag_ = false;
    if (checkedGenerations_.isEmpty()) {
        return;
    }
    checkedGenerations_.clear();
    emitCheckStatesChanged();
    emit checkedGenerationsChanged();
}

void GenerationDisplayProxyModel::toggleRowChecked(int row) {
    if (row < 0 || row >= rowCount()) {
        return;
    }
    const QModelIndex idx = index(row, ArchiveGenerationsModel::ColumnIndex);
    const auto current = static_cast<Qt::CheckState>(data(idx, Qt::CheckStateRole).toInt());
    (void)setData(idx, current == Qt::Checked ? Qt::Unchecked : Qt::Checked, Qt::CheckStateRole);
}

QList<std::uint32_t> GenerationDisplayProxyModel::checkedGenerationsSorted() const {
    QList<std::uint32_t> result;
    result.reserve(checkedGenerations_.size());
    for (const std::uint32_t genIdx : checkedGenerations_) {
        result.push_back(genIdx);
    }
    std::sort(result.begin(), result.end());
    return result;
}

Qt::ItemFlags GenerationDisplayProxyModel::flags(const QModelIndex &proxyIndex) const {
    Qt::ItemFlags itemFlags = QIdentityProxyModel::flags(proxyIndex);
    if (proxyIndex.isValid() && proxyIndex.column() == ArchiveGenerationsModel::ColumnIndex) {
        itemFlags |= Qt::ItemIsUserCheckable;
    }
    return itemFlags;
}

QVariant GenerationDisplayProxyModel::data(const QModelIndex &proxyIndex, int role) const {
    if (!proxyIndex.isValid()) {
        return QIdentityProxyModel::data(proxyIndex, role);
    }
    if (role == Qt::CheckStateRole && proxyIndex.column() == ArchiveGenerationsModel::ColumnIndex) {
        const auto genIdx = static_cast<std::uint32_t>(
            QIdentityProxyModel::data(proxyIndex, ArchiveGenerationsModel::RoleGenerationIndex)
                .toUInt());
        return checkedGenerations_.contains(genIdx) ? Qt::Checked : Qt::Unchecked;
    }
    if (role == Qt::DisplayRole && proxyIndex.column() == ArchiveGenerationsModel::ColumnIndex) {
        const quint32 genIdx =
            QIdentityProxyModel::data(proxyIndex, ArchiveGenerationsModel::RoleGenerationIndex)
                .toUInt();
        return QStringLiteral("#%1").arg(genIdx);
    }
    if (role == Qt::TextAlignmentRole &&
        proxyIndex.column() == ArchiveGenerationsModel::ColumnIndex) {
        return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    }
    if (role == Qt::ToolTipRole && proxyIndex.column() == ArchiveGenerationsModel::ColumnIndex) {
        const quint32 genIdx =
            QIdentityProxyModel::data(proxyIndex, ArchiveGenerationsModel::RoleGenerationIndex)
                .toUInt();
        return QStringLiteral("第 #%1 代（勾选以参与拆包，点击行可筛选该代文件）").arg(genIdx);
    }
    if (role == Qt::FontRole) {
        switch (proxyIndex.column()) {
        case ArchiveGenerationsModel::ColumnIndex:
        case ArchiveGenerationsModel::ColumnFiles:
        case ArchiveGenerationsModel::ColumnFrames:
        case ArchiveGenerationsModel::ColumnRawBytes:
        case ArchiveGenerationsModel::ColumnSeed:
        case ArchiveGenerationsModel::ColumnRecipe:
            return monoFont();
        default:
            break;
        }
    }
    if (role == Qt::ForegroundRole && activeGeneration_.has_value() &&
        (proxyIndex.column() == ArchiveGenerationsModel::ColumnIndex ||
         proxyIndex.column() == ArchiveGenerationsModel::ColumnSeed)) {
        const quint32 genIdx =
            QIdentityProxyModel::data(proxyIndex, ArchiveGenerationsModel::RoleGenerationIndex)
                .toUInt();
        if (genIdx == *activeGeneration_) {
            return QBrush(accentFg_);
        }
    }
    return QIdentityProxyModel::data(proxyIndex, role);
}

QVariant GenerationDisplayProxyModel::headerData(int section, Qt::Orientation orientation,
                                                 int role) const {
    if (orientation == Qt::Horizontal && section == ArchiveGenerationsModel::ColumnIndex &&
        role == Qt::TextAlignmentRole) {
        return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    }
    return QIdentityProxyModel::headerData(section, orientation, role);
}

bool GenerationDisplayProxyModel::setData(const QModelIndex &proxyIndex, const QVariant &value,
                                          int role) {
    if (proxyIndex.isValid() && role == Qt::CheckStateRole &&
        proxyIndex.column() == ArchiveGenerationsModel::ColumnIndex) {
        const QVariant genVar =
            QIdentityProxyModel::data(proxyIndex, ArchiveGenerationsModel::RoleGenerationIndex);
        if (!genVar.isValid()) {
            return false;
        }
        const auto genIdx = static_cast<std::uint32_t>(genVar.toUInt());
        const bool shouldCheck = (static_cast<Qt::CheckState>(value.toInt()) == Qt::Checked);
        const bool wasChecked = checkedGenerations_.contains(genIdx);
        checkboxToggledFlag_ = true;
        if (shouldCheck == wasChecked) {
            return true;
        }
        if (shouldCheck) {
            checkedGenerations_.insert(genIdx);
        } else {
            checkedGenerations_.remove(genIdx);
        }
        emit dataChanged(proxyIndex, proxyIndex, {Qt::CheckStateRole});
        emit checkedGenerationsChanged();
        return true;
    }
    return QIdentityProxyModel::setData(proxyIndex, value, role);
}

void GenerationDisplayProxyModel::emitVisualsChanged() {
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                         {Qt::ForegroundRole});
    }
}

void GenerationDisplayProxyModel::emitCheckStatesChanged() {
    if (rowCount() > 0 && columnCount() > ArchiveGenerationsModel::ColumnIndex) {
        emit dataChanged(index(0, ArchiveGenerationsModel::ColumnIndex),
                         index(rowCount() - 1, ArchiveGenerationsModel::ColumnIndex),
                         {Qt::CheckStateRole});
    }
}

BrowsePage::BrowsePage(QWidget *parent)
    : QWidget(parent), browserModel_(new ArchiveBrowserModel(this)),
      proxyModel_(new ExplorerSortProxyModel(this)), genModel_(new ArchiveGenerationsModel(this)),
      genProxyModel_(new GenerationDisplayProxyModel(this)), filterDebounceTimer_(new QTimer(this)),
      copyFeedbackTimer_(new QTimer(this)), tokens_(themeTokens(PaletteId::Cobalt, true)) {
    setAcceptDrops(true);

    filterDebounceTimer_->setSingleShot(true);
    filterDebounceTimer_->setInterval(150);
    connect(filterDebounceTimer_, &QTimer::timeout, this, [this]() {
        if (archiveLoaded_ && filterEdit_ != nullptr) {
            browserModel_->setSearchFilter(filterEdit_->text());
        }
    });

    copyFeedbackTimer_->setSingleShot(true);
    copyFeedbackTimer_->setInterval(1500);
    connect(copyFeedbackTimer_, &QTimer::timeout, this, &BrowsePage::resetCopySeedFeedback);

    proxyModel_->setSourceModel(browserModel_);
    proxyModel_->setSortRole(ArchiveBrowserModel::RoleSort);
    genProxyModel_->setSourceModel(genModel_);

    setupUi();
    applyThemeColors(tokens_);
    clearArchiveView();
    updateActionStates();
}

void BrowsePage::setupUi() {
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(createLeftControlPane(), 0);
    root->addWidget(createRightCanvasPane(), 1);
}

QWidget *BrowsePage::createLeftControlPane() {
    auto *pane = new QWidget(this);
    pane->setObjectName(QStringLiteral("CtrlPane"));
    pane->setAttribute(Qt::WA_StyledBackground, true);
    pane->setFixedWidth(kCtrlPaneWidth);

    auto *paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);

    // Fixed top header
    auto *ctrlTop = new QWidget(pane);
    ctrlTop->setObjectName(QStringLiteral("CtrlTop"));
    ctrlTop->setAttribute(Qt::WA_StyledBackground, true);

    auto *topLayout = new QVBoxLayout(ctrlTop);
    topLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace3, metrics::kSpace4,
                                  metrics::kSpace3);
    topLayout->setSpacing(metrics::kSpace3);

    auto *headingRow = new QHBoxLayout();
    headingRow->setContentsMargins(0, 0, 0, 0);
    headingRow->setSpacing(metrics::kSpace2);

    auto *titleLabel = new QLabel(QStringLiteral("浏览 / 解压 / 校验"), ctrlTop);
    titleLabel->setProperty("role", QStringLiteral("pageTitle"));

    headingRow->addWidget(titleLabel);
    headingRow->addStretch(1);
    topLayout->addLayout(headingRow);

    archivePathEdit_ = new ElidedPathEdit(ctrlTop);
    archivePathEdit_->setPlaceholderText(
        QStringLiteral("选择或拖放 .sarc、zip、7z、rar 等归档文件…"));
    archivePathEdit_->setClearButtonEnabled(true);
    archivePathEdit_->setAccessibleName(QStringLiteral("归档文件路径"));

    auto *pathGroup = new QVBoxLayout();
    pathGroup->setContentsMargins(0, 0, 0, 0);
    pathGroup->setSpacing(metrics::kSpace1);
    pathGroup->addWidget(makeFieldLabel(QStringLiteral("归档文件"), ctrlTop, archivePathEdit_));

    auto *pathRow = new QHBoxLayout();
    pathRow->setContentsMargins(0, 0, 0, 0);
    pathRow->setSpacing(metrics::kSpace2);

    browseButton_ = new QPushButton(QStringLiteral("浏览…"), ctrlTop);
    browseButton_->setProperty("size", QStringLiteral("sm"));
    browseButton_->setAccessibleName(QStringLiteral("选择归档文件"));

    refreshButton_ = new QPushButton(ctrlTop);
    refreshButton_->setProperty("variant", QStringLiteral("ghost"));
    refreshButton_->setProperty("size", QStringLiteral("sm"));
    refreshButton_->setIconSize(QSize(14, 14));
    refreshButton_->setFixedWidth(kIconBtnWidth);
    refreshButton_->setMinimumHeight(kIconBtnWidth);
    refreshButton_->setStyleSheet(QStringLiteral("QPushButton { padding: 4px; min-width: 28px; }"
                                                 "QPushButton:focus { padding: 4px; }"));
    refreshButton_->setToolTip(QStringLiteral("重新读取归档列表"));
    refreshButton_->setAccessibleName(QStringLiteral("重新读取归档列表"));

    pathRow->addWidget(archivePathEdit_, 1);
    pathRow->addWidget(browseButton_, 0);
    pathRow->addWidget(refreshButton_, 0);
    pathGroup->addLayout(pathRow);
    topLayout->addLayout(pathGroup);

    actionButtonsWidget_ = new QWidget(ctrlTop);
    auto *btnGrid = new QGridLayout(actionButtonsWidget_);
    btnGrid->setContentsMargins(0, 0, 0, 0);
    btnGrid->setHorizontalSpacing(metrics::kSpace2);
    btnGrid->setVerticalSpacing(metrics::kSpace2);
    btnGrid->setColumnStretch(0, 1);
    btnGrid->setColumnStretch(1, 1);

    extractAllButton_ = new QPushButton(QStringLiteral("全部解压"), actionButtonsWidget_);
    extractAllButton_->setProperty("variant", QStringLiteral("primary"));
    extractAllButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);

    extractSelectedButton_ = new QPushButton(QStringLiteral("解压所选"), actionButtonsWidget_);
    extractSelectedButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);

    verifyButton_ = new QPushButton(QStringLiteral("校验完整性"), actionButtonsWidget_);
    verifyButton_->setProperty("size", QStringLiteral("sm"));
    verifyButton_->setMinimumHeight(30);
    verifyButton_->setToolTip(QStringLiteral("完整解码归档并逐文件核对 CRC32C"));

    removeSelectedButton_ = new QPushButton(QStringLiteral("删除所选…"), actionButtonsWidget_);
    removeSelectedButton_->setProperty("size", QStringLiteral("sm"));
    removeSelectedButton_->setProperty("variant", QStringLiteral("danger"));
    removeSelectedButton_->setIconSize(QSize(14, 14));
    removeSelectedButton_->setMinimumHeight(30);
    removeSelectedButton_->setToolTip(
        QStringLiteral("从归档中删除选中的文件或目录并写出新包（Delete，原包不变）"));
    removeSelectedButton_->setAccessibleName(QStringLiteral("从归档中删除所选路径"));

    appendJumpButton_ = new QPushButton(QStringLiteral("追加…"), actionButtonsWidget_);
    appendJumpButton_->setProperty("size", QStringLiteral("sm"));
    appendJumpButton_->setIconSize(QSize(14, 14));
    appendJumpButton_->setMinimumHeight(30);
    appendJumpButton_->setToolTip(QStringLiteral("基于当前归档追加新文件并写出新归档"));
    appendJumpButton_->setAccessibleName(QStringLiteral("向当前归档追加文件"));

    consolidateJumpButton_ = new QPushButton(QStringLiteral("整理…"), actionButtonsWidget_);
    consolidateJumpButton_->setProperty("size", QStringLiteral("sm"));
    consolidateJumpButton_->setIconSize(QSize(14, 14));
    consolidateJumpButton_->setMinimumHeight(30);
    consolidateJumpButton_->setToolTip(QStringLiteral("将当前归档的多代重压整理为单代新归档"));
    consolidateJumpButton_->setAccessibleName(QStringLiteral("整理当前归档"));

    btnGrid->addWidget(extractAllButton_, 0, 0);
    btnGrid->addWidget(extractSelectedButton_, 0, 1);
    btnGrid->addWidget(verifyButton_, 1, 0);
    btnGrid->addWidget(removeSelectedButton_, 1, 1);
    btnGrid->addWidget(appendJumpButton_, 2, 0);
    btnGrid->addWidget(consolidateJumpButton_, 2, 1);
    topLayout->addWidget(actionButtonsWidget_);

    paneLayout->addWidget(ctrlTop, 0);

    // Scrollable summary cards
    auto *scrollArea = new QScrollArea(pane);
    scrollArea->setObjectName(QStringLiteral("CtrlScroll"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    configureStableVerticalScrollBar(scrollArea);

    auto *scrollContent = new QWidget(scrollArea);
    auto *scrollLayout = new QVBoxLayout(scrollContent);
    scrollLayout->setContentsMargins(metrics::kSpace4, metrics::kSpace3, metrics::kSpace2,
                                     metrics::kSpace4);
    scrollLayout->setSpacing(metrics::kSpace3);

    // Card 1: Compression ratio
    ratioCard_ = new QFrame(scrollContent);
    ratioCard_->setProperty("card", true);
    auto *ratioLayout = new QVBoxLayout(ratioCard_);
    ratioLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                    metrics::kSpace3);
    ratioLayout->setSpacing(metrics::kSpace2);

    auto *ratioHeader = new QHBoxLayout();
    ratioHeader->setContentsMargins(0, 0, 0, 0);
    ratioHeader->setSpacing(metrics::kSpace2);
    auto *ratioTitle = new QLabel(QStringLiteral("节省空间"), ratioCard_);
    ratioTitle->setProperty("role", QStringLiteral("cardTitle"));

    ratioBadge_ = new QLabel(QStringLiteral("—"), ratioCard_);
    ratioBadge_->setTextFormat(Qt::PlainText);
    ratioBadge_->setProperty("role", QStringLiteral("metric"));

    ratioHeader->addWidget(ratioTitle);
    ratioHeader->addStretch(1);
    ratioHeader->addWidget(ratioBadge_);
    ratioLayout->addLayout(ratioHeader);

    sizeRatioValue_ = makeKvValue(ratioCard_, true);
    ratioLayout->addLayout(makeKvRow(QStringLiteral("归档 / 原始"), sizeRatioValue_, ratioCard_));

    ratioBar_ = new QProgressBar(ratioCard_);
    ratioBar_->setRange(0, kRatioScale);
    ratioBar_->setValue(0);
    ratioBar_->setTextVisible(false);
    ratioBar_->setFixedHeight(kRatioBarHeight);
    ratioLayout->addWidget(ratioBar_);
    scrollLayout->addWidget(ratioCard_);

    // Card 2: Canonical Seed & Summary
    seedCard_ = new QFrame(scrollContent);
    seedCard_->setProperty("card", true);
    auto *seedLayout = new QVBoxLayout(seedCard_);
    seedLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                   metrics::kSpace3);
    seedLayout->setSpacing(metrics::kSpace2);

    auto *seedTitle = new QLabel(QStringLiteral("规范 Seed 与摘要"), seedCard_);
    seedTitle->setProperty("role", QStringLiteral("cardTitle"));
    seedLayout->addWidget(seedTitle);

    auto *seedActionRow = new QHBoxLayout();
    seedActionRow->setContentsMargins(0, 0, 0, 0);
    seedActionRow->setSpacing(metrics::kSpace2);

    seedBadge_ = new QLabel(QStringLiteral("—"), seedCard_);
    seedBadge_->setTextFormat(Qt::PlainText);
    seedBadge_->setProperty("badge", QStringLiteral("neutral"));
    seedBadge_->setFont(monoFont());
    seedBadge_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    copySeedButton_ = new QPushButton(QStringLiteral("复制 Seed"), seedCard_);
    copySeedButton_->setProperty("variant", QStringLiteral("ghost"));
    copySeedButton_->setProperty("size", QStringLiteral("sm"));
    copySeedButton_->setIconSize(QSize(14, 14));
    copySeedButton_->setEnabled(false);
    copySeedButton_->setAccessibleName(QStringLiteral("复制归档的规范 Seed"));

    seedActionRow->addWidget(seedBadge_);
    seedActionRow->addStretch(1);
    seedActionRow->addWidget(copySeedButton_);
    seedLayout->addLayout(seedActionRow);

    tierValue_ = makeKvValue(seedCard_);
    countsValue_ = makeKvValue(seedCard_, false);
    genFramesValue_ = makeKvValue(seedCard_, false);
    decodeMemValue_ = makeKvValue(seedCard_, true);

    seedLayout->addLayout(makeKvRow(QStringLiteral("档位"), tierValue_, seedCard_));
    seedLayout->addLayout(makeKvRow(QStringLiteral("归档内容"), countsValue_, seedCard_));
    seedLayout->addLayout(makeKvRow(QStringLiteral("固实结构"), genFramesValue_, seedCard_));
    seedLayout->addLayout(makeKvRow(QStringLiteral("解包内存预估"), decodeMemValue_, seedCard_));
    // The archive format version (not the app version), so it sits with the other facts
    // about the archive rather than beside the page title.
    formatVersionValue_ = makeKvValue(seedCard_, true);
    formatVersionValue_->setText(QStringLiteral("—"));
    seedLayout->addLayout(makeKvRow(QStringLiteral("归档格式"), formatVersionValue_, seedCard_));

    recipeLineLabel_ = makeRecipeLineLabel(seedCard_);
    seedLayout->addWidget(recipeLineLabel_);

    strategyFeaturesLabel_ = new QLabel(seedCard_);
    strategyFeaturesLabel_->setTextFormat(Qt::PlainText);
    strategyFeaturesLabel_->setProperty("role", QStringLiteral("muted"));
    strategyFeaturesLabel_->setFont(uiFont());
    strategyFeaturesLabel_->setWordWrap(true);
    seedLayout->addWidget(strategyFeaturesLabel_);
    scrollLayout->addWidget(seedCard_);

    // Card 2b: an archive of another program (ADR-0023 / ADR-0024), shown instead of the Seed card.
    foreignCard_ = new QFrame(scrollContent);
    foreignCard_->setProperty("card", true);
    auto *foreignLayout = new QVBoxLayout(foreignCard_);
    foreignLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                      metrics::kSpace3);
    foreignLayout->setSpacing(metrics::kSpace2);
    auto *foreignTitle = new QLabel(QStringLiteral("其他程序的归档"), foreignCard_);
    foreignTitle->setProperty("role", QStringLiteral("cardTitle"));
    foreignLayout->addWidget(foreignTitle);
    foreignFormatValue_ = makeKvValue(foreignCard_, true);
    foreignCountsValue_ = makeKvValue(foreignCard_, false);
    foreignLayout->addLayout(
        makeKvRow(QStringLiteral("归档格式"), foreignFormatValue_, foreignCard_));
    foreignLayout->addLayout(
        makeKvRow(QStringLiteral("归档内容"), foreignCountsValue_, foreignCard_));
    foreignNoteLabel_ = new QLabel(foreignCard_);
    foreignNoteLabel_->setTextFormat(Qt::PlainText);
    foreignNoteLabel_->setProperty("role", QStringLiteral("muted"));
    foreignNoteLabel_->setFont(uiFont());
    foreignNoteLabel_->setWordWrap(true);
    // FMT-001: zip and tar names the archive does not mark as Unicode; shown only for such an
    // archive.
    foreignNameRow_ = new QWidget(foreignCard_);
    auto *nameRow = new QHBoxLayout(foreignNameRow_);
    nameRow->setContentsMargins(0, 0, 0, 0);
    nameRow->setSpacing(metrics::kSpace2);
    auto *nameKey = new QLabel(QStringLiteral("文件名编码"), foreignNameRow_);
    nameKey->setProperty("role", QStringLiteral("muted"));
    nameKey->setFont(uiFont());
    foreignNameCombo_ = makeComboBox(foreignNameRow_);
    foreignNameCombo_->setAccessibleName(QStringLiteral("文件名编码"));
    foreignNameCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    foreignNameCombo_->setMinimumWidth(0);
    {
        using seedarc::experimental::ForeignNameEncoding;
        const std::pair<const char *, ForeignNameEncoding> choices[] = {
            {"自动", ForeignNameEncoding::automatic},
            {"UTF-8", ForeignNameEncoding::utf8},
            {"GBK（简体中文）", ForeignNameEncoding::gbk},
            {"Big5（繁体中文）", ForeignNameEncoding::big5},
            {"Shift-JIS（日文）", ForeignNameEncoding::shift_jis},
            {"EUC-KR（韩文）", ForeignNameEncoding::euc_kr},
            {"CP437（西欧 DOS）", ForeignNameEncoding::cp437},
        };
        for (const auto &[shown, encoding] : choices) {
            foreignNameCombo_->addItem(QString::fromUtf8(shown), static_cast<int>(encoding));
        }
    }
    nameRow->addWidget(nameKey, 0, Qt::AlignVCenter);
    nameRow->addWidget(foreignNameCombo_, 1, Qt::AlignVCenter);
    foreignNameRow_->setVisible(false);
    foreignLayout->addWidget(foreignNameRow_);
    connect(foreignNameCombo_, &QComboBox::activated, this, [this](int index) {
        if (!archiveLoaded_ || !foreign_) {
            return;
        }
        emit foreignNameEncodingChosen(loadedArchivePath_,
                                       static_cast<seedarc::experimental::ForeignNameEncoding>(
                                           foreignNameCombo_->itemData(index).toInt()));
    });
    foreignLayout->addWidget(foreignNoteLabel_);
    foreignCard_->setVisible(false);
    scrollLayout->addWidget(foreignCard_);

    // Card 3: Recent Archives (shown when no archive is loaded)
    recentCard_ = new QFrame(scrollContent);
    recentCard_->setProperty("card", true);
    auto *recentLayout = new QVBoxLayout(recentCard_);
    recentLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                     metrics::kSpace3);
    recentLayout->setSpacing(metrics::kSpace2);

    auto *recentHeader = new QHBoxLayout();
    recentHeader->setContentsMargins(0, 0, 0, 0);
    recentHeader->setSpacing(metrics::kSpace2);
    auto *recentTitle = new QLabel(QStringLiteral("最近打开"), recentCard_);
    recentTitle->setProperty("role", QStringLiteral("cardTitle"));

    clearRecentButton_ = new QPushButton(QStringLiteral("清空"), recentCard_);
    clearRecentButton_->setProperty("variant", QStringLiteral("ghost"));
    clearRecentButton_->setProperty("size", QStringLiteral("sm"));
    clearRecentButton_->setVisible(false);
    clearRecentButton_->setAccessibleName(QStringLiteral("清空最近打开的归档记录"));

    recentHeader->addWidget(recentTitle);
    recentHeader->addStretch(1);
    recentHeader->addWidget(clearRecentButton_);
    recentLayout->addLayout(recentHeader);

    recentListContainer_ = new QWidget(recentCard_);
    recentListLayout_ = new QVBoxLayout(recentListContainer_);
    recentListLayout_->setContentsMargins(0, 0, 0, 0);
    recentListLayout_->setSpacing(metrics::kSpace1);
    recentLayout->addWidget(recentListContainer_);

    recentEmptyLabel_ = new QLabel(QStringLiteral("暂无最近打开的归档"), recentCard_);
    recentEmptyLabel_->setProperty("role", QStringLiteral("muted"));
    recentEmptyLabel_->setWordWrap(true);
    recentLayout->addWidget(recentEmptyLabel_);
    scrollLayout->addWidget(recentCard_);

    // Card 4: Extraction & verification runtime parameters (always visible)
    extractRuntimeCard_ = new QFrame(scrollContent);
    extractRuntimeCard_->setProperty("card", true);
    auto *rtLayout = new QVBoxLayout(extractRuntimeCard_);
    rtLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace3,
                                 metrics::kSpace3);
    rtLayout->setSpacing(metrics::kSpace2);

    auto *rtHeader = new QHBoxLayout();
    rtHeader->setContentsMargins(0, 0, 0, 0);
    rtHeader->setSpacing(metrics::kSpace2);
    auto *rtTitle = new QLabel(QStringLiteral("解压与校验参数"), extractRuntimeCard_);
    rtTitle->setProperty("role", QStringLiteral("cardTitle"));

    openSettingsButton_ = new QPushButton(QStringLiteral("调整"), extractRuntimeCard_);
    openSettingsButton_->setProperty("variant", QStringLiteral("ghost"));
    openSettingsButton_->setProperty("size", QStringLiteral("sm"));
    openSettingsButton_->setAccessibleName(QStringLiteral("前往全局设置调整解压与校验参数"));

    rtHeader->addWidget(rtTitle);
    rtHeader->addStretch(1);
    rtHeader->addWidget(openSettingsButton_);
    rtLayout->addLayout(rtHeader);

    runtimeJobsValue_ = makeKvValue(extractRuntimeCard_, false);
    runtimeMemValue_ = makeKvValue(extractRuntimeCard_, false);
    runtimeMaxOutValue_ = makeKvValue(extractRuntimeCard_, false);
    runtimeRecheckValue_ = makeKvValue(extractRuntimeCard_);
    runtimeRecheckValue_->setText(QStringLiteral("开启 (CRC32C)"));

    rtLayout->addLayout(
        makeKvRow(QStringLiteral("解码线程"), runtimeJobsValue_, extractRuntimeCard_));
    rtLayout->addLayout(
        makeKvRow(QStringLiteral("内存预算"), runtimeMemValue_, extractRuntimeCard_));
    rtLayout->addLayout(
        makeKvRow(QStringLiteral("输出上限"), runtimeMaxOutValue_, extractRuntimeCard_));
    rtLayout->addLayout(
        makeKvRow(QStringLiteral("落盘校验"), runtimeRecheckValue_, extractRuntimeCard_));
    scrollLayout->addWidget(extractRuntimeCard_);

    scrollLayout->addStretch(1);
    scrollArea->setWidget(scrollContent);
    paneLayout->addWidget(scrollArea, 1);

    // Wire left signals
    connect(browseButton_, &QPushButton::clicked, this, &BrowsePage::onBrowseArchiveClicked);
    connect(refreshButton_, &QPushButton::clicked, this, &BrowsePage::onRefreshClicked);
    connect(archivePathEdit_, &QLineEdit::textChanged, this, &BrowsePage::onArchivePathEdited);
    connect(archivePathEdit_, &QLineEdit::returnPressed, this, &BrowsePage::onRefreshClicked);
    connect(extractAllButton_, &QPushButton::clicked, this, &BrowsePage::onExtractAllClicked);
    connect(extractSelectedButton_, &QPushButton::clicked, this,
            &BrowsePage::onExtractSelectedClicked);
    connect(removeSelectedButton_, &QPushButton::clicked, this,
            &BrowsePage::onRemoveSelectedClicked);
    connect(verifyButton_, &QPushButton::clicked, this, &BrowsePage::onVerifyClicked);
    connect(appendJumpButton_, &QPushButton::clicked, this, &BrowsePage::onAppendJumpClicked);
    connect(consolidateJumpButton_, &QPushButton::clicked, this,
            &BrowsePage::onConsolidateJumpClicked);
    connect(copySeedButton_, &QPushButton::clicked, this, &BrowsePage::onCopySeedClicked);
    connect(clearRecentButton_, &QPushButton::clicked, this,
            &BrowsePage::clearRecentArchivesRequested);
    connect(openSettingsButton_, &QPushButton::clicked, this, &BrowsePage::openSettingsRequested);

    setRuntimeSummary(RuntimeConfig{});
    rebuildRecentList();

    return pane;
}

QWidget *BrowsePage::createRightCanvasPane() {
    auto *canvas = new QWidget(this);
    canvas->setObjectName(QStringLiteral("CanvasPane"));
    canvas->setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(canvas);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Top filter bar (controls left-aligned; middle-right stays open for window dragging)
    auto *bar = new QWidget(canvas);
    bar->setObjectName(QStringLiteral("CanvasBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(kCanvasBarMinHeight);

    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace1,
                                  metrics::kSpace3 + metrics::kCaptionControlsWidth,
                                  metrics::kSpace1);
    barLayout->setSpacing(metrics::kSpace2);

    filterEdit_ = new QLineEdit(bar);
    filterEdit_->setPlaceholderText(QStringLiteral("筛选路径…"));
    filterEdit_->setClearButtonEnabled(true);
    filterEdit_->setMinimumWidth(kFilterEditMinWidth);
    filterEdit_->setMaximumWidth(kFilterEditMaxWidth);
    filterEdit_->setAccessibleName(QStringLiteral("筛选归档内路径"));

    genHistoryToggleBtn_ = new QPushButton(QStringLiteral("代历史 (0)"), bar);
    genHistoryToggleBtn_->setProperty("segButton", true);
    genHistoryToggleBtn_->setCheckable(true);
    genHistoryToggleBtn_->setIconSize(QSize(14, 14));
    genHistoryToggleBtn_->setCursor(Qt::PointingHandCursor);
    genHistoryToggleBtn_->setToolTip(QStringLiteral("展开或收起归档的代历史面板"));
    genHistoryToggleBtn_->setAccessibleName(QStringLiteral("展开或收起代历史面板"));

    selectionCountLabel_ = new QLabel(QStringLiteral("未加载归档"), bar);
    selectionCountLabel_->setTextFormat(Qt::PlainText);
    selectionCountLabel_->setProperty("role", QStringLiteral("muted"));

    barLayout->addWidget(filterEdit_, 0, Qt::AlignVCenter);
    barLayout->addWidget(genHistoryToggleBtn_, 0, Qt::AlignVCenter);
    barLayout->addWidget(selectionCountLabel_, 0, Qt::AlignVCenter);
    barLayout->addStretch(1);
    layout->addWidget(bar, 0);

    // Collapsible Generation History panel (shown above nav bar and file table when loaded)
    auto *genHistoryContainer = new QWidget(canvas);
    auto *genContainerLayout = new QVBoxLayout(genHistoryContainer);
    genContainerLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace2, metrics::kSpace3,
                                           metrics::kSpace2);
    genContainerLayout->setSpacing(0);

    auto *genHistoryCard = new QFrame(genHistoryContainer);
    genHistoryCard->setProperty("card", true);
    auto *genCardLayout = new QVBoxLayout(genHistoryCard);
    genCardLayout->setContentsMargins(metrics::kSpace3, metrics::kSpace2, metrics::kSpace3,
                                      metrics::kSpace2);
    genCardLayout->setSpacing(metrics::kSpace2);

    auto *genHeaderRow = new QHBoxLayout();
    genHeaderRow->setContentsMargins(0, 0, 0, 0);
    genHeaderRow->setSpacing(metrics::kSpace2);

    auto *genTitleLabel = new QLabel(QStringLiteral("代的历史"), genHistoryCard);
    genTitleLabel->setProperty("role", QStringLiteral("cardTitle"));

    genCountBadge_ = new QLabel(QStringLiteral("共 0 代"), genHistoryCard);
    genCountBadge_->setTextFormat(Qt::PlainText);
    genCountBadge_->setProperty("badge", QStringLiteral("neutral"));
    genCountBadge_->setFont(uiFont());

    allGenerationsBtn_ = new QPushButton(QStringLiteral("全部代"), genHistoryCard);
    allGenerationsBtn_->setProperty("variant", QStringLiteral("ghost"));
    allGenerationsBtn_->setProperty("size", QStringLiteral("sm"));
    allGenerationsBtn_->setEnabled(false);
    allGenerationsBtn_->setToolTip(QStringLiteral("取消按代筛选，返回完整目录浏览"));
    allGenerationsBtn_->setAccessibleName(QStringLiteral("显示全部代的文件"));

    selectAllGensBtn_ = new QPushButton(QStringLiteral("全选"), genHistoryCard);
    selectAllGensBtn_->setProperty("variant", QStringLiteral("ghost"));
    selectAllGensBtn_->setProperty("size", QStringLiteral("sm"));
    selectAllGensBtn_->setVisible(false);
    selectAllGensBtn_->setToolTip(QStringLiteral("勾选全部代用于拆包"));
    selectAllGensBtn_->setAccessibleName(QStringLiteral("勾选全部代"));

    clearCheckedGensBtn_ = new QPushButton(QStringLiteral("清空勾选"), genHistoryCard);
    clearCheckedGensBtn_->setProperty("variant", QStringLiteral("ghost"));
    clearCheckedGensBtn_->setProperty("size", QStringLiteral("sm"));
    clearCheckedGensBtn_->setVisible(false);
    clearCheckedGensBtn_->setToolTip(QStringLiteral("取消所有已勾选的代"));
    clearCheckedGensBtn_->setAccessibleName(QStringLiteral("清空已勾选的代"));

    splitCheckedGensBtn_ = new QPushButton(QStringLiteral("拆包另存为新包…"), genHistoryCard);
    splitCheckedGensBtn_->setProperty("size", QStringLiteral("sm"));
    splitCheckedGensBtn_->setIconSize(QSize(14, 14));
    splitCheckedGensBtn_->setEnabled(false);
    splitCheckedGensBtn_->setVisible(false);
    splitCheckedGensBtn_->setToolTip(
        QStringLiteral("将已勾选的代按原顺序不重压拆出为新的 .sarc 归档"));
    splitCheckedGensBtn_->setAccessibleName(QStringLiteral("按已勾选的代拆包另存为新归档"));

    genHeaderRow->addWidget(genTitleLabel, 0, Qt::AlignVCenter);
    genHeaderRow->addWidget(genCountBadge_, 0, Qt::AlignVCenter);
    genHeaderRow->addStretch(1);
    genHeaderRow->addWidget(allGenerationsBtn_, 0, Qt::AlignVCenter);
    genHeaderRow->addWidget(selectAllGensBtn_, 0, Qt::AlignVCenter);
    genHeaderRow->addWidget(clearCheckedGensBtn_, 0, Qt::AlignVCenter);
    genHeaderRow->addWidget(splitCheckedGensBtn_, 0, Qt::AlignVCenter);
    genCardLayout->addLayout(genHeaderRow);

    auto *genHintLabel = new QLabel(
        QStringLiteral("点击行筛选该代新增文件；勾选代号复选框可按代拆包另存为新包（不重压）。"),
        genHistoryCard);
    genHintLabel->setProperty("role", QStringLiteral("muted"));
    genHintLabel->setWordWrap(true);
    genCardLayout->addWidget(genHintLabel);

    genTableView_ = new QTableView(genHistoryCard);
    genTableView_->setModel(genProxyModel_);
    genTableView_->setSelectionBehavior(QAbstractItemView::SelectRows);
    genTableView_->setSelectionMode(QAbstractItemView::SingleSelection);
    genTableView_->setSortingEnabled(false);
    genTableView_->setAlternatingRowColors(true);
    genTableView_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    genTableView_->setWordWrap(false);
    genTableView_->setShowGrid(false);
    genTableView_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    genTableView_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    genTableView_->verticalHeader()->setVisible(false);
    genTableView_->verticalHeader()->setDefaultSectionSize(kGenRowHeight);
    genTableView_->setAccessibleName(QStringLiteral("归档代历史列表"));
    genTableView_->installEventFilter(this);
    genTableView_->viewport()->installEventFilter(this);
    installFullRowHover(genTableView_);

    auto *genHeader = genTableView_->horizontalHeader();
    genHeader->setStretchLastSection(false);
    genHeader->setHighlightSections(false);
    genHeader->setMinimumSectionSize(44);
    genHeader->setSectionResizeMode(ArchiveGenerationsModel::ColumnIndex, QHeaderView::Interactive);
    genHeader->setSectionResizeMode(ArchiveGenerationsModel::ColumnFiles, QHeaderView::Interactive);
    genHeader->setSectionResizeMode(ArchiveGenerationsModel::ColumnFrames,
                                    QHeaderView::Interactive);
    genHeader->setSectionResizeMode(ArchiveGenerationsModel::ColumnRawBytes,
                                    QHeaderView::Interactive);
    genHeader->setSectionResizeMode(ArchiveGenerationsModel::ColumnSeed, QHeaderView::Interactive);
    genHeader->setSectionResizeMode(ArchiveGenerationsModel::ColumnRecipe, QHeaderView::Stretch);

    genTableView_->setColumnWidth(ArchiveGenerationsModel::ColumnIndex, kGenColIndexWidth);
    genTableView_->setColumnWidth(ArchiveGenerationsModel::ColumnFiles, kGenColFilesWidth);
    genTableView_->setColumnWidth(ArchiveGenerationsModel::ColumnFrames, kGenColFramesWidth);
    genTableView_->setColumnWidth(ArchiveGenerationsModel::ColumnRawBytes, kGenColRawBytesWidth);
    genTableView_->setColumnWidth(ArchiveGenerationsModel::ColumnSeed, kGenColSeedWidth);

    keepColumnsReadable(genTableView_,
                        {ArchiveGenerationsModel::ColumnIndex, ArchiveGenerationsModel::ColumnFiles,
                         ArchiveGenerationsModel::ColumnFrames,
                         ArchiveGenerationsModel::ColumnRawBytes,
                         ArchiveGenerationsModel::ColumnSeed});

    genCardLayout->addWidget(genTableView_);
    genContainerLayout->addWidget(genHistoryCard);

    genHistorySection_ = new CollapsibleSection(genHistoryContainer, canvas);
    genHistorySection_->setVisible(false);
    layout->addWidget(genHistorySection_, 0);

    // Explorer breadcrumb navigation bar (shown when an archive is loaded)
    navBar_ = new QWidget(canvas);
    navBar_->setObjectName(QStringLiteral("NavBar"));
    navBar_->setAttribute(Qt::WA_StyledBackground, true);
    navBar_->setMinimumHeight(kNavBarMinHeight);

    auto *navLayout = new QHBoxLayout(navBar_);
    navLayout->setContentsMargins(metrics::kSpace3, 0, metrics::kSpace4, 0);
    navLayout->setSpacing(metrics::kSpace2);

    upButton_ = new QPushButton(QStringLiteral("上一级"), navBar_);
    upButton_->setProperty("variant", QStringLiteral("ghost"));
    upButton_->setProperty("size", QStringLiteral("sm"));
    upButton_->setIconSize(QSize(14, 14));
    upButton_->setToolTip(QStringLiteral("返回上一级 (Backspace)"));
    navLayout->addWidget(upButton_, 0, Qt::AlignVCenter);

    auto *navSep = new QFrame(navBar_);
    navSep->setFrameShape(QFrame::VLine);
    navSep->setObjectName(QStringLiteral("NavSeparator"));
    navSep->setFixedSize(1, 16);
    navLayout->addWidget(navSep, 0, Qt::AlignVCenter);

    breadcrumbContainer_ = new QWidget(navBar_);
    breadcrumbLayout_ = new QHBoxLayout(breadcrumbContainer_);
    breadcrumbLayout_->setContentsMargins(0, 0, 0, 0);
    breadcrumbLayout_->setSpacing(metrics::kSpace1);
    navLayout->addWidget(breadcrumbContainer_, 1, Qt::AlignVCenter);

    dirSummaryLabel_ = new QLabel(navBar_);
    dirSummaryLabel_->setTextFormat(Qt::PlainText);
    dirSummaryLabel_->setProperty("role", QStringLiteral("muted"));
    navLayout->addWidget(dirSummaryLabel_, 0, Qt::AlignVCenter);

    navBar_->setVisible(false);
    layout->addWidget(navBar_, 0);

    // Stacked states: 0 = unloaded empty, 1 = table, 2 = empty folder / zero search, 3 = loading
    tableStack_ = new QStackedWidget(canvas);

    // Index 0: Unloaded empty state with dropWell and primary CTA
    auto *emptyPage = new QWidget(tableStack_);
    auto *emptyLayout = new QVBoxLayout(emptyPage);
    emptyLayout->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                    metrics::kSpace8);

    emptyFrame_ = new QFrame(emptyPage);
    emptyFrame_->setProperty("dropWell", true);
    emptyFrame_->setMinimumWidth(460);
    emptyFrame_->setMaximumWidth(520);
    auto *emptyInner = new QVBoxLayout(emptyFrame_);
    emptyInner->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                   metrics::kSpace8);
    emptyInner->setSpacing(metrics::kSpace3);

    emptyIconLabel_ = new QLabel(emptyFrame_);
    emptyIconLabel_->setAlignment(Qt::AlignCenter);
    emptyIconLabel_->setFixedSize(36, 36);

    emptyTitleLabel_ = new QLabel(QStringLiteral("选择或拖放归档"), emptyFrame_);
    emptyTitleLabel_->setAlignment(Qt::AlignCenter);
    emptyTitleLabel_->setProperty("role", QStringLiteral("pageTitle"));

    auto *emptySub =
        new QLabel(QStringLiteral("SeedArc 归档支持目录浏览、按需解压与完整性校验；\n"
                                  "zip、7z、tar、gz / bz2 / xz / zst、rar 可浏览并整包解压"),
                   emptyFrame_);
    emptySub->setAlignment(Qt::AlignCenter);
    emptySub->setProperty("role", QStringLiteral("muted"));
    emptySub->setWordWrap(true);

    emptyOpenButton_ = new QPushButton(QStringLiteral("选择归档…"), emptyFrame_);
    emptyOpenButton_->setProperty("variant", QStringLiteral("primary"));
    emptyOpenButton_->setMinimumHeight(metrics::kPrimaryBtnHeight);
    emptyOpenButton_->setAccessibleName(QStringLiteral("选择要打开的归档文件"));

    emptyInner->addWidget(emptyIconLabel_, 0, Qt::AlignCenter);
    emptyInner->addWidget(emptyTitleLabel_);
    emptyInner->addWidget(emptySub);
    emptyInner->addSpacing(metrics::kSpace1);
    emptyInner->addWidget(emptyOpenButton_, 0, Qt::AlignCenter);

    emptyLayout->addStretch(1);
    emptyLayout->addLayout(makeCenteredRow(emptyFrame_));
    emptyLayout->addStretch(1);

    // Index 1: Archive explorer table
    fileTableView_ = new QTableView(tableStack_);
    fileTableView_->setModel(proxyModel_);
    fileTableView_->setSelectionBehavior(QAbstractItemView::SelectRows);
    fileTableView_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    fileTableView_->setSortingEnabled(true);
    fileTableView_->setAlternatingRowColors(true);
    fileTableView_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fileTableView_->setWordWrap(false);
    fileTableView_->setShowGrid(false);
    fileTableView_->setIconSize(QSize(16, 16));
    fileTableView_->verticalHeader()->setVisible(false);
    fileTableView_->verticalHeader()->setDefaultSectionSize(32);
    fileTableView_->setAccessibleName(QStringLiteral("归档文件列表"));
    fileTableView_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(fileTableView_, &QWidget::customContextMenuRequested, this,
            &BrowsePage::onFileTableContextMenu);
    fileTableView_->installEventFilter(this);
    installFullRowHover(fileTableView_);

    auto *header = fileTableView_->horizontalHeader();
    header->setStretchLastSection(false);
    header->setHighlightSections(false);
    header->setMinimumSectionSize(36);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnName, QHeaderView::Stretch);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnSize, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnModified, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnGeneration, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnFrames, QHeaderView::Interactive);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnAlias, QHeaderView::Interactive);

    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnSize, kColSizeWidth);
    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnModified, kColModifiedWidth);
    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnGeneration, kColGenerationWidth);
    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnFrames, kColFramesWidth);
    fileTableView_->setColumnWidth(ArchiveBrowserModel::ColumnAlias, kColAliasWidth);
    fileTableView_->sortByColumn(ArchiveBrowserModel::ColumnName, Qt::AscendingOrder);
    keepColumnsReadable(fileTableView_,
                        {ArchiveBrowserModel::ColumnSize, ArchiveBrowserModel::ColumnModified,
                         ArchiveBrowserModel::ColumnGeneration, ArchiveBrowserModel::ColumnFrames,
                         ArchiveBrowserModel::ColumnAlias});

    // Index 2: Empty folder / zero search results state
    auto *emptyDirPage = new QWidget(tableStack_);
    auto *emptyDirLayout = new QVBoxLayout(emptyDirPage);
    emptyDirLayout->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                       metrics::kSpace8);

    auto *emptyDirFrame = new QFrame(emptyDirPage);
    emptyDirFrame->setProperty("card", true);
    emptyDirFrame->setMinimumWidth(340);
    emptyDirFrame->setMaximumWidth(440);
    auto *emptyDirInner = new QVBoxLayout(emptyDirFrame);
    emptyDirInner->setContentsMargins(metrics::kSpace6, metrics::kSpace6, metrics::kSpace6,
                                      metrics::kSpace6);
    emptyDirInner->setSpacing(metrics::kSpace3);

    emptyDirIconLabel_ = new QLabel(emptyDirFrame);
    emptyDirIconLabel_->setAlignment(Qt::AlignCenter);
    emptyDirIconLabel_->setFixedSize(32, 32);

    emptyDirTitleLabel_ = new QLabel(QStringLiteral("此文件夹为空"), emptyDirFrame);
    emptyDirTitleLabel_->setTextFormat(Qt::PlainText);
    emptyDirTitleLabel_->setAlignment(Qt::AlignCenter);
    emptyDirTitleLabel_->setProperty("role", QStringLiteral("pageTitle"));

    emptyDirSubLabel_ = new QLabel(emptyDirFrame);
    emptyDirSubLabel_->setAlignment(Qt::AlignCenter);
    emptyDirSubLabel_->setProperty("role", QStringLiteral("muted"));
    emptyDirSubLabel_->setWordWrap(true);
    emptyDirSubLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);

    emptyDirUpButton_ = new QPushButton(QStringLiteral("返回上一级"), emptyDirFrame);
    emptyDirUpButton_->setProperty("size", QStringLiteral("sm"));
    emptyDirUpButton_->setIconSize(QSize(14, 14));

    emptyDirInner->addWidget(emptyDirIconLabel_, 0, Qt::AlignCenter);
    emptyDirInner->addWidget(emptyDirTitleLabel_);
    emptyDirInner->addWidget(emptyDirSubLabel_);
    emptyDirInner->addWidget(emptyDirUpButton_, 0, Qt::AlignCenter);

    emptyDirLayout->addStretch(1);
    emptyDirLayout->addLayout(makeCenteredRow(emptyDirFrame));
    emptyDirLayout->addStretch(1);

    // Index 3: Loading state
    auto *loadingPage = new QWidget(tableStack_);
    auto *loadingLayout = new QVBoxLayout(loadingPage);
    loadingLayout->setContentsMargins(metrics::kSpace8, metrics::kSpace8, metrics::kSpace8,
                                      metrics::kSpace8);

    auto *loadingFrame = new QFrame(loadingPage);
    loadingFrame->setProperty("card", true);
    loadingFrame->setMinimumWidth(340);
    loadingFrame->setMaximumWidth(440);
    auto *loadingInner = new QVBoxLayout(loadingFrame);
    loadingInner->setContentsMargins(metrics::kSpace6, metrics::kSpace6, metrics::kSpace6,
                                     metrics::kSpace6);
    loadingInner->setSpacing(metrics::kSpace3);

    loadingIconLabel_ = new QLabel(loadingFrame);
    loadingIconLabel_->setAlignment(Qt::AlignCenter);
    loadingIconLabel_->setFixedSize(36, 36);

    auto *loadingTitle = new QLabel(QStringLiteral("正在读取归档…"), loadingFrame);
    loadingTitle->setAlignment(Qt::AlignCenter);
    loadingTitle->setProperty("role", QStringLiteral("pageTitle"));

    loadingSubLabel_ = new QLabel(loadingFrame);
    loadingSubLabel_->setAlignment(Qt::AlignCenter);
    loadingSubLabel_->setProperty("role", QStringLiteral("muted"));
    loadingSubLabel_->setWordWrap(true);
    loadingSubLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    setProseText(loadingSubLabel_, QStringLiteral("正在解析归档头、规范 Seed 与目录索引…"));

    loadingProgressBar_ = new QProgressBar(loadingFrame);
    loadingProgressBar_->setRange(0, 1);
    loadingProgressBar_->setValue(0);
    loadingProgressBar_->setTextVisible(false);
    loadingProgressBar_->setFixedHeight(kRatioBarHeight);
    loadingProgressBar_->setMinimumWidth(220);

    loadingInner->addWidget(loadingIconLabel_, 0, Qt::AlignCenter);
    loadingInner->addWidget(loadingTitle);
    loadingInner->addWidget(loadingSubLabel_);
    loadingInner->addWidget(loadingProgressBar_, 0, Qt::AlignCenter);

    loadingLayout->addStretch(1);
    loadingLayout->addLayout(makeCenteredRow(loadingFrame));
    loadingLayout->addStretch(1);

    tableStack_->addWidget(emptyPage);
    tableStack_->addWidget(fileTableView_);
    tableStack_->addWidget(emptyDirPage);
    tableStack_->addWidget(loadingPage);
    tableStack_->setCurrentIndex(kStackEmptyUnloaded);
    layout->addWidget(tableStack_, 1);

    connect(emptyOpenButton_, &QPushButton::clicked, this, &BrowsePage::onBrowseArchiveClicked);
    connect(genHistoryToggleBtn_, &QPushButton::clicked, this,
            &BrowsePage::onToggleGenHistoryClicked);
    connect(allGenerationsBtn_, &QPushButton::clicked, this,
            &BrowsePage::onShowAllGenerationsClicked);
    connect(selectAllGensBtn_, &QPushButton::clicked, this,
            &BrowsePage::onSelectAllGenerationsClicked);
    connect(clearCheckedGensBtn_, &QPushButton::clicked, this,
            &BrowsePage::onClearCheckedGenerationsClicked);
    connect(splitCheckedGensBtn_, &QPushButton::clicked, this,
            &BrowsePage::onSplitGenerationsClicked);
    connect(genProxyModel_, &GenerationDisplayProxyModel::checkedGenerationsChanged, this,
            &BrowsePage::onCheckedGenerationsChanged);
    connect(genTableView_, &QTableView::clicked, this, &BrowsePage::onGenerationRowClicked);
    connect(upButton_, &QPushButton::clicked, this, &BrowsePage::onUpClicked);
    connect(emptyDirUpButton_, &QPushButton::clicked, this, &BrowsePage::onUpClicked);
    connect(filterEdit_, &QLineEdit::textChanged, this, &BrowsePage::onFilterTextChanged);
    connect(fileTableView_, &QTableView::doubleClicked, this, &BrowsePage::onRowActivated);
    connect(fileTableView_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &BrowsePage::onTableSelectionChanged);
    connect(browserModel_, &ArchiveBrowserModel::navigationChanged, this,
            &BrowsePage::onNavigationChanged);

    return canvas;
}

void BrowsePage::openArchivePath(const QString &archivePath, bool triggerInspect) {
    if (running_) {
        return;
    }
    const QString nativePath = QDir::toNativeSeparators(archivePath.trimmed());
    if (nativePath.isEmpty()) {
        return;
    }
    archivePathEdit_->setText(nativePath);
    if (triggerInspect) {
        setLoadingState(true, nativePath);
        emit inspectRequested(nativePath);
        if (!running_) {
            setLoadingState(false);
        }
    }
}

void BrowsePage::setArchiveData(const QString &archivePath,
                                const seedarc::experimental::ArchiveDescription &description,
                                const seedarc::experimental::ArchiveListing &listing) {
    filterDebounceTimer_->stop();
    resetCopySeedFeedback();
    loading_ = false;
    archiveLoaded_ = true;
    foreign_ = false;
    syncForeignUi();
    loadedArchivePath_ = archivePath;
    archivePathEdit_->setToolTip(plainToolTip(archivePath));
    loadedFileCount_ = description.files;
    loadedSeedHex_ = formatSeedHex(description.recipe_seed);

    formatVersionValue_->setText(QStringLiteral("v%1").arg(description.format_version));

    ratioBadge_->setText(formatSavedPercent(description.archive_bytes, description.expanded_bytes));
    sizeRatioValue_->setText(QStringLiteral("%1 / %2").arg(
        formatBytes(description.archive_bytes), formatBytes(description.expanded_bytes)));
    int ratioBarTarget = 0;
    if (description.expanded_bytes > 0) {
        // The bar shows the share saved, so a fuller bar means a better result.
        const double ratio =
            1.0 - std::min(1.0, static_cast<double>(description.archive_bytes) /
                                    static_cast<double>(description.expanded_bytes));
        ratioBarTarget =
            std::clamp(static_cast<int>(std::lround(ratio * static_cast<double>(kRatioScale))), 0,
                       kRatioScale);
    }
    ratioBar_->setRange(0, kRatioScale);

    seedBadge_->setText(loadedSeedHex_);
    tierValue_->setText(tierLabelFromRecipe(description.recipe));
    countsValue_->setText(QStringLiteral("%1 文件 · %2 空目录 · %3 别名")
                              .arg(description.files)
                              .arg(description.empty_directories)
                              .arg(description.alias_files));
    genFramesValue_->setText(QStringLiteral("%1 代 · %2 帧")
                                 .arg(description.generations.size())
                                 .arg(description.frames));

    const auto decodeMem = seedarc::experimental::recipe_decode_memory(description.recipe);
    decodeMemValue_->setText(decodeMem ? formatBytes(*decodeMem) : QStringLiteral("—"));

    recipeLineLabel_->setText(fromArchivePath(description.recipe));
    if (strategyFeaturesLabel_ != nullptr) {
        strategyFeaturesLabel_->setText(formatRecipeFeatures(description.recipe));
    }

    genModel_->setGenerations(description.generations);
    if (genProxyModel_ != nullptr) {
        genProxyModel_->clearCheckedGenerations();
    }
    suppressNextGenRowClick_ = false;
    if (genCountBadge_ != nullptr) {
        genCountBadge_->setText(QStringLiteral("共 %1 代").arg(description.generations.size()));
    }
    updateGenerationTableHeight();
    syncGenerationSplitUi();

    // The history panel starts collapsed: the file list is what most people open an archive
    // for. With several generations the top-bar button (「代历史 (N)」) offers it; a
    // single-generation archive has no history to show, so the button stays hidden.
    loadedGenerationCount_ = description.generations.size();
    if (genHistoryToggleBtn_ != nullptr) {
        const QSignalBlocker blocker(genHistoryToggleBtn_);
        genHistoryToggleBtn_->setChecked(false);
    }
    if (genHistorySection_ != nullptr) {
        genHistorySection_->setVisible(true);
        genHistorySection_->setExpandedImmediate(false);
    }

    if (filterEdit_ != nullptr) {
        const QSignalBlocker blocker(filterEdit_);
        filterEdit_->clear();
    }
    browserModel_->setListing(listing);
    syncArchiveChromeVisibility();
    animateProgressBar(ratioBar_, ratioBarTarget, 240);
    onNavigationChanged();
    emit archiveStateChanged();
}

void BrowsePage::setForeignArchiveData(const QString &archivePath,
                                       const seedarc::experimental::ForeignListing &listing,
                                       std::uint64_t archiveBytes,
                                       seedarc::experimental::ForeignNameEncoding nameEncoding) {
    filterDebounceTimer_->stop();
    resetCopySeedFeedback();
    loading_ = false;
    archiveLoaded_ = true;
    foreign_ = true;
    loadedArchivePath_ = archivePath;
    archivePathEdit_->setToolTip(plainToolTip(archivePath));
    loadedSeedHex_.clear();

    const ForeignView view = foreignView(listing);
    loadedFileCount_ = view.files;

    QString format = QString::fromLatin1(
        seedarc::experimental::foreign_format_name(listing.layers.outer).data());
    if (listing.layers.inner) {
        format = QString::fromLatin1(
                     seedarc::experimental::foreign_format_name(*listing.layers.inner).data()) +
                 QStringLiteral(" · ") + format;
    }
    foreignFormatValue_->setText(format);
    QString counts = QStringLiteral("%1 文件 · %2 目录").arg(view.files).arg(view.directories);
    if (view.skipped > 0) {
        counts += QStringLiteral(" · %1 链接或特殊项").arg(view.skipped);
    }
    foreignCountsValue_->setText(counts);
    QString note =
        QStringLiteral("只能整包解压。名字按 SeedArc 的路径规则检查，不合规的包整个拒绝；"
                       "链接、设备等特殊项不写出。");
    if (view.encrypted > 0) {
        note += QStringLiteral("\n%1 项已加密，解压时需要密码。").arg(view.encrypted);
    }
    // Shown for an archive with legacy names, and kept after a choice so the user can go back.
    using seedarc::experimental::ForeignNameEncoding;
    const bool legacy = listing.legacy_names.has_value();
    foreignNameRow_->setVisible(legacy || nameEncoding != ForeignNameEncoding::automatic);
    {
        const QSignalBlocker blocker(foreignNameCombo_);
        foreignNameCombo_->setItemText(
            0, nameEncoding == ForeignNameEncoding::automatic && legacy
                   ? QStringLiteral("自动（猜测为 %1）")
                         .arg(foreignNameCombo_
                                  ->itemText(foreignNameCombo_->findData(
                                      static_cast<int>(*listing.legacy_names)))
                                  .section(QStringLiteral("（"), 0, 0))
                   : QStringLiteral("自动"));
        foreignNameCombo_->setCurrentIndex(
            std::max(0, foreignNameCombo_->findData(static_cast<int>(nameEncoding))));
    }
    if (legacy) {
        note += QStringLiteral("\n部分文件名未标明 Unicode，现按所选编码读取；名字显示不对时"
                               "可改选编码，解压按同一编码。");
    }
    foreignNoteLabel_->setText(note);

    // Sizes come from the archive's own records; a stream without one leaves the total unknown.
    if (view.allSizesKnown) {
        ratioBadge_->setText(formatSavedPercent(archiveBytes, view.bytes));
        sizeRatioValue_->setText(
            QStringLiteral("%1 / %2").arg(formatBytes(archiveBytes), formatBytes(view.bytes)));
    } else {
        ratioBadge_->setText(QStringLiteral("—"));
        sizeRatioValue_->setText(QStringLiteral("%1 / —").arg(formatBytes(archiveBytes)));
    }
    int ratioBarTarget = 0;
    if (view.allSizesKnown && view.bytes > 0) {
        const double ratio = 1.0 - std::min(1.0, static_cast<double>(archiveBytes) /
                                                     static_cast<double>(view.bytes));
        ratioBarTarget =
            std::clamp(static_cast<int>(std::lround(ratio * static_cast<double>(kRatioScale))), 0,
                       kRatioScale);
    }
    ratioBar_->setRange(0, kRatioScale);

    genModel_->clear();
    if (genProxyModel_ != nullptr) {
        genProxyModel_->clearCheckedGenerations();
    }
    suppressNextGenRowClick_ = false;
    loadedGenerationCount_ = 0;
    if (genHistoryToggleBtn_ != nullptr) {
        const QSignalBlocker blocker(genHistoryToggleBtn_);
        genHistoryToggleBtn_->setChecked(false);
    }
    if (genHistorySection_ != nullptr) {
        genHistorySection_->setExpandedImmediate(false);
        genHistorySection_->setVisible(false);
    }
    if (filterEdit_ != nullptr) {
        const QSignalBlocker blocker(filterEdit_);
        filterEdit_->clear();
    }
    browserModel_->setListing(view.listing);
    syncForeignUi();
    syncArchiveChromeVisibility();
    animateProgressBar(ratioBar_, ratioBarTarget, 240);
    onNavigationChanged();
    emit archiveStateChanged();
}

void BrowsePage::clearArchiveView() {
    filterDebounceTimer_->stop();
    resetCopySeedFeedback();
    loading_ = false;
    archiveLoaded_ = false;
    foreign_ = false;
    loadedArchivePath_.clear();
    loadedSeedHex_.clear();
    loadedFileCount_ = 0;

    formatVersionValue_->setText(QStringLiteral("—"));
    ratioBadge_->setText(QStringLiteral("—"));
    sizeRatioValue_->setText(QStringLiteral("—"));
    ratioBar_->setRange(0, kRatioScale);
    animateProgressBar(ratioBar_, 0, 0);

    seedBadge_->setText(QStringLiteral("—"));
    tierValue_->setText(QStringLiteral("—"));
    countsValue_->setText(QStringLiteral("—"));
    genFramesValue_->setText(QStringLiteral("—"));
    decodeMemValue_->setText(QStringLiteral("—"));
    recipeLineLabel_->setText(QStringLiteral("—"));
    if (strategyFeaturesLabel_ != nullptr) {
        strategyFeaturesLabel_->clear();
    }

    genModel_->clear();
    if (genProxyModel_ != nullptr) {
        genProxyModel_->clearCheckedGenerations();
    }
    suppressNextGenRowClick_ = false;
    if (genCountBadge_ != nullptr) {
        genCountBadge_->setText(QStringLiteral("共 0 代"));
    }
    if (genHistoryToggleBtn_ != nullptr) {
        const QSignalBlocker blocker(genHistoryToggleBtn_);
        genHistoryToggleBtn_->setChecked(false);
    }
    if (genHistorySection_ != nullptr) {
        genHistorySection_->setExpandedImmediate(false);
        genHistorySection_->setVisible(false);
    }

    if (filterEdit_ != nullptr) {
        const QSignalBlocker blocker(filterEdit_);
        filterEdit_->clear();
    }

    browserModel_->clear();
    syncForeignUi();
    syncArchiveChromeVisibility();
    syncGenerationFilterUi();
    syncTableStack();
    updateSelectionCountLabel();
    updateActionStates();
    emit archiveStateChanged();
}

void BrowsePage::setRunning(bool running) {
    running_ = running;
    archivePathEdit_->setEnabled(!running);
    browseButton_->setEnabled(!running);
    foreignNameCombo_->setEnabled(!running);
    if (emptyOpenButton_ != nullptr) {
        emptyOpenButton_->setEnabled(!running);
    }
    if (clearRecentButton_ != nullptr) {
        clearRecentButton_->setEnabled(!running);
    }
    if (openSettingsButton_ != nullptr) {
        openSettingsButton_->setEnabled(!running);
    }
    if (recentListContainer_ != nullptr) {
        recentListContainer_->setEnabled(!running);
    }
    if (!running && loading_) {
        loading_ = false;
        syncTableStack();
    }
    updateActionStates();
}

void BrowsePage::setRecentArchives(const QStringList &paths) {
    recentArchivePaths_ = paths;
    rebuildRecentList();
}

void BrowsePage::setUtcTimes(bool utc) { browserModel_->setUtcTimes(utc); }

void BrowsePage::setRuntimeSummary(const RuntimeConfig &runtime) {
    if (runtimeJobsValue_ != nullptr) {
        runtimeJobsValue_->setText(
            runtime.extractJobs.has_value()
                ? QStringLiteral("%1 线程").arg(static_cast<qulonglong>(*runtime.extractJobs))
                : QStringLiteral("auto"));
    }
    if (runtimeMemValue_ != nullptr) {
        runtimeMemValue_->setText(runtime.memoryBudgetBytes.has_value()
                                      ? formatCompactByteLimit(*runtime.memoryBudgetBytes)
                                      : QStringLiteral("按档位默认"));
    }
    if (runtimeMaxOutValue_ != nullptr) {
        runtimeMaxOutValue_->setText(runtime.maxOutputBytes.has_value()
                                         ? formatCompactByteLimit(*runtime.maxOutputBytes)
                                         : QStringLiteral("不限"));
    }
    if (runtimeRecheckValue_ != nullptr) {
        runtimeRecheckValue_->setText(runtime.recheckContents
                                          ? QStringLiteral("开启 (CRC32C)")
                                          : QStringLiteral("仅解码校验 (--no-recheck)"));
    }
}

void BrowsePage::setLoadingState(bool loading, const QString &archivePath) {
    loading_ = loading;
    if (loading) {
        updateLoadingVisuals(archivePath);
    }
    syncTableStack();
}

void BrowsePage::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    configureLineEditClearIcon(archivePathEdit_, tokens_);
    configureLineEditClearIcon(filterEdit_, tokens_);

    refreshButton_->setIcon(makeIcon(IconKind::Refresh, tokens_.iconMuted, 14));
    copySeedButton_->setIcon(copyFeedbackActive_ ? makeIcon(IconKind::Check, tokens_.ok, 14)
                                                 : makeIcon(IconKind::Copy, tokens_.iconMuted, 14));
    if (appendJumpButton_ != nullptr) {
        appendJumpButton_->setIcon(makeIcon(IconKind::Append, tokens_.iconMuted, 14));
    }
    if (consolidateJumpButton_ != nullptr) {
        consolidateJumpButton_->setIcon(makeIcon(IconKind::Consolidate, tokens_.iconMuted, 14));
    }
    if (removeSelectedButton_ != nullptr) {
        removeSelectedButton_->setIcon(makeIcon(IconKind::Remove, tokens_.iconMuted, 14));
    }
    updateUpButtonVisual();

    proxyModel_->setThemeVisuals(makeIcon(IconKind::Folder, tokens_.accentFg, 16),
                                 makeIcon(IconKind::File, tokens_.iconMuted, 16), tokens_.accentFg);
    if (genProxyModel_ != nullptr) {
        genProxyModel_->setThemeVisuals(tokens_.accentFg);
    }
    syncGenerationFilterUi();
    syncGenerationSplitUi();

    const qreal dpr = devicePixelRatioF();
    if (emptyIconLabel_ != nullptr) {
        emptyIconLabel_->setPixmap(
            makeIcon(IconKind::Archive, tokens_.iconMuted, 32).pixmap(QSize(32, 32), dpr));
    }
    if (loadingIconLabel_ != nullptr) {
        loadingIconLabel_->setPixmap(
            makeIcon(IconKind::Archive, tokens_.accentFg, 32).pixmap(QSize(32, 32), dpr));
    }
    if (recentListContainer_ != nullptr) {
        const QIcon archiveIcon = makeIcon(IconKind::Archive, tokens_.iconMuted, 14);
        for (auto *btn : recentListContainer_->findChildren<QPushButton *>()) {
            btn->setIcon(archiveIcon);
        }
    }
    updateEmptyDirVisuals();
}

void BrowsePage::dragEnterEvent(QDragEnterEvent *event) {
    if (event == nullptr) {
        return;
    }
    if (running_ || !event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            const QString path = url.toLocalFile();
            if (isOpenableArchiveName(path) && !fsPathIsDirectory(path)) {
                event->acceptProposedAction();
                setDragActive(true);
                return;
            }
        }
    }
    event->ignore();
}

void BrowsePage::dragLeaveEvent(QDragLeaveEvent *event) {
    setDragActive(false);
    QWidget::dragLeaveEvent(event);
}

void BrowsePage::dropEvent(QDropEvent *event) {
    setDragActive(false);
    if (running_ || event == nullptr || !event->mimeData()->hasUrls()) {
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            const QString path = url.toLocalFile();
            if (isOpenableArchiveName(path) && !fsPathIsDirectory(path)) {
                openArchivePath(path, true);
                event->acceptProposedAction();
                return;
            }
        }
    }
}

void BrowsePage::keyPressEvent(QKeyEvent *event) {
    if (event != nullptr && archiveLoaded_) {
        if (event->key() == Qt::Key_F && (event->modifiers() & Qt::ControlModifier)) {
            if (filterEdit_ != nullptr) {
                filterEdit_->setFocus(Qt::ShortcutFocusReason);
                filterEdit_->selectAll();
            }
            event->accept();
            return;
        }
        const bool inLineEdit = qobject_cast<QLineEdit *>(QApplication::focusWidget()) != nullptr;
        if (!inLineEdit && event->key() == Qt::Key_Backspace &&
            (browserModel_->canGoUp() || browserModel_->isSearching() ||
             browserModel_->isGenerationFiltered() || filterDebounceTimer_->isActive())) {
            onUpClicked();
            event->accept();
            return;
        }
        if (!inLineEdit && event->key() == Qt::Key_Delete && !running_ && selectedRowCount() > 0) {
            onRemoveSelectedClicked();
            event->accept();
            return;
        }
        if (!inLineEdit && event->key() == Qt::Key_C &&
            (event->modifiers() & Qt::ControlModifier) && selectedRowCount() > 0) {
            onCopySelectedPathsClicked();
            event->accept();
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

bool BrowsePage::eventFilter(QObject *watched, QEvent *event) {
    if (watched == fileTableView_ && event != nullptr && event->type() == QEvent::KeyPress) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Delete && archiveLoaded_ && !running_ &&
            selectedRowCount() > 0) {
            onRemoveSelectedClicked();
            return true;
        }
        if (keyEvent->key() == Qt::Key_C && (keyEvent->modifiers() & Qt::ControlModifier) &&
            archiveLoaded_ && selectedRowCount() > 0) {
            onCopySelectedPathsClicked();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Backspace) {
            if (browserModel_->canGoUp() || browserModel_->isSearching() ||
                browserModel_->isGenerationFiltered() || filterDebounceTimer_->isActive()) {
                onUpClicked();
                return true;
            }
        } else if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (fileTableView_->selectionModel() != nullptr) {
                const QModelIndexList rows =
                    fileTableView_->selectionModel()->selectedRows(ArchiveBrowserModel::ColumnName);
                if (rows.size() == 1) {
                    const QModelIndex src = proxyModel_->mapToSource(rows.front());
                    if (browserModel_->isDirectoryAt(src.row())) {
                        onRowActivated(rows.front());
                        return true;
                    }
                }
            }
        }
    } else if (genTableView_ != nullptr && watched == genTableView_->viewport() &&
               event != nullptr) {
        if (event->type() == QEvent::MouseButtonPress) {
            suppressNextGenRowClick_ = false;
            if (genProxyModel_ != nullptr) {
                genProxyModel_->clearCheckboxToggledFlag();
            }
        } else if (event->type() == QEvent::MouseButtonRelease) {
            const auto *mouseEvent = static_cast<QMouseEvent *>(event);
            if (mouseEvent->button() == Qt::LeftButton) {
                const QPoint pos = mouseEvent->pos();
                const QModelIndex idx = genTableView_->indexAt(pos);
                if (isPointOnGenCheckbox(idx, pos)) {
                    suppressNextGenRowClick_ = true;
                }
            }
        }
    } else if (watched == genTableView_ && event != nullptr && event->type() == QEvent::KeyPress) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Space) {
            const QModelIndex current = genTableView_->currentIndex();
            if (current.isValid() && genProxyModel_ != nullptr) {
                genProxyModel_->toggleRowChecked(current.row());
                return true;
            }
        } else if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            const QModelIndex current = genTableView_->currentIndex();
            if (current.isValid()) {
                suppressNextGenRowClick_ = false;
                if (genProxyModel_ != nullptr) {
                    genProxyModel_->clearCheckboxToggledFlag();
                }
                onGenerationRowClicked(current);
                return true;
            }
        } else if (keyEvent->key() == Qt::Key_Escape && browserModel_->isGenerationFiltered()) {
            browserModel_->setGenerationFilter(std::nullopt);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void BrowsePage::onBrowseArchiveClicked() {
    const QString current = archivePathEdit_->text().trimmed();
    const QString startDir =
        current.isEmpty() ? QDir::homePath() : QFileInfo(current).absolutePath();
    const QString selected =
        QFileDialog::getOpenFileName(this, QStringLiteral("选择归档文件"), startDir,
                                     QStringLiteral("所有支持的归档 (*.sarc %1);;"
                                                    "SeedArc 归档 (*.sarc);;"
                                                    "其他程序的归档 (%1);;所有文件 (*)")
                                         .arg(foreignArchivePatterns()));
    if (selected.isEmpty()) {
        return;
    }
    openArchivePath(selected, true);
}

void BrowsePage::onArchivePathEdited() {
    const QString current = archivePathEdit_->text().trimmed();
    if (archiveLoaded_ && current != loadedArchivePath_) {
        clearArchiveView();
    }
    updateActionStates();
}

void BrowsePage::onRefreshClicked() {
    if (running_) {
        return;
    }
    const QString path = archivePathEdit_->text().trimmed();
    if (path.isEmpty()) {
        showThemedDialog(this, QMessageBox::Warning, QStringLiteral("未指定归档"),
                         QStringLiteral("请先选择或输入一个归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    setLoadingState(true, path);
    emit inspectRequested(path);
    if (!running_) {
        setLoadingState(false);
    }
}

void BrowsePage::onVerifyClicked() {
    if (running_ || foreign_) {
        return;
    }
    const QString path = archivePathEdit_->text().trimmed();
    if (path.isEmpty()) {
        showThemedDialog(this, QMessageBox::Warning, QStringLiteral("未指定归档"),
                         QStringLiteral("请先选择或输入要校验的归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    emit verifyRequested(path);
}

void BrowsePage::onExtractAllClicked() {
    if (running_) {
        return;
    }
    const QString path = archivePathEdit_->text().trimmed();
    if (path.isEmpty()) {
        showThemedDialog(this, QMessageBox::Warning, QStringLiteral("未指定归档"),
                         QStringLiteral("请先选择或输入要解压的归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    emit extractRequested(path, {});
}

void BrowsePage::onExtractSelectedClicked() {
    if (running_ || foreign_) {
        return; // a foreign archive is extracted whole
    }
    const QString path = archivePathEdit_->text().trimmed();
    if (path.isEmpty()) {
        showThemedDialog(this, QMessageBox::Warning, QStringLiteral("未指定归档"),
                         QStringLiteral("请先选择或输入要解压的归档文件路径。"));
        archivePathEdit_->setFocus();
        return;
    }
    const QStringList selected = selectedArchivePaths();
    if (selected.isEmpty()) {
        showThemedDialog(this, QMessageBox::Information, QStringLiteral("未选择文件"),
                         QStringLiteral("请先在文件列表中选择至少一项要解压的文件。"));
        return;
    }
    emit extractRequested(path, selected);
}

void BrowsePage::onRemoveSelectedClicked() {
    if (running_ || !archiveLoaded_ || foreign_ || loadedArchivePath_.isEmpty()) {
        return;
    }
    const QStringList selected = selectedArchivePaths();
    if (selected.isEmpty()) {
        showThemedDialog(this, QMessageBox::Information, QStringLiteral("未选择项目"),
                         QStringLiteral("请先在文件列表中选择至少一个要删除的文件或目录。"));
        return;
    }
    emit removePathsRequested(loadedArchivePath_, selected);
}

void BrowsePage::onCopySelectedPathsClicked() {
    const QStringList selected = selectedArchivePaths();
    if (selected.isEmpty()) {
        return;
    }
    if (QClipboard *cb = QApplication::clipboard(); cb != nullptr) {
        cb->setText(selected.join(QLatin1Char('\n')));
    }
}

void BrowsePage::onFileTableContextMenu(const QPoint &viewportPos) {
    if (!archiveLoaded_ || fileTableView_ == nullptr) {
        return;
    }
    const QModelIndex hit = fileTableView_->indexAt(viewportPos);
    if (hit.isValid() && fileTableView_->selectionModel() != nullptr &&
        !fileTableView_->selectionModel()->isRowSelected(hit.row(), hit.parent())) {
        fileTableView_->selectRow(hit.row());
    }
    const QStringList selected = selectedArchivePaths();
    if (selected.isEmpty()) {
        return;
    }

    QMenu menu(fileTableView_);
    QAction *actExtract = nullptr;
    QAction *actRemove = nullptr;
    if (!foreign_) {
        actExtract = menu.addAction(makeIcon(IconKind::Archive, tokens_.accentFg, 14),
                                    QStringLiteral("解压所选 (%1)…").arg(selected.size()));
        actExtract->setEnabled(!running_);
        actRemove =
            menu.addAction(makeIcon(IconKind::Remove, tokens_.err, 14),
                           QStringLiteral("从归档中删除所选 (%1)…\tDelete").arg(selected.size()));
        actRemove->setEnabled(!running_);
        menu.addSeparator();
    }
    auto *actCopyPath = menu.addAction(makeIcon(IconKind::Copy, tokens_.iconMuted, 14),
                                       QStringLiteral("复制归档路径\tCtrl+C"));

    QAction *chosen = menu.exec(fileTableView_->viewport()->mapToGlobal(viewportPos));
    if (chosen == nullptr) {
        return;
    }
    if (chosen == actExtract) {
        onExtractSelectedClicked();
    } else if (chosen == actRemove) {
        onRemoveSelectedClicked();
    } else if (chosen == actCopyPath) {
        onCopySelectedPathsClicked();
    }
}

void BrowsePage::onAppendJumpClicked() {
    if (running_ || !archiveLoaded_ || foreign_ || loadedArchivePath_.isEmpty()) {
        return;
    }
    emit appendToArchiveRequested(loadedArchivePath_);
}

void BrowsePage::onConsolidateJumpClicked() {
    if (running_ || !archiveLoaded_ || foreign_ || loadedArchivePath_.isEmpty()) {
        return;
    }
    emit consolidateArchiveRequested(loadedArchivePath_);
}

void BrowsePage::onCopySeedClicked() {
    if (loadedSeedHex_.isEmpty()) {
        return;
    }
    if (QClipboard *cb = QApplication::clipboard(); cb != nullptr) {
        cb->setText(loadedSeedHex_);
    }
    copyFeedbackActive_ = true;
    copySeedButton_->setText(QStringLiteral("已复制"));
    copySeedButton_->setIcon(makeIcon(IconKind::Check, tokens_.ok, 14));
    copySeedButton_->setProperty("copyFeedback", true);
    repolish(copySeedButton_);
    copyFeedbackTimer_->start();
}

void BrowsePage::onFilterTextChanged(const QString &text) {
    if (!archiveLoaded_) {
        return;
    }
    if (text.trimmed().isEmpty()) {
        filterDebounceTimer_->stop();
        browserModel_->setSearchFilter(QString{});
        return;
    }
    filterDebounceTimer_->start();
}

void BrowsePage::onTableSelectionChanged() {
    updateSelectionCountLabel();
    updateActionStates();
}

void BrowsePage::onRowActivated(const QModelIndex &proxyIndex) {
    if (!archiveLoaded_ || !proxyIndex.isValid()) {
        return;
    }
    const QModelIndex sourceIndex = proxyModel_->mapToSource(proxyIndex);
    if (browserModel_->isParentNavAt(sourceIndex.row())) {
        onUpClicked();
        return;
    }
    if (!browserModel_->isDirectoryAt(sourceIndex.row())) {
        return;
    }
    const QString targetDir = browserModel_->archivePathAt(sourceIndex.row());
    cancelPendingSearchAndClearEdit();
    browserModel_->enterDirectory(targetDir);
}

void BrowsePage::onUpClicked() {
    if (!archiveLoaded_) {
        return;
    }
    if (browserModel_->isSearching()) {
        cancelPendingSearchAndClearEdit();
        browserModel_->setSearchFilter(QString{});
        return;
    }
    if (filterDebounceTimer_->isActive() ||
        (filterEdit_ != nullptr && !filterEdit_->text().trimmed().isEmpty())) {
        cancelPendingSearchAndClearEdit();
        return;
    }
    if (browserModel_->isGenerationFiltered()) {
        browserModel_->setGenerationFilter(std::nullopt);
        return;
    }
    browserModel_->goUp();
}

void BrowsePage::cancelPendingSearchAndClearEdit() {
    if (filterDebounceTimer_ != nullptr) {
        filterDebounceTimer_->stop();
    }
    if (filterEdit_ != nullptr && !filterEdit_->text().isEmpty()) {
        const QSignalBlocker blocker(filterEdit_);
        filterEdit_->clear();
    }
}

void BrowsePage::onNavigationChanged() {
    if (fileTableView_ != nullptr && fileTableView_->selectionModel() != nullptr) {
        fileTableView_->selectionModel()->clearSelection();
    }
    syncGenerationFilterUi();
    rebuildBreadcrumbs();
    syncTableStack();
    updateSelectionCountLabel();
    updateActionStates();
}

void BrowsePage::onToggleGenHistoryClicked(bool checked) {
    if (!archiveLoaded_ || genHistorySection_ == nullptr) {
        return;
    }
    genHistorySection_->setExpanded(checked);
}

void BrowsePage::onGenerationRowClicked(const QModelIndex &proxyIndex) {
    const bool wasCheckToggle =
        suppressNextGenRowClick_ ||
        (genProxyModel_ != nullptr && genProxyModel_->takeCheckboxToggledFlag());
    suppressNextGenRowClick_ = false;
    if (wasCheckToggle) {
        syncGenerationFilterUi();
        return;
    }
    if (!archiveLoaded_ || !proxyIndex.isValid() || genModel_ == nullptr ||
        genProxyModel_ == nullptr) {
        return;
    }
    const QModelIndex sourceIndex = genProxyModel_->mapToSource(proxyIndex);
    const auto gen = genModel_->generationAt(sourceIndex.row());
    if (!gen.has_value()) {
        return;
    }
    if (browserModel_->generationFilter() == gen->index) {
        browserModel_->setGenerationFilter(std::nullopt);
    } else {
        browserModel_->setGenerationFilter(gen->index);
    }
}

void BrowsePage::onShowAllGenerationsClicked() {
    if (!archiveLoaded_) {
        return;
    }
    browserModel_->setGenerationFilter(std::nullopt);
}

void BrowsePage::onSelectAllGenerationsClicked() {
    if (running_ || !archiveLoaded_ || genProxyModel_ == nullptr) {
        return;
    }
    genProxyModel_->checkAllGenerations();
}

void BrowsePage::onClearCheckedGenerationsClicked() {
    if (running_ || !archiveLoaded_ || genProxyModel_ == nullptr) {
        return;
    }
    genProxyModel_->clearCheckedGenerations();
}

void BrowsePage::onSplitGenerationsClicked() {
    if (running_ || !archiveLoaded_ || loadedArchivePath_.isEmpty() || genProxyModel_ == nullptr ||
        genModel_ == nullptr) {
        return;
    }
    const QList<std::uint32_t> sortedGens = genProxyModel_->checkedGenerationsSorted();
    if (sortedGens.isEmpty()) {
        return;
    }
    const auto totalGens = static_cast<std::uint32_t>(genModel_->generations().size());
    emit splitGenerationsRequested(loadedArchivePath_, sortedGens, totalGens);
}

void BrowsePage::onCheckedGenerationsChanged() { syncGenerationSplitUi(); }

bool BrowsePage::isPointOnGenCheckbox(const QModelIndex &proxyIndex,
                                      const QPoint &viewportPos) const {
    if (!proxyIndex.isValid() || proxyIndex.column() != ArchiveGenerationsModel::ColumnIndex ||
        genTableView_ == nullptr || genTableView_->style() == nullptr) {
        return false;
    }
    QStyleOptionViewItem opt;
    opt.initFrom(genTableView_);
    opt.rect = genTableView_->visualRect(proxyIndex);
    opt.font = genTableView_->font();
    if (const QVariant fontVar = proxyIndex.data(Qt::FontRole); fontVar.isValid()) {
        opt.font = qvariant_cast<QFont>(fontVar);
    }
    opt.fontMetrics = QFontMetrics(opt.font);
    opt.features |= QStyleOptionViewItem::HasCheckIndicator | QStyleOptionViewItem::HasDisplay;
    opt.checkState = static_cast<Qt::CheckState>(proxyIndex.data(Qt::CheckStateRole).toInt());
    opt.text = proxyIndex.data(Qt::DisplayRole).toString();
    if (const QVariant alignVar = proxyIndex.data(Qt::TextAlignmentRole); alignVar.isValid()) {
        opt.displayAlignment = Qt::Alignment::fromInt(alignVar.toInt());
    }
    const QRect checkRect = genTableView_->style()->subElementRect(
        QStyle::SE_ItemViewItemCheckIndicator, &opt, genTableView_);
    return checkRect.contains(viewportPos);
}

void BrowsePage::rebuildBreadcrumbs() {
    if (breadcrumbLayout_ == nullptr) {
        return;
    }
    const bool focusWasInBreadcrumbs =
        breadcrumbContainer_ != nullptr && QApplication::focusWidget() != nullptr &&
        breadcrumbContainer_->isAncestorOf(QApplication::focusWidget());

    while (QLayoutItem *item = breadcrumbLayout_->takeAt(0)) {
        if (QWidget *w = item->widget(); w != nullptr) {
            w->deleteLater();
        }
        delete item;
    }

    const bool searching = browserModel_->isSearching();
    const bool genFiltered = browserModel_->isGenerationFiltered();
    upButton_->setEnabled(archiveLoaded_ && (browserModel_->canGoUp() || searching || genFiltered));
    updateUpButtonVisual();

    if (!archiveLoaded_) {
        dirSummaryLabel_->clear();
        return;
    }

    if (genFiltered) {
        const std::uint32_t genIdx = *browserModel_->generationFilter();
        auto *genBadge = new QLabel(QStringLiteral("第 #%1 代").arg(genIdx), breadcrumbContainer_);
        genBadge->setProperty("badge", QStringLiteral("accent"));
        genBadge->setFont(uiFont());
        breadcrumbLayout_->addWidget(genBadge);

        auto *genInfoLabel = new QLabel(
            searching ? QStringLiteral("代内搜索：“%1”").arg(browserModel_->searchFilter())
                      : QStringLiteral("仅显示第 #%1 代新增文件").arg(genIdx),
            breadcrumbContainer_);
        genInfoLabel->setTextFormat(Qt::PlainText);
        genInfoLabel->setProperty("role", QStringLiteral("secondary"));
        breadcrumbLayout_->addWidget(genInfoLabel);

        auto *returnAllBtn = new QPushButton(QStringLiteral("返回全部代"), breadcrumbContainer_);
        returnAllBtn->setProperty("variant", QStringLiteral("ghost"));
        returnAllBtn->setProperty("size", QStringLiteral("sm"));
        returnAllBtn->setAccessibleName(QStringLiteral("返回全部代目录浏览"));
        connect(returnAllBtn, &QPushButton::clicked, this,
                &BrowsePage::onShowAllGenerationsClicked);
        breadcrumbLayout_->addWidget(returnAllBtn);
        breadcrumbLayout_->addStretch(1);

        if (searching) {
            const QString truncSuffix =
                browserModel_->isSearchTruncated() ? QStringLiteral("+（已截断上限）") : QString();
            dirSummaryLabel_->setText(QStringLiteral("命中 %1%2 个文件")
                                          .arg(browserModel_->fileCount())
                                          .arg(truncSuffix));
        } else {
            dirSummaryLabel_->setText(
                QStringLiteral("共 %1 个文件").arg(browserModel_->fileCount()));
        }

        if (focusWasInBreadcrumbs) {
            returnAllBtn->setFocus();
        }
        return;
    }

    if (searching) {
        auto *searchLabel =
            new QLabel(QStringLiteral("全归档搜索：“%1”").arg(browserModel_->searchFilter()),
                       breadcrumbContainer_);
        searchLabel->setTextFormat(Qt::PlainText);
        searchLabel->setProperty("role", QStringLiteral("secondary"));
        breadcrumbLayout_->addWidget(searchLabel);
        breadcrumbLayout_->addStretch(1);
        const QString truncSuffix =
            browserModel_->isSearchTruncated() ? QStringLiteral("+（已截断上限）") : QString();
        dirSummaryLabel_->setText(QStringLiteral("匹配 %1%2 项（%3 文件夹 · %4 文件）")
                                      .arg(browserModel_->rowCount())
                                      .arg(truncSuffix)
                                      .arg(browserModel_->folderCount())
                                      .arg(browserModel_->fileCount()));
        if (focusWasInBreadcrumbs && upButton_->isEnabled()) {
            upButton_->setFocus();
        }
        return;
    }

    QPushButton *lastCrumbBtn = nullptr;
    auto *rootBtn = new QPushButton(QStringLiteral("归档根目录"), breadcrumbContainer_);
    rootBtn->setProperty("variant", QStringLiteral("ghost"));
    rootBtn->setProperty("size", QStringLiteral("sm"));
    const QStringList segments = browserModel_->breadcrumbSegments();
    if (segments.isEmpty()) {
        QFont f = rootBtn->font();
        f.setWeight(QFont::DemiBold);
        rootBtn->setFont(f);
    }
    connect(rootBtn, &QPushButton::clicked, this, [this]() {
        cancelPendingSearchAndClearEdit();
        browserModel_->enterDirectory(QString{});
    });
    breadcrumbLayout_->addWidget(rootBtn);
    lastCrumbBtn = rootBtn;

    // Collapse deep middle segments so the breadcrumb bar never clips at 980px window width.
    constexpr qsizetype kMaxVisibleTailSegments = 3;
    qsizetype startIdx = 0;
    QString accum;
    if (segments.size() > kMaxVisibleTailSegments) {
        startIdx = segments.size() - kMaxVisibleTailSegments;
        for (qsizetype i = 0; i < startIdx; ++i) {
            if (!accum.isEmpty()) {
                accum.append(QLatin1Char('/'));
            }
            accum.append(segments[i]);
        }
        auto *sep = new QLabel(QStringLiteral("›"), breadcrumbContainer_);
        sep->setProperty("role", QStringLiteral("muted"));
        breadcrumbLayout_->addWidget(sep);

        auto *ellipsisBtn = new QPushButton(QStringLiteral("…"), breadcrumbContainer_);
        ellipsisBtn->setProperty("variant", QStringLiteral("ghost"));
        ellipsisBtn->setProperty("size", QStringLiteral("sm"));
        ellipsisBtn->setMinimumWidth(kMinTouchTargetWidth);
        ellipsisBtn->setToolTip(plainToolTip(QStringLiteral("跳转到 %1").arg(accum)));
        const QString collapsedTarget = accum;
        connect(ellipsisBtn, &QPushButton::clicked, this, [this, collapsedTarget]() {
            cancelPendingSearchAndClearEdit();
            browserModel_->enterDirectory(collapsedTarget);
        });
        breadcrumbLayout_->addWidget(ellipsisBtn);
    }

    for (qsizetype i = startIdx; i < segments.size(); ++i) {
        if (!accum.isEmpty()) {
            accum.append(QLatin1Char('/'));
        }
        accum.append(segments[i]);

        auto *sep = new QLabel(QStringLiteral("›"), breadcrumbContainer_);
        sep->setProperty("role", QStringLiteral("muted"));
        breadcrumbLayout_->addWidget(sep);

        auto *segBtn = new QPushButton(escapeButtonMnemonic(segments[i]), breadcrumbContainer_);
        segBtn->setProperty("variant", QStringLiteral("ghost"));
        segBtn->setProperty("size", QStringLiteral("sm"));
        if (i + 1 == segments.size()) {
            QFont f = segBtn->font();
            f.setWeight(QFont::DemiBold);
            segBtn->setFont(f);
        }
        const QString targetPath = accum;
        connect(segBtn, &QPushButton::clicked, this, [this, targetPath]() {
            cancelPendingSearchAndClearEdit();
            browserModel_->enterDirectory(targetPath);
        });
        breadcrumbLayout_->addWidget(segBtn);
        lastCrumbBtn = segBtn;
    }
    breadcrumbLayout_->addStretch(1);

    if (focusWasInBreadcrumbs && lastCrumbBtn != nullptr) {
        lastCrumbBtn->setFocus();
    }

    dirSummaryLabel_->setText(QStringLiteral("%1 个文件夹 · %2 个文件")
                                  .arg(browserModel_->folderCount())
                                  .arg(browserModel_->fileCount()));
}

void BrowsePage::resetCopySeedFeedback() {
    if (copyFeedbackTimer_ != nullptr) {
        copyFeedbackTimer_->stop();
    }
    copyFeedbackActive_ = false;
    if (copySeedButton_ != nullptr) {
        copySeedButton_->setText(QStringLiteral("复制 Seed"));
        copySeedButton_->setIcon(makeIcon(IconKind::Copy, tokens_.iconMuted, 14));
        copySeedButton_->setProperty("copyFeedback", false);
        repolish(copySeedButton_);
    }
}

void BrowsePage::setDragActive(bool active) {
    if (dragActive_ == active) {
        return;
    }
    dragActive_ = active;
    if (emptyFrame_ != nullptr) {
        emptyFrame_->setProperty("dragActive", active);
        repolish(emptyFrame_);
    }
    if (fileTableView_ != nullptr) {
        fileTableView_->setProperty("dragActive", active);
        repolish(fileTableView_);
    }
    if (emptyTitleLabel_ != nullptr) {
        emptyTitleLabel_->setText(active ? QStringLiteral("松开即可打开归档")
                                         : QStringLiteral("选择或拖放归档"));
    }
}

void BrowsePage::rebuildRecentList() {
    if (recentListLayout_ == nullptr || recentListContainer_ == nullptr) {
        return;
    }
    while (QLayoutItem *item = recentListLayout_->takeAt(0)) {
        if (QWidget *w = item->widget(); w != nullptr) {
            w->deleteLater();
        }
        delete item;
    }

    int visibleCount = 0;
    const QIcon archiveIcon = makeIcon(IconKind::Archive, tokens_.iconMuted, 14);
    const QFontMetrics fm(uiFont());
    for (const QString &path : recentArchivePaths_) {
        const bool isNetwork = isUncOrNetworkPath(path);
        if (!isNetwork && !fsPathExists(path)) {
            continue;
        }
        const QFileInfo fi(path);
        const QString fileName = fi.fileName().isEmpty() ? path : fi.fileName();
        const QString elided = fm.elidedText(fileName, Qt::ElideMiddle, 208);

        auto *btn = new QPushButton(escapeButtonMnemonic(elided), recentListContainer_);
        btn->setProperty("recentItem", true);
        btn->setIcon(archiveIcon);
        btn->setIconSize(QSize(14, 14));
        btn->setCursor(Qt::PointingHandCursor);
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        btn->setMinimumWidth(0);
        QString sizeStr;
        if (!isNetwork && fi.isFile()) {
            const qint64 rawSize = std::max<qint64>(0, fi.size());
            sizeStr = formatBytes(static_cast<std::uint64_t>(rawSize));
        }
        btn->setToolTip(plainToolTip(
            sizeStr.isEmpty() ? path : QStringLiteral("%1\n大小：%2").arg(path, sizeStr)));
        btn->setAccessibleName(QStringLiteral("打开最近归档 %1").arg(fileName));
        connect(btn, &QPushButton::clicked, this, [this, path]() {
            if (!running_) {
                openArchivePath(path, true);
            }
        });
        recentListLayout_->addWidget(btn);
        ++visibleCount;
    }

    const bool hasAny = (visibleCount > 0);
    recentListContainer_->setVisible(hasAny);
    if (recentEmptyLabel_ != nullptr) {
        recentEmptyLabel_->setVisible(!hasAny);
    }
    if (clearRecentButton_ != nullptr) {
        clearRecentButton_->setVisible(hasAny);
    }
}

void BrowsePage::syncArchiveChromeVisibility() {
    if (actionButtonsWidget_ != nullptr) {
        actionButtonsWidget_->setVisible(archiveLoaded_);
    }
    if (ratioCard_ != nullptr) {
        ratioCard_->setVisible(archiveLoaded_);
    }
    if (seedCard_ != nullptr) {
        seedCard_->setVisible(archiveLoaded_ && !foreign_);
    }
    if (foreignCard_ != nullptr) {
        foreignCard_->setVisible(archiveLoaded_ && foreign_);
    }
    if (recentCard_ != nullptr) {
        recentCard_->setVisible(!archiveLoaded_);
    }
    if (filterEdit_ != nullptr) {
        filterEdit_->setVisible(archiveLoaded_);
    }
    if (genHistoryToggleBtn_ != nullptr) {
        genHistoryToggleBtn_->setVisible(archiveLoaded_ && loadedGenerationCount_ > 1);
    }
    if (genHistorySection_ != nullptr && !archiveLoaded_) {
        genHistorySection_->setVisible(false);
    }
    if (selectionCountLabel_ != nullptr) {
        selectionCountLabel_->setVisible(archiveLoaded_);
    }
    if (navBar_ != nullptr) {
        navBar_->setVisible(archiveLoaded_);
    }
}

// A foreign archive offers only 全部解压 (spanning the button grid) and hides the SeedArc-only
// columns; a SeedArc archive gets the full grid back.
void BrowsePage::syncForeignUi() {
    const bool seedarcActions = !foreign_;
    for (QPushButton *button : {extractSelectedButton_, verifyButton_, removeSelectedButton_,
                                appendJumpButton_, consolidateJumpButton_}) {
        if (button != nullptr) {
            button->setVisible(seedarcActions);
        }
    }
    if (actionButtonsWidget_ != nullptr && extractAllButton_ != nullptr) {
        if (auto *grid = qobject_cast<QGridLayout *>(actionButtonsWidget_->layout())) {
            grid->addWidget(extractAllButton_, 0, 0, 1, foreign_ ? 2 : 1);
        }
    }
    if (fileTableView_ != nullptr) {
        for (const int column : {static_cast<int>(ArchiveBrowserModel::ColumnGeneration),
                                 static_cast<int>(ArchiveBrowserModel::ColumnFrames),
                                 static_cast<int>(ArchiveBrowserModel::ColumnAlias)}) {
            fileTableView_->setColumnHidden(column, foreign_);
        }
    }
}

void BrowsePage::syncGenerationFilterUi() {
    const std::optional<std::uint32_t> activeGen = browserModel_->generationFilter();
    const bool filtered = activeGen.has_value();

    if (genProxyModel_ != nullptr) {
        genProxyModel_->setActiveGeneration(activeGen);
    }

    if (genTableView_ != nullptr && genTableView_->selectionModel() != nullptr &&
        genModel_ != nullptr && genProxyModel_ != nullptr) {
        const QSignalBlocker blocker(genTableView_->selectionModel());
        if (!filtered) {
            genTableView_->selectionModel()->clearSelection();
        } else {
            int matchRow = -1;
            const auto &gens = genModel_->generations();
            for (std::size_t i = 0; i < gens.size(); ++i) {
                if (gens[i].index == *activeGen) {
                    matchRow = static_cast<int>(i);
                    break;
                }
            }
            if (matchRow >= 0 && matchRow < genProxyModel_->rowCount()) {
                const QModelIndex idx = genProxyModel_->index(matchRow, 0);
                genTableView_->selectionModel()->select(idx, QItemSelectionModel::ClearAndSelect |
                                                                 QItemSelectionModel::Rows);
                genTableView_->scrollTo(idx, QAbstractItemView::EnsureVisible);
            } else {
                genTableView_->selectionModel()->clearSelection();
            }
        }
    }

    if (allGenerationsBtn_ != nullptr) {
        allGenerationsBtn_->setEnabled(archiveLoaded_ && filtered);
        allGenerationsBtn_->setProperty("variant", filtered ? QString() : QStringLiteral("ghost"));
        repolish(allGenerationsBtn_);
    }

    if (genHistoryToggleBtn_ != nullptr && genModel_ != nullptr) {
        const std::size_t genCount = genModel_->generations().size();
        if (filtered) {
            genHistoryToggleBtn_->setText(QStringLiteral("第 #%1 代").arg(*activeGen));
            genHistoryToggleBtn_->setIcon(makeIcon(IconKind::History, tokens_.accentFg, 14));
            genHistoryToggleBtn_->setToolTip(
                QStringLiteral("当前仅显示第 #%1 代新增文件，点击展开或收起代历史")
                    .arg(*activeGen));
        } else {
            genHistoryToggleBtn_->setText(QStringLiteral("代历史 (%1)").arg(genCount));
            genHistoryToggleBtn_->setIcon(makeIcon(IconKind::History, tokens_.iconMuted, 14));
            genHistoryToggleBtn_->setToolTip(QStringLiteral("展开或收起归档的代历史面板"));
        }
    }
}

void BrowsePage::syncGenerationSplitUi() {
    const int totalGens = genModel_ != nullptr ? genModel_->rowCount() : 0;
    const int checkedCount = genProxyModel_ != nullptr ? genProxyModel_->checkedCount() : 0;
    const bool hasGenerations = archiveLoaded_ && totalGens >= 1;

    if (selectAllGensBtn_ != nullptr) {
        selectAllGensBtn_->setVisible(hasGenerations);
        selectAllGensBtn_->setEnabled(!running_ && hasGenerations && checkedCount < totalGens);
    }
    if (clearCheckedGensBtn_ != nullptr) {
        clearCheckedGensBtn_->setVisible(hasGenerations);
        clearCheckedGensBtn_->setEnabled(!running_ && hasGenerations && checkedCount > 0);
    }
    if (splitCheckedGensBtn_ != nullptr) {
        splitCheckedGensBtn_->setVisible(hasGenerations);
        const bool canSplit =
            !running_ && archiveLoaded_ && !loadedArchivePath_.isEmpty() && checkedCount > 0;
        splitCheckedGensBtn_->setEnabled(canSplit);
        if (checkedCount > 0) {
            splitCheckedGensBtn_->setText(QStringLiteral("拆包另存为新包 (%1)…").arg(checkedCount));
            splitCheckedGensBtn_->setIcon(
                makeIcon(IconKind::Split, canSplit ? tokens_.accentFg : tokens_.iconMuted, 14));
        } else {
            splitCheckedGensBtn_->setText(QStringLiteral("拆包另存为新包…"));
            splitCheckedGensBtn_->setIcon(makeIcon(IconKind::Split, tokens_.iconMuted, 14));
        }
    }
}

void BrowsePage::updateGenerationTableHeight() {
    if (genTableView_ == nullptr || genModel_ == nullptr) {
        return;
    }
    const int headerH = std::max(30, genTableView_->horizontalHeader()->sizeHint().height());
    const int rowCount = std::max(1, genModel_->rowCount());
    const int frameH = genTableView_->frameWidth() * 2 + 4;
    const int desired = headerH + rowCount * kGenRowHeight + frameH;
    genTableView_->setFixedHeight(std::clamp(desired, kGenTableMinHeight, kGenTableMaxHeight));
}

void BrowsePage::updateUpButtonVisual() {
    if (upButton_ == nullptr) {
        return;
    }
    const bool searching = browserModel_->isSearching();
    const bool genFiltered = browserModel_->isGenerationFiltered();
    if (searching) {
        upButton_->setText(QStringLiteral("退出搜索"));
        upButton_->setIcon(makeIcon(IconKind::ArrowLeft, tokens_.iconMuted, 14));
        upButton_->setToolTip(genFiltered ? QStringLiteral("退出代内搜索 (Backspace)")
                                          : QStringLiteral("退出全归档搜索 (Backspace)"));
    } else if (genFiltered) {
        upButton_->setText(QStringLiteral("全部代"));
        upButton_->setIcon(makeIcon(IconKind::ArrowLeft, tokens_.iconMuted, 14));
        upButton_->setToolTip(QStringLiteral("返回全部代目录浏览 (Backspace)"));
    } else {
        upButton_->setText(QStringLiteral("上一级"));
        upButton_->setIcon(makeIcon(IconKind::ArrowUp, tokens_.iconMuted, 14));
        upButton_->setToolTip(QStringLiteral("返回上一级 (Backspace)"));
    }
}

void BrowsePage::updateEmptyDirVisuals() {
    if (emptyDirIconLabel_ == nullptr || emptyDirTitleLabel_ == nullptr ||
        emptyDirSubLabel_ == nullptr || emptyDirUpButton_ == nullptr) {
        return;
    }
    const qreal dpr = devicePixelRatioF();
    const bool genFiltered = browserModel_->isGenerationFiltered();
    if (browserModel_->isSearching()) {
        const QString query =
            filterEdit_ != nullptr ? filterEdit_->text().trimmed() : browserModel_->searchFilter();
        emptyDirIconLabel_->setPixmap(
            makeIcon(IconKind::Info, tokens_.iconMuted, 28).pixmap(QSize(28, 28), dpr));
        emptyDirTitleLabel_->setText(genFiltered ? QStringLiteral("当前代内未找到匹配文件")
                                                 : QStringLiteral("未找到匹配的条目"));
        setProseText(emptyDirSubLabel_,
                     genFiltered
                         ? QStringLiteral("第 #%1 代中搜索条件 “%2” 未命中任何文件。\n"
                                          "请尝试更换关键词，或清空搜索以查看该代全部文件。")
                               .arg(*browserModel_->generationFilter())
                               .arg(query)
                         : QStringLiteral("搜索条件 “%1” 未命中任何文件或文件夹。\n"
                                          "请尝试更换关键词，或清空搜索以返回目录浏览。")
                               .arg(query));
        emptyDirUpButton_->setText(QStringLiteral("清空搜索"));
        emptyDirUpButton_->setIcon(makeIcon(IconKind::Close, tokens_.iconMuted, 14));
        emptyDirUpButton_->setVisible(true);
    } else if (genFiltered) {
        const std::uint32_t genIdx = *browserModel_->generationFilter();
        emptyDirIconLabel_->setPixmap(
            makeIcon(IconKind::History, tokens_.iconMuted, 28).pixmap(QSize(28, 28), dpr));
        emptyDirTitleLabel_->setText(QStringLiteral("第 #%1 代无新增文件").arg(genIdx));
        setProseText(emptyDirSubLabel_,
                     QStringLiteral("该代未包含可列出的文件条目，可返回查看全部代内容。"));
        emptyDirUpButton_->setText(QStringLiteral("返回全部代"));
        emptyDirUpButton_->setIcon(makeIcon(IconKind::ArrowLeft, tokens_.iconMuted, 14));
        emptyDirUpButton_->setVisible(true);
    } else {
        emptyDirIconLabel_->setPixmap(
            makeIcon(IconKind::Folder, tokens_.iconMuted, 28).pixmap(QSize(28, 28), dpr));
        emptyDirTitleLabel_->setText(QStringLiteral("此文件夹为空"));
        setProseText(emptyDirSubLabel_,
                     browserModel_->canGoUp()
                         ? QStringLiteral("当前归档文件夹内没有包含文件或子目录。")
                         : QStringLiteral("当前归档内没有包含任何文件或子目录。"));
        emptyDirUpButton_->setText(QStringLiteral("返回上一级"));
        emptyDirUpButton_->setIcon(makeIcon(IconKind::ArrowUp, tokens_.iconMuted, 14));
        emptyDirUpButton_->setVisible(browserModel_->canGoUp());
    }
}

void BrowsePage::updateLoadingVisuals(const QString &archivePath) {
    if (loadingSubLabel_ == nullptr) {
        return;
    }
    const QString fileName = QFileInfo(archivePath).fileName();
    if (fileName.isEmpty()) {
        setProseText(loadingSubLabel_, QStringLiteral("正在解析归档头、规范 Seed 与目录索引…"));
    } else {
        setProseText(loadingSubLabel_,
                     QStringLiteral("正在解析 %1 的目录索引与摘要信息…").arg(fileName));
    }
}

void BrowsePage::syncTableStack() {
    if (loadingProgressBar_ != nullptr) {
        if (loading_) {
            loadingProgressBar_->setRange(0, 0);
        } else {
            loadingProgressBar_->setRange(0, 1);
            loadingProgressBar_->setValue(0);
        }
    }
    if (loading_) {
        tableStack_->setCurrentIndex(kStackLoading);
        return;
    }
    if (!archiveLoaded_) {
        tableStack_->setCurrentIndex(kStackEmptyUnloaded);
        return;
    }
    if (browserModel_->folderCount() == 0 && browserModel_->fileCount() == 0) {
        updateEmptyDirVisuals();
        tableStack_->setCurrentIndex(kStackEmptyOrNoMatch);
    } else {
        tableStack_->setCurrentIndex(kStackFileTable);
    }
}

void BrowsePage::updateActionStates() {
    const bool hasPath = !archivePathEdit_->text().trimmed().isEmpty();
    const int selectedCount = selectedRowCount();

    refreshButton_->setEnabled(!running_ && hasPath);
    verifyButton_->setEnabled(!running_ && archiveLoaded_ && !foreign_ && hasPath);
    extractAllButton_->setEnabled(!running_ && archiveLoaded_ && hasPath);
    extractSelectedButton_->setEnabled(!running_ && archiveLoaded_ && selectedCount > 0);
    if (removeSelectedButton_ != nullptr) {
        removeSelectedButton_->setEnabled(!running_ && archiveLoaded_ && selectedCount > 0);
    }
    copySeedButton_->setEnabled(archiveLoaded_ && !loadedSeedHex_.isEmpty());
    const bool canJumpArchive = !running_ && archiveLoaded_ && !loadedArchivePath_.isEmpty();
    if (appendJumpButton_ != nullptr) {
        appendJumpButton_->setEnabled(canJumpArchive);
    }
    if (consolidateJumpButton_ != nullptr) {
        consolidateJumpButton_->setEnabled(canJumpArchive);
    }

    if (selectedCount > 0) {
        extractSelectedButton_->setText(QStringLiteral("解压所选 (%1)").arg(selectedCount));
        if (removeSelectedButton_ != nullptr) {
            removeSelectedButton_->setText(QStringLiteral("删除所选 (%1)…").arg(selectedCount));
        }
    } else {
        extractSelectedButton_->setText(QStringLiteral("解压所选"));
        if (removeSelectedButton_ != nullptr) {
            removeSelectedButton_->setText(QStringLiteral("删除所选…"));
        }
    }
    syncGenerationSplitUi();
}

void BrowsePage::updateSelectionCountLabel() {
    if (!archiveLoaded_) {
        selectionCountLabel_->setText(QStringLiteral("未加载归档"));
        return;
    }
    const int visibleEntries = browserModel_->folderCount() + browserModel_->fileCount();
    const int selectedCount = selectedRowCount();

    if (browserModel_->isSearching()) {
        selectionCountLabel_->setText(
            QStringLiteral("已选 %1 项 / 命中 %2 项").arg(selectedCount).arg(visibleEntries));
    } else if (browserModel_->isGenerationFiltered()) {
        selectionCountLabel_->setText(
            QStringLiteral("已选 %1 项 / 本代 %2 项").arg(selectedCount).arg(visibleEntries));
    } else {
        selectionCountLabel_->setText(
            QStringLiteral("已选 %1 项 / 当前 %2 项").arg(selectedCount).arg(visibleEntries));
    }
}

int BrowsePage::selectedRowCount() const {
    if (!archiveLoaded_ || fileTableView_ == nullptr ||
        fileTableView_->selectionModel() == nullptr) {
        return 0;
    }
    const QModelIndexList selectedRows =
        fileTableView_->selectionModel()->selectedRows(ArchiveBrowserModel::ColumnName);
    int count = static_cast<int>(selectedRows.size());
    if (count > 0 && browserModel_->canGoUp() && proxyModel_->rowCount() > 0) {
        const QModelIndex firstProxy = proxyModel_->index(0, ArchiveBrowserModel::ColumnName);
        const QModelIndex firstSource = proxyModel_->mapToSource(firstProxy);
        if (browserModel_->isParentNavAt(firstSource.row()) &&
            fileTableView_->selectionModel()->isRowSelected(0, QModelIndex{})) {
            --count;
        }
    }
    return count;
}

QStringList BrowsePage::selectedArchivePaths() const {
    QStringList paths;
    if (!archiveLoaded_ || fileTableView_ == nullptr ||
        fileTableView_->selectionModel() == nullptr) {
        return paths;
    }
    const QModelIndexList selectedRows =
        fileTableView_->selectionModel()->selectedRows(ArchiveBrowserModel::ColumnName);
    paths.reserve(selectedRows.size());
    for (const QModelIndex &proxyIndex : selectedRows) {
        const QModelIndex sourceIndex = proxyModel_->mapToSource(proxyIndex);
        if (browserModel_->isParentNavAt(sourceIndex.row())) {
            continue;
        }
        const QString archivePath = browserModel_->archivePathAt(sourceIndex.row());
        if (!archivePath.isEmpty()) {
            paths.push_back(archivePath);
        }
    }
    return paths;
}

} // namespace seedarc::gui
