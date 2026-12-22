// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive_view.hpp"

#include "archive_browser_model.hpp"
#include "motion.hpp"
#include "path_utils.hpp"
#include "preview_pane.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"
#include "window_frame.hpp"

#include <QAbstractItemView>
#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QEvent>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLayoutItem>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <functional>
#include <utility>

namespace seedarc::gui {

namespace {

using seedarc::experimental::ForeignNameEncoding;

constexpr int kRowHeight = 38;
constexpr int kCellPadding = 12;
constexpr int kFileIcon = 18;
constexpr int kFolderFadeMs = 120;
constexpr int kSearchDelayMs = 150;
constexpr int kSearchWidth = 220;
constexpr int kCrumbWidth = 200;
constexpr int kPreviewFrom = 820; // the pane hides in a narrower window
constexpr std::size_t kShownCrumbs =
    4; // more than this many folders: the middle ones go into a menu

constexpr std::array<std::pair<const char *, ForeignNameEncoding>, 7> kEncodings{{
    {"自动", ForeignNameEncoding::automatic},
    {"简体中文（GBK）", ForeignNameEncoding::gbk},
    {"繁体中文（Big5）", ForeignNameEncoding::big5},
    {"日文（Shift-JIS）", ForeignNameEncoding::shift_jis},
    {"韩文（EUC-KR）", ForeignNameEncoding::euc_kr},
    {"西欧（CP437）", ForeignNameEncoding::cp437},
    {"UTF-8", ForeignNameEncoding::utf8},
}};

// The file table's rows without "..": the path above the list goes up.
class EntryProxy final : public ArchiveSortProxyModel {
  public:
    using ArchiveSortProxyModel::ArchiveSortProxyModel;

    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override {
        if (role == Qt::ToolTipRole) {
            // The full name for a cut-off one; the model's own text speaks of frames.
            const auto *model = static_cast<const ArchiveBrowserModel *>(sourceModel());
            return plainToolTip(model->archivePathAt(mapToSource(index).row()));
        }
        return ArchiveSortProxyModel::data(index, role);
    }

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex &index) const override {
        const Qt::ItemFlags own = ArchiveSortProxyModel::flags(index);
        return index.isValid() ? own | Qt::ItemIsDragEnabled : own;
    }

  protected:
    [[nodiscard]] bool filterAcceptsRow(int row, const QModelIndex &) const override {
        return !static_cast<const ArchiveBrowserModel *>(sourceModel())->isParentNavAt(row);
    }
};

// Qt's own drag gives file paths at once; this one is left to the window (drag_out.hpp).
class FileTable final : public QTableView {
  public:
    FileTable(std::function<void()> dragged, QWidget *parent)
        : QTableView(parent), dragged_(std::move(dragged)) {
        setDragEnabled(true);
        setDragDropMode(QAbstractItemView::DragOnly);
    }

  protected:
    void startDrag(Qt::DropActions) override {
        ending_ = true;
        dragged_();
    }
    void mousePressEvent(QMouseEvent *event) override {
        ending_ = false;
        QTableView::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (!std::exchange(ending_, false)) { // else a click: only one row would stay selected
            QTableView::mouseReleaseEvent(event);
        }
    }

  private:
    std::function<void()> dragged_;
    bool ending_ = false; // the next release belongs to a drag
};

// The native sort arrow is black on every background; this one is a chevron beside the text.
class EntryHeader final : public QHeaderView {
  public:
    explicit EntryHeader(QWidget *parent) : QHeaderView(Qt::Horizontal, parent) {
        setSectionsClickable(true);
    }

  protected:
    void paintSection(QPainter *painter, const QRect &rect, int section) const override {
        painter->save();
        QHeaderView::paintSection(painter, rect, section);
        painter->restore();
        if (!isSortIndicatorShown() || sortIndicatorSection() != section) {
            return;
        }
        constexpr int side = 12;
        const auto header = [this, section](int role) {
            return model()->headerData(section, Qt::Horizontal, role);
        };
        const int width = fontMetrics().horizontalAdvance(header(Qt::DisplayRole).toString());
        const bool right = (header(Qt::TextAlignmentRole).toInt() & Qt::AlignRight) != 0;
        const int x = right ? rect.right() - kCellPadding - width - side - 4
                            : rect.left() + kCellPadding + width + 4;
        const qreal tip = sortIndicatorOrder() == Qt::AscendingOrder ? -2.0 : 2.0;
        const QPointF middle(x + side / 2.0, rect.center().y() + 1.0);
        const std::array points{middle + QPointF(-4, -tip), middle + QPointF(0, tip),
                                middle + QPointF(4, -tip)};
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(
            QPen(activeThemeTokens().textMuted, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPolyline(points.data(), static_cast<int>(points.size()));
        painter->restore();
    }
};

// One rounded shape for a whole row, an icon for the kind of file, no cell borders.
class RowDelegate final : public QStyledItemDelegate {
  public:
    explicit RowDelegate(QTableView *view) : QStyledItemDelegate(view), view_(view) {
        view->setMouseTracking(true);
        view->viewport()->installEventFilter(this);
        view->installEventFilter(this); // for its keys
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override {
        const ThemeTokens &tokens = activeThemeTokens();
        const bool selected = (option.state & QStyle::State_Selected) != 0;
        const bool current =
            keyboard_ && view_->hasFocus() && view_->currentIndex().row() == index.row();
        painter->save();
        painter->setClipRect(option.rect);
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF row(0.5, option.rect.top() + 1.5, view_->viewport()->width() - 1.0,
                         option.rect.height() - 3.0);
        if (selected || index.row() == hovered_) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(selected ? tokens.bgSelected : tokens.bgHover);
            painter->drawRoundedRect(row, 8, 8);
        }
        if (current) {
            painter->setPen(QPen(tokens.accentFg, 1));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(row, 8, 8);
        }

        QRect cell = option.rect.adjusted(kCellPadding, 0, -kCellPadding, 0);
        const bool name = index.column() == ArchiveBrowserModel::ColumnName;
        const QString text = index.data(Qt::DisplayRole).toString();
        if (name) {
            const bool folder = index.data(ArchiveBrowserModel::RoleIsDirectory).toBool();
            const QRect box(cell.left(), cell.center().y() - kFileIcon / 2, kFileIcon, kFileIcon);
            makeIcon(folder ? IconKind::Folder : fileIcon(text),
                     folder ? folderIconColor(tokens) : tokens.iconMuted, kFileIcon)
                .paint(painter, box);
            cell.setLeft(box.right() + kCellPadding);
        }
        painter->setFont(option.font);
        painter->setPen(name ? tokens.text : tokens.textMuted);
        const auto align = static_cast<Qt::Alignment>(index.data(Qt::TextAlignmentRole).toInt()) |
                           Qt::AlignVCenter;
        painter->drawText(cell, static_cast<int>(align) | Qt::TextSingleLine | Qt::TextDontClip,
                          option.fontMetrics.elidedText(text, Qt::ElideMiddle, cell.width()));
        painter->restore();
    }

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const override {
        const QString text = index.data(Qt::DisplayRole).toString();
        return {option.fontMetrics.horizontalAdvance(text) + 2 * kCellPadding + 2, kRowHeight};
    }

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == view_) {
            // The outline of the current row is for those who move by keys.
            if (event->type() == QEvent::KeyPress ||
                (event->type() == QEvent::FocusIn &&
                 static_cast<QFocusEvent *>(event)->reason() == Qt::TabFocusReason)) {
                keyboard_ = true;
                view_->viewport()->update();
            }
            return false;
        }
        if (event->type() == QEvent::MouseButtonPress) {
            keyboard_ = false;
        }
        int row = hovered_;
        if (event->type() == QEvent::MouseMove) {
            row = view_->rowAt(static_cast<QMouseEvent *>(event)->position().toPoint().y());
        } else if (event->type() == QEvent::Leave || event->type() == QEvent::Wheel) {
            row = -1;
        }
        if (row != hovered_) {
            hovered_ = row;
            view_->viewport()->update();
        }
        return QStyledItemDelegate::eventFilter(watched, event);
    }

  private:
    QTableView *view_;
    int hovered_ = -1;
    bool keyboard_ = false;
};

QPushButton *makeIconButton(const QString &name, QWidget *parent) {
    auto *button = new QPushButton(parent);
    button->setProperty("iconOnly", true);
    button->setIconSize(QSize(18, 18));
    button->setToolTip(name);
    button->setAccessibleName(name);
    return button;
}

} // namespace

ArchiveView::ArchiveView(QWidget *parent)
    : QWidget(parent), model_(new ArchiveBrowserModel(this)), proxy_(new EntryProxy(this)),
      searchTimer_(new QTimer(this)) {
    setObjectName(QStringLiteral("ArchiveView"));
    setAttribute(Qt::WA_StyledBackground, true);
    proxy_->setSourceModel(model_);
    searchTimer_->setSingleShot(true);
    searchTimer_->setInterval(kSearchDelayMs);

    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);
    page->addWidget(createTitle());
    page->addWidget(createTools());
    auto *path = new QWidget(this);
    pathRow_ = new QHBoxLayout(path);
    pathRow_->setContentsMargins(metrics::kSpace3, 0, metrics::kSpace4, metrics::kSpace1);
    pathRow_->setSpacing(0);
    page->addWidget(path);
    page->addWidget(createEncodingRow());
    auto *content = new QHBoxLayout();
    content->setSpacing(0);
    content->addWidget(createList(), 1);
    preview_ = new PreviewPane(this);
    content->addWidget(preview_);
    page->addLayout(content, 1);
    connect(preview_, &PreviewPane::openRequested, this, &ArchiveView::openRequested);

    auto *status = new QFrame(this);
    status->setObjectName(QStringLiteral("StatusLine"));
    auto *statusRow = new QHBoxLayout(status);
    statusRow->setContentsMargins(metrics::kSpace4 + metrics::kSpace1, metrics::kSpace2,
                                  metrics::kSpace4, metrics::kSpace2);
    statusLabel_ = new QLabel(status);
    statusLabel_->setProperty("role", QStringLiteral("muted"));
    statusRow->addWidget(statusLabel_, 1);
    page->addWidget(status);

    createShortcuts();
    connect(model_, &ArchiveBrowserModel::navigationChanged, this, &ArchiveView::onNavigated);
    connect(searchTimer_, &QTimer::timeout, this,
            [this]() { model_->setSearchFilter(searchEdit_->text()); });
    applyColors();
    onNavigated();
}

QWidget *ArchiveView::createTitle() {
    auto *title = new QWidget(this);
    title->setFixedHeight(FramelessWindow::kTitleHeight);
    auto *row = new QHBoxLayout(title);
    row->setContentsMargins(metrics::kSpace2, 0, metrics::kCaptionControlsWidth + metrics::kSpace1,
                            0);
    row->setSpacing(metrics::kSpace2);
    backButton_ = makeIconButton(QStringLiteral("返回首页"), title);
    nameLabel_ = new QLabel(title);
    nameLabel_->setTextFormat(Qt::PlainText);
    nameLabel_->setProperty("role", QStringLiteral("archiveName"));
    nameLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    searchEdit_ = new QLineEdit(title);
    searchEdit_->setObjectName(QStringLiteral("SearchEdit"));
    searchEdit_->setPlaceholderText(QStringLiteral("在压缩包里查找"));
    searchEdit_->setAccessibleName(QStringLiteral("在压缩包里查找"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setFixedWidth(kSearchWidth);
    searchIcon_ = searchEdit_->addAction(QIcon(), QLineEdit::LeadingPosition);
    row->addWidget(backButton_);
    row->addWidget(nameLabel_, 1);
    row->addWidget(searchEdit_);
    connect(backButton_, &QPushButton::clicked, this, &ArchiveView::goBack);
    connect(searchEdit_, &QLineEdit::textChanged, searchTimer_, qOverload<>(&QTimer::start));
    return title;
}

QWidget *ArchiveView::createTools() {
    auto *tools = new QWidget(this);
    auto *row = new QHBoxLayout(tools);
    row->setContentsMargins(metrics::kSpace4, metrics::kSpace1, metrics::kSpace4, metrics::kSpace3);
    row->setSpacing(metrics::kSpace2);
    extractButton_ = new QPushButton(tools);
    extractButton_->setProperty("variant", QStringLiteral("primary"));
    extractToButton_ = new QPushButton(QStringLiteral("解压到…"), tools);
    moreButton_ = makeIconButton(QStringLiteral("更多"), tools);
    addButton_ = new QPushButton(QStringLiteral("添加"), tools);
    addButton_->setToolTip(QStringLiteral("把文件加进这个压缩包，也可以直接拖进来"));
    auto *addMenu = new QMenu(addButton_);
    addMenu->addAction(QStringLiteral("添加文件…"), this, &ArchiveView::addFilesRequested);
    addMenu->addAction(QStringLiteral("添加文件夹…"), this, &ArchiveView::addFolderRequested);
    addButton_->setMenu(addMenu);
    addButton_->setProperty("noArrow", true);
    removeButton_ = new QPushButton(QStringLiteral("删除"), tools);
    removeButton_->setToolTip(QStringLiteral("从压缩包里删除选中的项（Delete）"));
    connect(removeButton_, &QPushButton::clicked, this,
            [this]() { emit removeRequested(selectedPaths()); });
    moreMenu_ = new QMenu(moreButton_);
    undoAction_ =
        moreMenu_->addAction(QStringLiteral("撤销上次修改"), this, &ArchiveView::undoRequested);
    verifyAction_ =
        moreMenu_->addAction(QStringLiteral("测试压缩包"), this, &ArchiveView::verifyRequested);
    infoAction_ =
        moreMenu_->addAction(QStringLiteral("压缩包信息"), this, &ArchiveView::infoRequested);
    moreMenu_->addSeparator();
    consolidateAction_ = moreMenu_->addAction(QStringLiteral("整理：重新压缩成一代…"), this,
                                              &ArchiveView::consolidateRequested);
    spliceAction_ = moreMenu_->addAction(QStringLiteral("拼包：合并几个 .sarc…"), this,
                                         &ArchiveView::spliceRequested);
    splitAction_ = moreMenu_->addAction(QStringLiteral("拆包：把几代另存为新包…"), this,
                                        &ArchiveView::splitRequested);
    moreMenu_->addSeparator();
    settingsAction_ =
        moreMenu_->addAction(QStringLiteral("设置…"), this, &ArchiveView::settingsRequested);
    moreButton_->setMenu(moreMenu_);
    row->addWidget(extractButton_);
    row->addWidget(extractToButton_);
    row->addWidget(addButton_);
    row->addWidget(removeButton_);
    row->addStretch(1);
    previewButton_ = makeIconButton(QStringLiteral("预览栏"), tools);
    previewButton_->setCheckable(true);
    row->addWidget(previewButton_);
    row->addWidget(moreButton_);
    connect(previewButton_, &QPushButton::clicked, this, [this](bool shown) {
        crossfade(this, rect(), [&]() { setPreviewShown(shown); });
        emit previewToggled(shown);
    });
    connect(extractButton_, &QPushButton::clicked, this,
            [this]() { emit extractRequested(selectedPaths()); });
    connect(extractToButton_, &QPushButton::clicked, this,
            [this]() { emit extractToRequested(selectedPaths()); });
    return tools;
}

QWidget *ArchiveView::createEncodingRow() {
    encodingRow_ = new QFrame(this);
    auto *row = new QHBoxLayout(encodingRow_);
    row->setContentsMargins(metrics::kSpace4 + metrics::kSpace1, 0, metrics::kSpace4,
                            metrics::kSpace2);
    row->setSpacing(metrics::kSpace2);
    auto *text = new QLabel(QStringLiteral("文件名显示不对？换一种文字编码："), encodingRow_);
    text->setProperty("role", QStringLiteral("muted"));
    encodingCombo_ = makeComboBox(encodingRow_);
    encodingCombo_->setAccessibleName(QStringLiteral("文件名编码"));
    for (const auto &[name, encoding] : kEncodings) {
        encodingCombo_->addItem(QString::fromUtf8(name), static_cast<int>(encoding));
    }
    encodingCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    row->addWidget(text);
    row->addWidget(encodingCombo_);
    row->addStretch(1);
    connect(encodingCombo_, &QComboBox::activated, this, [this]() {
        emit nameEncodingChosen(
            static_cast<ForeignNameEncoding>(encodingCombo_->currentData().toInt()));
    });
    encodingRow_->setVisible(false);
    return encodingRow_;
}

QWidget *ArchiveView::createList() {
    body_ = new QStackedWidget(this);
    auto *holder = new QWidget(body_);
    auto *holderRow = new QHBoxLayout(holder);
    holderRow->setContentsMargins(metrics::kSpace2, 0, metrics::kSpace2, 0);
    table_ = new FileTable([this]() { emit dragRequested(); }, holder);
    table_->setObjectName(QStringLiteral("FileList"));
    table_->setAccessibleName(QStringLiteral("压缩包里的文件"));
    table_->setHorizontalHeader(new EntryHeader(table_));
    table_->setModel(proxy_);
    table_->setItemDelegate(new RowDelegate(table_));
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->setTabKeyNavigation(false);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    table_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->verticalHeader()->setVisible(false);
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table_->verticalHeader()->setDefaultSectionSize(kRowHeight);
    for (const int column : {ArchiveBrowserModel::ColumnGeneration,
                             ArchiveBrowserModel::ColumnFrames, ArchiveBrowserModel::ColumnAlias}) {
        table_->setColumnHidden(column, true);
    }
    QHeaderView *header = table_->horizontalHeader();
    header->setHighlightSections(false);
    header->setSectionResizeMode(QHeaderView::Fixed);
    header->setSectionResizeMode(ArchiveBrowserModel::ColumnName, QHeaderView::Stretch);
    // From the font, for the longest text each column can hold.
    const QFontMetrics metrics(uiFont());
    table_->setColumnWidth(ArchiveBrowserModel::ColumnSize,
                           metrics.horizontalAdvance(QStringLiteral("8888.88 MiB")) +
                               3 * kCellPadding);
    table_->setColumnWidth(ArchiveBrowserModel::ColumnModified,
                           metrics.horizontalAdvance(QStringLiteral("8888-88-88 88:88:88")) +
                               3 * kCellPadding);
    table_->setSortingEnabled(true);
    table_->sortByColumn(ArchiveBrowserModel::ColumnName, Qt::AscendingOrder);
    holderRow->addWidget(table_);
    body_->addWidget(holder);

    emptyLabel_ = new QLabel(body_);
    emptyLabel_->setTextFormat(Qt::PlainText);
    emptyLabel_->setProperty("role", QStringLiteral("muted"));
    emptyLabel_->setAlignment(Qt::AlignCenter);
    emptyLabel_->setWordWrap(true);
    body_->addWidget(emptyLabel_);

    connect(table_, &QTableView::activated, this,
            [this](const QModelIndex &index) { onActivated(index.row()); });
    connect(table_, &QWidget::customContextMenuRequested, this, &ArchiveView::showContextMenu);
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        updateActions();
        updateStatus();
        updatePreview();
    });
    table_->viewport()->installEventFilter(this);
    return body_;
}

void ArchiveView::createShortcuts() {
    const auto add = [this](const QKeySequence &keys, auto &&action) {
        auto *shortcut = new QShortcut(keys, this);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, action);
    };
    add(QKeySequence::Find, [this]() {
        searchEdit_->setFocus();
        searchEdit_->selectAll();
    });
    add(Qt::Key_Escape, [this]() {
        if (!searchEdit_->text().isEmpty()) {
            searchEdit_->clear();
            table_->setFocus();
        } else {
            table_->clearSelection();
        }
    });
    add(Qt::ALT | Qt::Key_Up, [this]() { goUp(); });
    add(Qt::CTRL | Qt::Key_E, [this]() {
        if (extractButton_->isEnabled()) {
            extractButton_->click();
        }
    });
    auto *back = new QShortcut(Qt::Key_Backspace, table_);
    back->setContext(Qt::WidgetShortcut); // in the search field it deletes a letter
    connect(back, &QShortcut::activated, this, &ArchiveView::goUp);
    auto *remove = new QShortcut(Qt::Key_Delete, table_);
    remove->setContext(Qt::WidgetShortcut); // likewise
    connect(remove, &QShortcut::activated, removeButton_, &QPushButton::click);
}

bool ArchiveView::eventFilter(QObject *watched, QEvent *event) {
    if (watched == table_->viewport() && event->type() == QEvent::MouseButtonPress &&
        static_cast<QMouseEvent *>(event)->button() == Qt::BackButton) {
        goUp();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void ArchiveView::present(const QString &archivePath,
                          seedarc::experimental::ArchiveListing listing) {
    name_ = QFileInfo(archivePath).fileName();
    nameLabel_->setText(name_);
    nameLabel_->setToolTip(plainToolTip(
        outer_.isEmpty()
            ? archivePath
            : (QStringList{outermostPath_} + outer_.sliced(1) + QStringList{name_}).join(u" › ")));
    {
        const QSignalBlocker blocker(searchEdit_);
        searchEdit_->clear();
    }
    searchTimer_->stop();
    model_->setSearchFilter(QString());
    model_->setListing(std::move(listing));
    onNavigated();
    table_->setFocus();
}

void ArchiveView::showArchive(const QString &archivePath,
                              seedarc::experimental::ArchiveListing listing) {
    foreign_ = false;
    encodingRow_->setVisible(false);
    present(archivePath, std::move(listing));
}

void ArchiveView::showForeign(const QString &archivePath, const ForeignView &view,
                              const std::optional<ForeignNameEncoding> &guessed,
                              ForeignNameEncoding chosen) {
    foreign_ = true;
    encodingRow_->setVisible(guessed.has_value() || chosen != ForeignNameEncoding::automatic);
    QString automatic = QString::fromUtf8(kEncodings[0].first);
    if (chosen == ForeignNameEncoding::automatic && guessed) {
        automatic += QStringLiteral("：") +
                     encodingCombo_->itemText(encodingCombo_->findData(static_cast<int>(*guessed)));
    }
    encodingCombo_->setItemText(0, automatic);
    encodingCombo_->setCurrentIndex(
        std::max(0, encodingCombo_->findData(static_cast<int>(chosen))));
    present(archivePath, view.listing);
}

void ArchiveView::clear() {
    foreign_ = false;
    encodingRow_->setVisible(false);
    present(QString(), {});
}

void ArchiveView::setOuter(const QStringList &names, const QString &outermostPath) {
    outer_ = names;
    outermostPath_ = outermostPath;
    const QString back =
        names.isEmpty() ? QStringLiteral("返回首页") : QStringLiteral("返回外层压缩包");
    backButton_->setToolTip(back);
    backButton_->setAccessibleName(back);
}

seedarc::experimental::ArchiveListing ArchiveView::listing() const { return model_->listing(); }

bool ArchiveView::isFixed() const { return foreign_ || !outer_.isEmpty(); }

void ArchiveView::setRunning(bool running) {
    running_ = running;
    updateActions();
}

void ArchiveView::setUtcTimes(bool utc) { model_->setUtcTimes(utc); }

void ArchiveView::applyColors() {
    const ThemeTokens &tokens = activeThemeTokens();
    backButton_->setIcon(makeIcon(IconKind::ArrowLeft, tokens.textSecondary, 18));
    moreButton_->setIcon(makeIcon(IconKind::More, tokens.textSecondary, 18));
    configureLineEditClearIcon(searchEdit_, tokens); // of every action, so the next line is last
    searchIcon_->setIcon(makeIcon(IconKind::Search, tokens.iconMuted, 16));
    extractButton_->setIcon(makeIcon(IconKind::Pack, tokens.accentText, 16));
    extractToButton_->setIcon(makeIcon(IconKind::ExtractTo, tokens.textSecondary, 16));
    addButton_->setIcon(makeIcon(IconKind::Plus, tokens.textSecondary, 16));
    removeButton_->setIcon(makeIcon(IconKind::Remove, tokens.textSecondary, 16));
    undoAction_->setIcon(makeIcon(IconKind::History, tokens.textSecondary, 16));
    verifyAction_->setIcon(makeIcon(IconKind::Check, tokens.textSecondary, 16));
    settingsAction_->setIcon(makeIcon(IconKind::Settings, tokens.textSecondary, 16));
    infoAction_->setIcon(makeIcon(IconKind::Info, tokens.textSecondary, 16));
    consolidateAction_->setIcon(makeIcon(IconKind::Consolidate, tokens.textSecondary, 16));
    spliceAction_->setIcon(makeIcon(IconKind::Splice, tokens.textSecondary, 16));
    splitAction_->setIcon(makeIcon(IconKind::Split, tokens.textSecondary, 16));
    previewButton_->setIcon(makeIcon(IconKind::SidePane, tokens.textSecondary, 18));
    preview_->applyColors();
    table_->viewport()->update();
}

int ArchiveView::sourceRow(int proxyRow) const {
    return proxy_->mapToSource(proxy_->index(proxyRow, 0)).row();
}

QStringList ArchiveView::selectedPaths() const {
    QStringList paths;
    for (const QModelIndex &index : table_->selectionModel()->selectedRows()) {
        paths += model_->archivePathAt(sourceRow(index.row()));
    }
    return paths;
}

QString ArchiveView::currentFolder() const {
    return model_->isSearching() ? QString() : model_->currentPath();
}

void ArchiveView::showFolder(const QString &path) { (void)model_->enterDirectory(path); }

void ArchiveView::showItem(const QString &path) {
    showFolder(path.section(QLatin1Char('/'), 0, -2));
    selectItem(path);
}

void ArchiveView::selectItem(const QString &path) {
    for (int row = 0; row < proxy_->rowCount(); ++row) {
        if (model_->archivePathAt(sourceRow(row)) == path) {
            table_->selectRow(row);
            table_->scrollTo(proxy_->index(row, 0), QAbstractItemView::PositionAtCenter);
            break;
        }
    }
}

void ArchiveView::setUndoable(bool undoable) {
    undoable_ = undoable;
    updateActions();
}

std::vector<SubtreeItem> ArchiveView::selectedItems() const {
    return model_->itemsUnder(selectedPaths());
}

void ArchiveView::enterFolder(const QString &path) {
    crossfade(
        body_, body_->rect(),
        [&]() {
            if (!searchEdit_->text().isEmpty()) {
                const QSignalBlocker blocker(searchEdit_);
                searchEdit_->clear();
                searchTimer_->stop();
                model_->setSearchFilter(QString());
            }
            model_->enterDirectory(path);
        },
        kFolderFadeMs);
}

void ArchiveView::goBack() {
    if (outer_.isEmpty()) {
        emit homeRequested();
    } else {
        emit outerRequested(static_cast<int>(outer_.size()) - 1);
    }
}

void ArchiveView::goUp() {
    if (model_->isSearching()) {
        searchEdit_->clear();
        return;
    }
    const QString left = model_->currentPath();
    if (left.isEmpty()) {
        if (!outer_.isEmpty()) {
            goBack();
        }
        return;
    }
    crossfade(
        body_, body_->rect(),
        [&]() {
            if (model_->goUp()) {
                selectItem(left); // the folder just left, as Explorer does
            }
        },
        kFolderFadeMs);
}

void ArchiveView::onActivated(int proxyRow) {
    const int row = sourceRow(proxyRow);
    if (model_->isDirectoryAt(row)) {
        enterFolder(model_->archivePathAt(row));
    } else {
        emit openRequested(model_->archivePathAt(row));
    }
}

void ArchiveView::onNavigated() {
    rebuildPath();
    if (proxy_->rowCount() > 0) {
        body_->setCurrentIndex(0);
        table_->scrollToTop();
    } else {
        emptyLabel_->setText(
            model_->isSearching() ? QStringLiteral("没有找到“%1”").arg(model_->searchFilter())
            : model_->currentPath().isEmpty() ? QStringLiteral("这个压缩包里没有文件")
                                              : QStringLiteral("这个文件夹是空的"));
        body_->setCurrentIndex(1);
    }
    updateActions();
    updateStatus();
    updatePreview();
}

void ArchiveView::setPreviewShown(bool shown) {
    previewWanted_ = shown;
    previewButton_->setChecked(shown);
    preview_->setVisible(shown && width() >= kPreviewFrom);
}

void ArchiveView::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    const bool room = width() >= kPreviewFrom;
    preview_->setVisible(previewWanted_ && room);
    previewButton_->setVisible(room);
}

void ArchiveView::refreshPreview() {
    preview_->showMessage({});
    updatePreview();
}

void ArchiveView::updatePreview() {
    const QModelIndexList rows = table_->selectionModel()->selectedRows();
    if (rows.size() != 1) {
        preview_->showMessage(rows.isEmpty() ? QStringLiteral("选中一个文件，在这里看看它")
                                             : QStringLiteral("选中了 %1 项").arg(rows.size()));
        return;
    }
    const QModelIndex &index = rows.first();
    const int row = sourceRow(index.row());
    PreviewPane::Item item;
    item.path = model_->archivePathAt(row);
    item.folder = model_->isDirectoryAt(row);
    item.decodeBytes = model_->decodeBytesAt(row);
    item.details = index.siblingAtColumn(ArchiveBrowserModel::ColumnSize).data().toString() +
                   QStringLiteral(" · ") +
                   index.siblingAtColumn(ArchiveBrowserModel::ColumnModified).data().toString();
    preview_->showItem(item);
}

void ArchiveView::rebuildPath() {
    while (QLayoutItem *item = pathRow_->takeAt(0)) {
        if (item->widget() != nullptr) {
            item->widget()->hide();
            item->widget()->deleteLater(); // may be the button being clicked
        }
        delete item;
    }
    QWidget *holder = pathRow_->parentWidget();
    const auto add = [this, holder](const QString &text, bool current) {
        auto *button = new QPushButton(holder);
        button->setProperty("crumb", true);
        button->setProperty("current", current);
        button->setText(escapeButtonMnemonic(
            button->fontMetrics().elidedText(text, Qt::ElideMiddle, kCrumbWidth)));
        button->setAccessibleName(text);
        pathRow_->addWidget(button);
        return button;
    };
    const auto addArrow = [this, holder]() {
        auto *arrow = new QLabel(holder);
        arrow->setPixmap(makeRotatedChevronIcon(0.0, activeThemeTokens().iconMuted, 12)
                             .pixmap(QSize(12, 12), devicePixelRatioF()));
        pathRow_->addWidget(arrow);
    };

    struct Crumb {
        QString text;
        std::function<void()> go;
    };
    std::vector<Crumb> crumbs;
    for (int level = 0; level < outer_.size(); ++level) {
        crumbs.push_back({outer_[level], [this, level]() { emit outerRequested(level); }});
    }
    const QString top = outer_.isEmpty() ? QStringLiteral("全部文件") : name_;
    if (model_->isSearching()) {
        crumbs.push_back({top, [this]() { searchEdit_->clear(); }});
        crumbs.push_back({QStringLiteral("“%1”的结果").arg(model_->searchFilter()), {}});
    } else {
        crumbs.push_back({top, [this]() { enterFolder(QString()); }});
        QString path;
        for (const QString &name : model_->breadcrumbSegments()) {
            path += path.isEmpty() ? name : QLatin1Char('/') + name;
            crumbs.push_back({name, [this, path]() { enterFolder(path); }});
        }
    }

    // The first one always shows.
    const std::size_t rest = crumbs.size() - 1;
    const std::size_t hidden = rest > kShownCrumbs ? rest - (kShownCrumbs - 1) : 0;
    for (std::size_t i = 0; i < crumbs.size(); ++i) {
        if (i > 0) {
            addArrow();
        }
        if (i == 1 && hidden > 0) {
            QPushButton *more = add(QStringLiteral("…"), false);
            more->setProperty("noArrow", true);
            more->setAccessibleName(QStringLiteral("中间的文件夹"));
            auto *menu = new QMenu(more);
            for (; i <= hidden; ++i) {
                menu->addAction(escapeButtonMnemonic(crumbs[i].text), this, crumbs[i].go);
            }
            more->setMenu(menu);
            addArrow();
        }
        QPushButton *button = add(crumbs[i].text, i + 1 == crumbs.size());
        if (crumbs[i].go) {
            connect(button, &QPushButton::clicked, this, crumbs[i].go);
        }
    }
    pathRow_->addStretch(1);
}

void ArchiveView::updateActions() {
    const bool some = table_->selectionModel()->hasSelection();
    const bool any = model_->rowCount() > 0 || model_->isSearching();
    extractButton_->setText(some ? QStringLiteral("解压所选") : QStringLiteral("全部解压"));
    extractButton_->setToolTip(QStringLiteral("解压到压缩包旁边的新文件夹（Ctrl+E）"));
    extractButton_->setEnabled(any && !running_);
    extractToButton_->setEnabled(any && !running_);
    verifyAction_->setEnabled(!foreign_ && !running_);
    verifyAction_->setVisible(!foreign_);
    for (QAction *action : {consolidateAction_, spliceAction_, splitAction_}) {
        action->setVisible(!isFixed());
        action->setEnabled(!running_);
    }
    settingsAction_->setEnabled(!running_); // the dialog would cover the button that cancels
    addButton_->setVisible(!isFixed());
    addButton_->setEnabled(!running_);
    removeButton_->setVisible(!isFixed());
    removeButton_->setEnabled(some && !running_ && !isFixed());
    undoAction_->setVisible(!isFixed());
    undoAction_->setEnabled(undoable_ && !running_);
    encodingCombo_->setEnabled(!running_);
    backButton_->setEnabled(!running_);
}

void ArchiveView::updateStatus() {
    const QModelIndexList rows = table_->selectionModel()->selectedRows();
    if (!rows.isEmpty()) {
        std::uint64_t bytes = 0;
        for (const QModelIndex &index : rows) {
            const auto size = index.siblingAtColumn(ArchiveBrowserModel::ColumnSize)
                                  .data(ArchiveBrowserModel::RoleSort)
                                  .toULongLong();
            bytes += std::min<std::uint64_t>(size, UINT64_MAX - bytes);
        }
        statusLabel_->setText(
            QStringLiteral("已选 %1 项 · %2").arg(rows.size()).arg(formatBytes(bytes)));
        return;
    }
    QStringList parts;
    if (model_->folderCount() > 0) {
        parts += QStringLiteral("%1 个文件夹").arg(model_->folderCount());
    }
    if (model_->fileCount() > 0) {
        parts += QStringLiteral("%1 个文件").arg(model_->fileCount());
    }
    if (model_->isSearchTruncated()) {
        parts +=
            QStringLiteral("结果太多，只列出前 %1 项").arg(ArchiveBrowserModel::kMaxSearchResults);
    }
    statusLabel_->setText(parts.join(QStringLiteral(" · ")));
}

void ArchiveView::showContextMenu(const QPoint &at) {
    if (!table_->indexAt(at).isValid()) {
        return;
    }
    QMenu menu(this);
    const QStringList paths = selectedPaths();
    if (const int row = table_->indexAt(at).row(); paths.size() == 1) {
        menu.addAction(QStringLiteral("打开"), this, [this, row]() { onActivated(row); })
            ->setEnabled(model_->isDirectoryAt(sourceRow(row)) || !running_);
        if (!model_->isDirectoryAt(sourceRow(row)) && hasArchiveName(paths.first())) {
            menu.addAction(QStringLiteral("用默认程序打开"), this,
                           [this, paths]() { emit openOutsideRequested(paths.first()); })
                ->setEnabled(!running_);
        }
        menu.addSeparator();
    }
    menu.addAction(extractButton_->text(), this, [this, paths]() { emit extractRequested(paths); })
        ->setEnabled(extractButton_->isEnabled());
    menu.addAction(extractToButton_->text(), this,
                   [this, paths]() { emit extractToRequested(paths); })
        ->setEnabled(extractToButton_->isEnabled());
    if (!isFixed()) {
        menu.addAction(QStringLiteral("从压缩包删除…"), this,
                       [this, paths]() { emit removeRequested(paths); })
            ->setEnabled(removeButton_->isEnabled());
    }
    menu.addSeparator();
    menu.addAction(QStringLiteral("复制包内路径"), this, [paths]() {
        QGuiApplication::clipboard()->setText(paths.join(QLatin1Char('\n')));
    });
    menu.exec(table_->viewport()->mapToGlobal(at));
}

} // namespace seedarc::gui
