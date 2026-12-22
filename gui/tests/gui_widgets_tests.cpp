// SPDX-License-Identifier: GPL-3.0-or-later
// Widget-level checks for layout behaviour that unit tests of the models cannot see: what is
// folded away, what shows only when it says something, and what the empty states hide.
#include "append_page.hpp"
#include "archive_browser_model.hpp"
#include "browse_page.hpp"
#include "compression_strategy_widget.hpp"
#include "consolidate_page.hpp"
#include "operation_runner.hpp"
#include "pack_page.hpp"
#include "path_utils.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_page.hpp"
#include "splice_page.hpp"
#include "test_support.hpp"

#include <QAbstractItemDelegate>
#include <QAbstractItemModel>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFrame>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QStyleOptionViewItem>
#include <QTableView>
#include <QWidget>
#include <QtTest/QtTest>

#include <cstddef>
#include <initializer_list>

using namespace seedarc::gui;
using namespace seedarc::gui::test_support;
using seedarc::experimental::describe_archive;
using seedarc::experimental::list_archive;

namespace {

template <typename T> T *findByAccessibleName(QWidget &root, const QString &name) {
    const auto all = root.findChildren<T *>();
    for (T *w : all) {
        if (w->accessibleName() == name) {
            return w;
        }
    }
    return nullptr;
}

template <typename T> QList<T *> findByText(QWidget &root, const QString &text) {
    QList<T *> out;
    const auto all = root.findChildren<T *>();
    for (T *w : all) {
        if (w->text() == text) {
            out.append(w);
        }
    }
    return out;
}

template <typename T> int countVisible(const QList<T *> &widgets) {
    int n = 0;
    for (const T *w : widgets) {
        n += w->isVisible() ? 1 : 0;
    }
    return n;
}

void showAndWait(QWidget &w) {
    w.resize(1400, 900);
    w.show();
    QVERIFY(QTest::qWaitForWindowExposed(&w));
}

} // namespace

class GuiWidgetsTests final : public QObject {
    Q_OBJECT

  private slots:
    void strategySeedFieldsFoldOnTaskPages();
    void strategySeedFieldsStayOpenInSettings();
    void packEmptyStateHidesDuplicates();
    void packFormatChoiceRenamesOutput();
    void spliceEmptyStateHasSingleFrame();
    void settingsUtcSwitchReachesSettings();
    void browseHistoryAndFormatRow();
    void browseForeignArchiveIsReadOnly();
    void browseColumnsFitTheirTexts();
    void emptyStatesShowTheirWholeText();
};

void GuiWidgetsTests::strategySeedFieldsFoldOnTaskPages() {
    CompressionStrategyWidget w(true);
    showAndWait(w);

    auto *seedEdit = findByAccessibleName<QLineEdit>(w, QStringLiteral("压缩种子 (Seed / 配方)"));
    auto *tierCombo = findByAccessibleName<QComboBox>(w, QStringLiteral("偏好档位"));
    QVERIFY(seedEdit != nullptr);
    QVERIFY(tierCombo != nullptr);

    // A plain preset: Seed details folded away, no preset label.
    QVERIFY(tierCombo->isVisible());
    QVERIFY(!seedEdit->isVisible());
    QCOMPARE(countVisible(findByText<QLabel>(w, QStringLiteral("匹配预设"))), 0);

    // Choosing the custom tier opens 「高级」 so the Seed field can be typed into, and the
    // label now says something.
    const int customIdx = tierCombo->findData(QStringLiteral("__custom__"), Qt::UserRole);
    QVERIFY(customIdx >= 0);
    tierCombo->setCurrentIndex(customIdx);
    emit tierCombo->activated(customIdx);
    QTRY_VERIFY(seedEdit->isVisible());
    QCOMPARE(countVisible(findByText<QLabel>(w, QStringLiteral("自定义种子"))), 1);
}

void GuiWidgetsTests::strategySeedFieldsStayOpenInSettings() {
    CompressionStrategyWidget w(false);
    showAndWait(w);
    auto *seedEdit = findByAccessibleName<QLineEdit>(w, QStringLiteral("压缩种子 (Seed / 配方)"));
    QVERIFY(seedEdit != nullptr);
    QVERIFY(seedEdit->isVisible());
}

void GuiWidgetsTests::packEmptyStateHidesDuplicates() {
    PackPage page;
    showAndWait(page);

    // The empty state carries its own add buttons; the top bar's copies stay hidden.
    QCOMPARE(countVisible(findByText<QPushButton>(page, QStringLiteral("添加文件…"))), 1);
    QCOMPARE(countVisible(findByText<QPushButton>(page, QStringLiteral("添加文件夹…"))), 1);

    // The primary action sits in the pinned bottom bar, and no override label shows on a
    // fresh job.
    const auto starts = findByText<QPushButton>(page, QStringLiteral("开始压缩"));
    QCOMPARE(starts.size(), qsizetype{1});
    QVERIFY(starts.front()->parentWidget() != nullptr);
    QCOMPARE(starts.front()->parentWidget()->objectName(), QStringLiteral("CtrlBottom"));
    QCOMPARE(countVisible(findByText<QLabel>(page, QStringLiteral("本次已覆盖默认"))), 0);
}

// ADR-0023 phase 4: the format list renames the output, and a typed extension picks the format.
void GuiWidgetsTests::packFormatChoiceRenamesOutput() {
    using seedarc::experimental::ForeignFormat;
    using seedarc::experimental::ForeignLayers;
    const ForeignLayers tarGz{ForeignFormat::gzip, ForeignFormat::tar};
    PackPage page;
    showAndWait(page);
    auto *combo = findByAccessibleName<QComboBox>(page, QStringLiteral("输出格式"));
    auto *path = findByAccessibleName<QLineEdit>(page, QStringLiteral("输出归档路径"));
    QVERIFY(combo != nullptr && path != nullptr);
    QVERIFY(!page.currentForeignFormat().has_value()); // SeedArc by default

    path->setText(QStringLiteral("C:/out/a.sarc"));
    combo->setCurrentIndex(combo->findData(QStringLiteral("tar.gz")));
    QVERIFY(page.currentForeignFormat() == tarGz);
    QVERIFY(path->text().endsWith(QStringLiteral("a.tar.gz")));
    combo->setCurrentIndex(combo->findData(QStringLiteral("zip")));
    QVERIFY(path->text().endsWith(QStringLiteral("a.zip")));
    combo->setCurrentIndex(0);
    QVERIFY(path->text().endsWith(QStringLiteral("a.sarc")));

    // Typing a name with an extension picks the format and keeps the name.
    path->clear();
    QTest::keyClicks(path, QStringLiteral("b.tgz"));
    QVERIFY(page.currentForeignFormat() == tarGz);
    QCOMPARE(path->text(), QStringLiteral("b.tgz"));
    QCOMPARE(page.withFormatExtension(QStringLiteral("c")), QStringLiteral("c.tar.gz"));
    QCOMPARE(page.withFormatExtension(QStringLiteral("d.7z")), QStringLiteral("d.tar.gz"));

    // RAR is not offered.
    QCOMPARE(combo->findData(QStringLiteral("rar")), -1);
    QCOMPARE(combo->count(), 12);
}

void GuiWidgetsTests::spliceEmptyStateHasSingleFrame() {
    SplicePage page;
    showAndWait(page);

    int bareCards = 0;
    for (const QFrame *f : page.findChildren<QFrame *>()) {
        if (f->property("card").toBool() && f->property("bare").toBool()) {
            ++bareCards;
        }
    }
    QCOMPARE(bareCards, 1); // the list card around the empty drop well
    QCOMPARE(countVisible(findByText<QPushButton>(page, QStringLiteral("添加归档…"))), 1);
    QCOMPARE(countVisible(findByText<QLabel>(page, QStringLiteral("0 个输入归档"))), 0);
}

void GuiWidgetsTests::settingsUtcSwitchReachesSettings() {
    SettingsPage page;
    page.setSettings(SettingsStore::factoryDefaults());
    showAndWait(page);

    const auto boxes = findByText<QCheckBox>(page, QStringLiteral("以 UTC 显示包内文件的修改时间"));
    QCOMPARE(boxes.size(), qsizetype{1});
    QVERIFY(!boxes.front()->isChecked());
    QVERIFY(!page.settings().appearance.utcTimes);

    boxes.front()->setChecked(true);
    QVERIFY(page.settings().appearance.utcTimes);
}

void GuiWidgetsTests::browseHistoryAndFormatRow() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString g0Dir = temp.filePath(QStringLiteral("g0"));
    QVERIFY(writeUtf8Text(toFsPath(g0Dir) / "a.txt", "generation zero\n"));
    const QString g1Dir = temp.filePath(QStringLiteral("g1"));
    QVERIFY(writeUtf8Text(toFsPath(g1Dir) / "b.txt", "generation one\n"));

    OperationRunner runner;
    const QString oneGen = temp.filePath(QStringLiteral("one.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(g0Dir, oneGen, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
    }
    const QString twoGen = temp.filePath(QStringLiteral("two.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startAppend(
            makeAppendReq(oneGen, QStringList{g1Dir}, twoGen, false, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
    }

    BrowsePage page;
    showAndWait(page);
    const auto load = [&page](const QString &path) {
        const auto desc = describe_archive(toFsPath(path));
        const auto listing = list_archive(toFsPath(path));
        QVERIFY(desc.has_value());
        QVERIFY(listing.has_value());
        page.setArchiveData(path, *desc, *listing);
    };
    auto *historyButton =
        findByAccessibleName<QPushButton>(page, QStringLiteral("展开或收起代历史面板"));
    auto *genTable = findByAccessibleName<QTableView>(page, QStringLiteral("归档代历史列表"));
    QVERIFY(historyButton != nullptr);
    QVERIFY(genTable != nullptr);

    // One generation: nothing to show, so no history button.
    load(oneGen);
    QVERIFY(!historyButton->isVisible());
    QVERIFY(!genTable->isVisible());

    // Two generations: the button offers the history, which starts collapsed.
    load(twoGen);
    QVERIFY(historyButton->isVisible());
    QVERIFY(!historyButton->isChecked());
    QVERIFY(!genTable->isVisible());

    // The format version is a summary row, not a badge beside the title.
    QCOMPARE(countVisible(findByText<QLabel>(page, QStringLiteral("v1"))), 1);
    QCOMPARE(countVisible(findByText<QLabel>(page, QStringLiteral("归档格式"))), 1);

    // Times: local by default, UTC when the setting asks for it.
    auto *fileTable = findByAccessibleName<QTableView>(page, QStringLiteral("归档文件列表"));
    QVERIFY(fileTable != nullptr);
    const auto header = [fileTable]() {
        return fileTable->model()
            ->headerData(ArchiveBrowserModel::ColumnModified, Qt::Horizontal, Qt::DisplayRole)
            .toString();
    };
    QCOMPARE(header(), QStringLiteral("修改时间"));
    page.setUtcTimes(true);
    QCOMPARE(header(), QStringLiteral("修改时间 (UTC)"));
}

// No text in the fixed columns may be cut off: "去重副本" and, in every folder, "上级目录" were.
void GuiWidgetsTests::browseColumnsFitTheirTexts() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString dir = temp.filePath(QStringLiteral("d"));
    for (const char *name : {"a.txt", "b.txt", "sub/c.txt"}) {
        QVERIFY(writeUtf8Text(toFsPath(dir) / name, "the same text\n"));
    }
    const QString archive = temp.filePath(QStringLiteral("d.sarc"));
    OperationRunner runner;
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(dir, archive, QStringLiteral("medium"))));
        QVERIFY(waiter.wait());
    }
    const auto desc = describe_archive(toFsPath(archive));
    const auto listing = list_archive(toFsPath(archive));
    QVERIFY(desc.has_value());
    QVERIFY(listing.has_value());

    BrowsePage page;
    showAndWait(page);
    page.setArchiveData(archive, *desc, *listing);
    auto *table = findByAccessibleName<QTableView>(page, QStringLiteral("归档文件列表"));
    QVERIFY(table != nullptr);

    QStringList seen;
    const auto check = [&seen, table]() {
        const QAbstractItemModel *model = table->model();
        for (int column = ArchiveBrowserModel::ColumnSize; column < model->columnCount();
             ++column) {
            const int width = table->columnWidth(column);
            const QString header = model->headerData(column, Qt::Horizontal).toString();
            QVERIFY2(table->horizontalHeader()->fontMetrics().horizontalAdvance(header) < width,
                     qPrintable(header));
            for (int row = 0; row < model->rowCount(); ++row) {
                const QModelIndex index = model->index(row, column);
                const QString text = index.data().toString();
                QStyleOptionViewItem option;
                option.initFrom(table);
                QVERIFY2(table->itemDelegateForIndex(index)->sizeHint(option, index).width() <=
                             width,
                         qPrintable(text));
                seen.append(text);
            }
        }
    };
    check();
    QVERIFY(seen.contains(QStringLiteral("去重副本")));

    // Into the folder: the first row is it, folders come first.
    emit table->doubleClicked(table->model()->index(0, 0));
    check();
    QVERIFY(seen.contains(QStringLiteral("上级目录")));

    // A longer header, and an arrow on the narrowest column.
    page.setUtcTimes(true);
    table->sortByColumn(ArchiveBrowserModel::ColumnGeneration, Qt::DescendingOrder);
    check();
}

// The card of an empty page is narrower than the page: its wrapped text needs the height at the
// width of the card.
void GuiWidgetsTests::emptyStatesShowTheirWholeText() {
    BrowsePage browse;
    PackPage pack;
    AppendPage append;
    ConsolidatePage consolidate;
    SplicePage splice;
    for (QWidget *page :
         std::initializer_list<QWidget *>{&browse, &pack, &append, &consolidate, &splice}) {
        for (const QSize size : {QSize(1400, 900), QSize(1000, 700)}) {
            page->resize(size);
            page->show();
            QVERIFY(QTest::qWaitForWindowExposed(page));
            QCoreApplication::processEvents();
            int cards = 0;
            for (const QFrame *frame : page->findChildren<QFrame *>()) {
                if (!frame->property("dropWell").toBool() || !frame->isVisible()) {
                    continue;
                }
                ++cards;
                for (const QLabel *label : frame->findChildren<QLabel *>()) {
                    if (label->isVisible() && label->wordWrap()) {
                        QVERIFY2(label->height() >= label->heightForWidth(label->width()),
                                 qPrintable(label->text()));
                    }
                }
            }
            QVERIFY2(cards >= 1, page->metaObject()->className());
        }
        page->hide();
    }
}

// ADR-0023 / ADR-0024: a foreign archive shows its own card and only 全部解压; the SeedArc
// columns and actions come back when a SeedArc archive is opened after it.
void GuiWidgetsTests::browseForeignArchiveIsReadOnly() {
    const auto zip = toFsPath(QString::fromUtf8(SEEDARC_FOREIGN_FIXTURES_DIR)) / "tree.zip";
    const auto listing = seedarc::experimental::list_foreign_archive(zip);
    QVERIFY(listing.has_value());

    BrowsePage page;
    showAndWait(page);
    page.setForeignArchiveData(fromFsPath(zip), *listing, 623);
    QVERIFY(page.isForeignLoaded());

    QCOMPARE(countVisible(findByText<QLabel>(page, QStringLiteral("其他程序的归档"))), 1);
    QCOMPARE(countVisible(findByText<QLabel>(page, QStringLiteral("规范 Seed 与摘要"))), 0);
    QCOMPARE(countVisible(findByText<QLabel>(page, QStringLiteral("zip"))), 1);
    QCOMPARE(countVisible(findByText<QPushButton>(page, QStringLiteral("全部解压"))), 1);
    for (const auto *hidden : {"解压所选", "校验完整性", "删除所选…", "追加…", "整理…"}) {
        QCOMPARE(countVisible(findByText<QPushButton>(page, QString::fromUtf8(hidden))), 0);
    }
    auto *fileTable = findByAccessibleName<QTableView>(page, QStringLiteral("归档文件列表"));
    QVERIFY(fileTable != nullptr);
    QVERIFY(fileTable->isColumnHidden(ArchiveBrowserModel::ColumnGeneration));
    QVERIFY(fileTable->isColumnHidden(ArchiveBrowserModel::ColumnAlias));
    QVERIFY(!fileTable->isColumnHidden(ArchiveBrowserModel::ColumnSize));
    // The top level of tree.zip: a.txt, é.txt and dir.
    QTRY_VERIFY(fileTable->model()->rowCount() >= 3);
    auto *nameCombo = findByAccessibleName<QComboBox>(page, QStringLiteral("文件名编码"));
    QVERIFY(nameCombo != nullptr);
    QVERIFY(!nameCombo->isVisible()); // tree.zip's names are all UTF-8-flagged or ASCII

    // FMT-001: legacy names show the encoding choice, with the guess; a pick asks for a relisting.
    const auto gbk = toFsPath(QString::fromUtf8(SEEDARC_FOREIGN_FIXTURES_DIR)) / "gbk.zip";
    const auto gbkListing = seedarc::experimental::list_foreign_archive(
        gbk, seedarc::experimental::ForeignListOptions{});
    QVERIFY(gbkListing.has_value());
    page.setForeignArchiveData(fromFsPath(gbk), *gbkListing, 491);
    QVERIFY(nameCombo->isVisible());
    QCOMPARE(nameCombo->currentText(), QStringLiteral("自动（猜测为 GBK）"));
    std::optional<seedarc::experimental::ForeignNameEncoding> chosen;
    connect(
        &page, &BrowsePage::foreignNameEncodingChosen, &page,
        [&chosen](const QString &, seedarc::experimental::ForeignNameEncoding e) { chosen = e; });
    emit nameCombo->activated(nameCombo->findText(QStringLiteral("Big5（繁体中文）")));
    QVERIFY(chosen == seedarc::experimental::ForeignNameEncoding::big5);

    // A SeedArc archive afterwards gets the full page back.
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString srcDir = temp.filePath(QStringLiteral("src"));
    QVERIFY(writeUtf8Text(toFsPath(srcDir) / "a.txt", "seedarc\n"));
    OperationRunner runner;
    const QString sarc = temp.filePath(QStringLiteral("a.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(srcDir, sarc, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
    }
    const auto desc = describe_archive(toFsPath(sarc));
    const auto files = list_archive(toFsPath(sarc));
    QVERIFY(desc.has_value() && files.has_value());
    page.setArchiveData(sarc, *desc, *files);
    QVERIFY(!page.isForeignLoaded());
    QCOMPARE(countVisible(findByText<QLabel>(page, QStringLiteral("其他程序的归档"))), 0);
    QCOMPARE(countVisible(findByText<QPushButton>(page, QStringLiteral("校验完整性"))), 1);
    QVERIFY(!fileTable->isColumnHidden(ArchiveBrowserModel::ColumnGeneration));
}
QTEST_MAIN(GuiWidgetsTests)
#include "gui_widgets_tests.moc"
