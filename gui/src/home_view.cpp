// SPDX-License-Identifier: GPL-3.0-or-later
#include "home_view.hpp"

#include "theme.hpp"
#include "ui_helpers.hpp"
#include "window_frame.hpp"

#include <QDir>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QSize>
#include <QVBoxLayout>

namespace seedarc::gui {

namespace {

constexpr int kColumnWidth = 680;
constexpr int kShownRecent = 6;
constexpr int kNameWidth = 260;

} // namespace

HomeView::HomeView(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("HomeView"));
    setAttribute(Qt::WA_StyledBackground, true);
    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);

    auto *title = new QWidget(this);
    title->setFixedHeight(FramelessWindow::kTitleHeight);
    auto *titleRow = new QHBoxLayout(title);
    titleRow->setContentsMargins(metrics::kSpace4, 0,
                                 metrics::kCaptionControlsWidth + metrics::kSpace1, 0);
    auto *name = new QLabel(QStringLiteral("SeedArc"), title);
    name->setProperty("role", QStringLiteral("archiveName"));
    settingsButton_ = new QPushButton(title);
    settingsButton_->setProperty("iconOnly", true);
    settingsButton_->setToolTip(QStringLiteral("设置"));
    settingsButton_->setAccessibleName(QStringLiteral("设置"));
    connect(settingsButton_, &QPushButton::clicked, this, &HomeView::settingsRequested);
    titleRow->addWidget(name);
    titleRow->addStretch(1);
    titleRow->addWidget(settingsButton_);
    page->addWidget(title);

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("HomeScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *body = new QWidget(scroll);
    body->setObjectName(QStringLiteral("HomeBody"));
    auto *bodyRow = new QHBoxLayout(body);
    bodyRow->setContentsMargins(metrics::kSpace8, metrics::kSpace4, metrics::kSpace8,
                                metrics::kSpace8);
    auto *center = new QWidget(body);
    center->setMaximumWidth(kColumnWidth);
    bodyRow->addStretch(1);
    bodyRow->addWidget(center, 100);
    bodyRow->addStretch(1);
    auto *column = new QVBoxLayout(center);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace2);

    dropZone_ = new QFrame(center);
    dropZone_->setObjectName(QStringLiteral("DropZone"));
    dropZone_->setMinimumHeight(260);
    dropZone_->setMaximumHeight(360);
    auto *drop = new QVBoxLayout(dropZone_);
    drop->setSpacing(metrics::kSpace2);
    dropIcon_ = new QLabel(dropZone_);
    auto *hero = new QLabel(QStringLiteral("把文件拖进来"), dropZone_);
    hero->setProperty("role", QStringLiteral("hero"));
    auto *hint = new QLabel(QStringLiteral("压缩包会打开，其他文件会压缩"), dropZone_);
    hint->setProperty("role", QStringLiteral("muted"));
    for (QLabel *label : {dropIcon_, hero, hint}) {
        label->setAlignment(Qt::AlignCenter);
    }
    auto *openButton = new QPushButton(QStringLiteral("打开压缩包"), dropZone_);
    openButton->setProperty("variant", QStringLiteral("primary"));
    auto *compressButton = new QPushButton(QStringLiteral("压缩文件"), dropZone_);
    compressButton->setProperty("noArrow", true);
    auto *compressMenu = new QMenu(compressButton);
    compressMenu->addAction(QStringLiteral("选择文件…"), this, &HomeView::compressFilesRequested);
    compressMenu->addAction(QStringLiteral("选择文件夹…"), this,
                            &HomeView::compressFolderRequested);
    compressButton->setMenu(compressMenu);
    auto *mergeButton = new QPushButton(QStringLiteral("合并压缩包"), dropZone_);
    auto *buttons = new QHBoxLayout();
    buttons->setSpacing(metrics::kSpace2);
    buttons->addStretch(1);
    buttons->addWidget(openButton);
    buttons->addWidget(compressButton);
    buttons->addWidget(mergeButton);
    buttons->addStretch(1);
    drop->addStretch(1);
    drop->addWidget(dropIcon_);
    drop->addWidget(hero);
    drop->addWidget(hint);
    drop->addSpacing(metrics::kSpace3);
    drop->addLayout(buttons);
    drop->addStretch(1);
    column->addWidget(dropZone_, 1);

    recentTitle_ = new QLabel(QStringLiteral("最近打开"), center);
    recentTitle_->setProperty("role", QStringLiteral("muted"));
    recentClear_ = new QPushButton(QStringLiteral("清空"), center);
    recentClear_->setProperty("crumb", true);
    recentClear_->setAccessibleName(QStringLiteral("清空最近打开的记录"));
    recentClear_->setToolTip(QStringLiteral("只清空这里的记录，压缩包不受影响"));
    auto *recentHead = new QHBoxLayout();
    recentHead->setContentsMargins(metrics::kSpace3, metrics::kSpace3, metrics::kSpace1, 0);
    recentHead->addWidget(recentTitle_);
    recentHead->addStretch(1);
    recentHead->addWidget(recentClear_);
    column->addLayout(recentHead);
    recentRows_ = new QVBoxLayout();
    recentRows_->setSpacing(0);
    column->addLayout(recentRows_);
    column->addStretch(1);
    scroll->setWidget(body);
    page->addWidget(scroll, 1);

    connect(mergeButton, &QPushButton::clicked, this, &HomeView::mergeRequested);
    connect(openButton, &QPushButton::clicked, this, &HomeView::openRequested);
    connect(recentClear_, &QPushButton::clicked, this, &HomeView::clearRecentRequested);
    setRecent({});
    applyColors();
}

void HomeView::setRecent(const QStringList &archives) {
    recent_ = archives;
    while (QLayoutItem *item = recentRows_->takeAt(0)) {
        if (item->widget() != nullptr) {
            item->widget()->hide();
            item->widget()->deleteLater(); // may be the button being clicked
        }
        delete item;
    }
    recentTitle_->setVisible(!archives.isEmpty());
    recentClear_->setVisible(!archives.isEmpty());
    for (const QString &archive : archives.first(qMin(archives.size(), kShownRecent))) {
        const QFileInfo info(archive);
        const QString folder = QDir::toNativeSeparators(info.path());
        auto *row = new QPushButton(this);
        row->setProperty("recentItem", true);
        row->setAccessibleName(QStringLiteral("打开 ") + info.fileName());
        row->setToolTip(plainToolTip(QDir::toNativeSeparators(archive)));
        auto *cells = new QHBoxLayout(row);
        cells->setContentsMargins(metrics::kSpace3, 0, metrics::kSpace3, 0);
        cells->setSpacing(metrics::kSpace3);
        auto *icon = new QLabel(row);
        icon->setPixmap(makeIcon(IconKind::Archive, activeThemeTokens().accentFg, 18)
                            .pixmap(QSize(18, 18), devicePixelRatioF()));
        auto *name = new QLabel(row);
        name->setTextFormat(Qt::PlainText);
        name->setText(name->fontMetrics().elidedText(info.fileName(), Qt::ElideMiddle, kNameWidth));
        auto *place = new QLabel(row);
        place->setTextFormat(Qt::PlainText);
        place->setProperty("role", QStringLiteral("muted"));
        place->setText(place->fontMetrics().elidedText(folder, Qt::ElideMiddle, kNameWidth));
        for (QLabel *label : {icon, name, place}) {
            label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        }
        cells->addWidget(icon);
        cells->addWidget(name);
        cells->addStretch(1);
        cells->addWidget(place);
        connect(row, &QPushButton::clicked, this,
                [this, archive]() { emit recentChosen(archive); });
        recentRows_->addWidget(row);
    }
}

void HomeView::setRunning(bool running) {
    settingsButton_->setEnabled(!running); // the dialog would cover the button that cancels
}

void HomeView::setDropHighlight(bool over) {
    dropZone_->setProperty("over", over);
    repolish(dropZone_);
}

void HomeView::applyColors() {
    const ThemeTokens &tokens = activeThemeTokens();
    settingsButton_->setIcon(makeIcon(IconKind::Settings, tokens.textSecondary, 18));
    settingsButton_->setIconSize(QSize(18, 18));
    dropIcon_->setPixmap(makeIcon(IconKind::Archive, tokens.accentFg, 48)
                             .pixmap(QSize(48, 48), devicePixelRatioF()));
    setRecent(recent_);
}

} // namespace seedarc::gui
