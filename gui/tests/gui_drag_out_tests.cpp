// SPDX-License-Identifier: GPL-3.0-or-later
// Dragging files out of an archive (GUI-006). Explorer's own drop target takes them, called
// directly: no mouse is moved.
#include "app_window.hpp"
#include "archive_browser_model.hpp"
#include "drag_out.hpp"
#include "seedarc/foreign_archive.hpp"
#include "task_banner.hpp"
#include "test_support.hpp"

#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QTableView>
#include <QtTest/QtTest>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <ole2.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <array>
#include <future>
#include <memory>

using namespace seedarc::gui;
using namespace seedarc::gui::test_support;
using Microsoft::WRL::ComPtr;
using seedarc::experimental::ListedFile;

namespace {

FORMATETC format(const wchar_t *name, DWORD medium, LONG index = -1) {
    return {static_cast<CLIPFORMAT>(RegisterClipboardFormatW(name)), nullptr, DVASPECT_CONTENT,
            index, medium};
}

ComPtr<IDataObject> dataOf(const std::shared_ptr<DragOut> &drag) {
    ComPtr<IDataObject> data;
    data.Attach(makeDragData(drag));
    return data;
}

HRESULT contentOf(IDataObject *data, LONG index, ComPtr<IStream> &stream) {
    FORMATETC asked = format(CFSTR_FILECONTENTS, TYMED_ISTREAM, index);
    STGMEDIUM medium{};
    const HRESULT hr = data->GetData(&asked, &medium);
    if (SUCCEEDED(hr)) {
        stream.Attach(medium.pstm);
    }
    return hr;
}

std::vector<FILEDESCRIPTORW> namesOf(IDataObject *data) {
    FORMATETC asked = format(CFSTR_FILEDESCRIPTORW, TYMED_HGLOBAL);
    STGMEDIUM medium{};
    if (FAILED(data->GetData(&asked, &medium))) {
        return {};
    }
    const auto *group = static_cast<const FILEGROUPDESCRIPTORW *>(GlobalLock(medium.hGlobal));
    std::vector<FILEDESCRIPTORW> out(group->fgd, group->fgd + group->cItems);
    GlobalUnlock(medium.hGlobal);
    ReleaseStgMedium(&medium);
    return out;
}

ComPtr<IDropTarget> explorerFolder(const QString &path) {
    ComPtr<IShellItem> item;
    ComPtr<IDropTarget> target;
    const std::wstring name = QDir::toNativeSeparators(path).toStdWString();
    if (SUCCEEDED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        (void)item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&target));
    }
    return target;
}

ListedFile listed(const char *path, std::uint64_t size = 1) {
    ListedFile file;
    file.path = path;
    file.size = size;
    return file;
}

} // namespace

class GuiDragOutTests final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();
    void cleanup();

    void itemsAreNamedForTheirNewPlace();
    void badNamesAreRefused();
    void onlyNamesBeforeTheDrop();
    void explorerCopies_data();
    void explorerCopies();
    void explorerPassesTheMarkOn();
    void failureReachesTheReader();
    void cancelEndsTheWait();
    void closedDragNeverStarts();

    void draggingRowsStartsOne();
    void windowAsksForThePassword();
    void windowAsksBeforeItCloses();

  private:
    struct Run {
        std::shared_ptr<DragOut> drag;
        std::shared_ptr<std::promise<std::pair<QString, bool>>> ended;
    };
    Run make(const QString &archive, const QStringList &paths, bool foreign = false,
             const std::optional<QString> &password = {});
    [[nodiscard]] QString takenDirectory() const { return temp_->filePath("taken"); }

    std::unique_ptr<ScopedTempDir> shared_;
    QString sarc_;
    QString zip_;
    QString locked_;
    std::unique_ptr<ScopedTempDir> temp_;
};

void GuiDragOutTests::initTestCase() {
    QVERIFY(SUCCEEDED(OleInitialize(nullptr)));
    shared_ = std::make_unique<ScopedTempDir>();
    QVERIFY(shared_->isValid());
    const fs::path src = shared_->fsChild(QStringLiteral("src"));
    QVERIFY(writeUtf8Text(src / u8"说明.txt", "read me"));
    QVERIFY(writeUtf8Text(src / u8"照片" / "2025" / u8"一.txt", "one"));
    QVERIFY(writeUtf8Text(src / u8"照片" / "empty.txt", ""));
    QVERIFY(writeBytes(src / u8"照片" / "big.bin", makeDeterministicBytes(5 * 1024 * 1024 + 3, 7)));
    QVERIFY(fs::create_directory(src / u8"照片" / u8"空的"));
    setMtimeNs(src / u8"说明.txt", 1'600'000'000'000'000'000);

    sarc_ = shared_->filePath(QStringLiteral("a.sarc"));
    OperationRunner runner;
    OperationWaiter waiter(runner);
    QVERIFY(runner.startPack(makePackReq(shared_->filePath(QStringLiteral("src")), sarc_)));
    QVERIFY(waiter.wait());
    QVERIFY(waiter.packSummary.has_value());

    const auto foreign = [&src](const QString &to, seedarc::experimental::ForeignFormat kind,
                                bool locked) {
        seedarc::experimental::ForeignCreateOptions options;
        options.format = {kind, std::nullopt};
        options.tier = "fastest";
        if (locked) {
            options.password = "open sesame";
        }
        const std::array inputs{src / u8"说明.txt", src / u8"照片"};
        return seedarc::experimental::create_foreign_archive(inputs, toFsPath(to), options)
            .has_value();
    };
    zip_ = shared_->filePath(QStringLiteral("a.zip"));
    QVERIFY(foreign(zip_, seedarc::experimental::ForeignFormat::zip, false));
    locked_ = shared_->filePath(QStringLiteral("locked.7z"));
    QVERIFY(foreign(locked_, seedarc::experimental::ForeignFormat::seven_zip, true));
}

void GuiDragOutTests::cleanupTestCase() {
    shared_.reset();
    OleUninitialize();
}

void GuiDragOutTests::init() {
    temp_ = std::make_unique<ScopedTempDir>();
    QVERIFY(temp_->isValid());
}

void GuiDragOutTests::cleanup() { temp_.reset(); }

GuiDragOutTests::Run GuiDragOutTests::make(const QString &archive, const QStringList &paths,
                                           bool foreign, const std::optional<QString> &password) {
    std::vector<SubtreeItem> items;
    for (const QString &path : paths) {
        items.push_back({path.section(QLatin1Char('/'), -1), path, false, 0, 0});
    }
    if (paths.contains(QStringLiteral("照片"))) {
        // As the window's list gives them.
        seedarc::experimental::ArchiveListing listing;
        listing.files = {listed("说明.txt", 7), listed("照片/2025/一.txt", 3),
                         listed("照片/big.bin", 5 * 1024 * 1024 + 3), listed("照片/empty.txt", 0)};
        listing.files[0].modified = 1'600'000'000'000'000'000;
        listing.empty_directories = {"照片/空的"};
        ArchiveBrowserModel model;
        model.setListing(std::move(listing));
        items = model.itemsUnder(paths);
    }
    Run run;
    run.ended = std::make_shared<std::promise<std::pair<QString, bool>>>();
    run.drag = std::make_shared<DragOut>(
        TakeRequest{archive, paths, {}, foreign, password}, std::move(items), takenDirectory(),
        DragOut::Callbacks{[] {}, [](std::uint64_t, std::uint64_t) {},
                           [ended = run.ended](const Taken &taken, bool cancelled) {
                               ended->set_value({taken.problem, cancelled});
                           }});
    return run;
}

void GuiDragOutTests::itemsAreNamedForTheirNewPlace() {
    seedarc::experimental::ArchiveListing listing;
    listing.files = {listed("a/x.txt", 1), listed("b/X.txt", 2), listed("b/c/deep.txt", 3),
                     listed("b/.hidden", 4)};
    listing.empty_directories = {"b/c/none"};
    ArchiveBrowserModel model;
    model.setListing(std::move(listing));
    const auto names = [&model](const QStringList &paths) {
        QStringList out;
        for (const SubtreeItem &item : model.itemsUnder(paths)) {
            out += item.path + QLatin1Char('>') + item.name + (item.folder ? "/" : "");
        }
        return out;
    };
    // Search results from two folders: told apart, whatever their case.
    QCOMPARE(names({"a/x.txt", "b/X.txt"}), (QStringList{"a/x.txt>x.txt", "b/X.txt>X (2).txt"}));
    // A folder comes before what is in it, an empty one too.
    QCOMPARE(names({"b/c"}),
             (QStringList{"b/c>c/", "b/c/deep.txt>c/deep.txt", "b/c/none>c/none/"}));
    QCOMPARE(names({"b"}).size(), 6);
    QCOMPARE(names({"b"}).first(), QStringLiteral("b>b/"));
    QVERIFY(names({"b"}).contains(QStringLiteral("b/.hidden>b/.hidden")));
    QCOMPARE(names({"not there"}), QStringList{});
}

void GuiDragOutTests::badNamesAreRefused() {
    const auto refusal = [](const QString &name) {
        return DragOut::refusal({SubtreeItem{name, name, false, 1, 0}});
    };
    QVERIFY(refusal(QStringLiteral("好的/名字.txt")).isEmpty());
    for (const char *bad : {"../x", "a/../../x", "/x", "C:/x", "a\\b", "x:y", "NUL", "a/./b", ""}) {
        QVERIFY2(!refusal(QString::fromUtf8(bad)).isEmpty(), bad);
    }
    QVERIFY(!refusal(QString(100, u'a') + u'/' + QString(100, u'b') + u'/' + QString(100, u'c'))
                 .isEmpty());
    QVERIFY(!DragOut::refusal({}).isEmpty());
    QVERIFY(!DragOut::refusal(std::vector<SubtreeItem>(DragOut::kMaxItems + 1)).isEmpty());
}

void GuiDragOutTests::onlyNamesBeforeTheDrop() {
    const Run run = make(sarc_, {QStringLiteral("说明.txt"), QStringLiteral("照片")});
    const auto data = dataOf(run.drag);
    const auto names = namesOf(data.Get());
    QCOMPARE(names.size(), run.drag->items().size());
    bool folder = false;
    for (const FILEDESCRIPTORW &d : names) {
        const QString name = QString::fromWCharArray(d.cFileName);
        QVERIFY(!name.contains(QLatin1Char('/')));
        if (name == QStringLiteral("说明.txt")) {
            QVERIFY((d.dwFlags & FD_FILESIZE) != 0);
            QCOMPARE(d.nFileSizeLow, DWORD{7});
            QVERIFY((d.dwFlags & FD_WRITESTIME) != 0);
        }
        folder = folder || (name == QStringLiteral("照片\\空的") &&
                            (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    }
    QVERIFY(folder);

    // Whoever asks while the mouse passes over gets nothing, and nothing is extracted.
    ComPtr<IStream> stream;
    const auto &items = run.drag->items();
    const auto file = std::ranges::find_if(items, [](const auto &i) { return !i.folder; });
    const auto folderAt = std::ranges::find_if(items, [](const auto &i) { return i.folder; });
    QVERIFY(file != items.end() && folderAt != items.end());
    const auto index = static_cast<LONG>(file - items.begin());
    QCOMPARE(contentOf(data.Get(), index, stream), E_ACCESSDENIED);
    QVERIFY(!run.drag->isBusy());
    QVERIFY(!QFileInfo::exists(takenDirectory()));
    // Paths are not offered: asking for one would extract at once.
    FORMATETC path{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    QVERIFY(data->QueryGetData(&path) != S_OK);

    run.drag->drop();
    QCOMPARE(contentOf(data.Get(), 9999, stream), DV_E_LINDEX);
    QCOMPARE(contentOf(data.Get(), -1, stream), DV_E_LINDEX);
    QCOMPARE(contentOf(data.Get(), static_cast<LONG>(folderAt - items.begin()), stream),
             DV_E_LINDEX);
    QVERIFY(!QFileInfo::exists(takenDirectory()));
    // The shell keeps its own things in it.
    FORMATETC own = format(L"SeedArc test", TYMED_HGLOBAL);
    STGMEDIUM medium{};
    medium.tymed = TYMED_HGLOBAL;
    medium.hGlobal = GlobalAlloc(GHND, 16);
    QCOMPARE(data->SetData(&own, &medium, TRUE), S_OK);
    STGMEDIUM back{};
    QCOMPARE(data->GetData(&own, &back), S_OK);
    QVERIFY(back.hGlobal != nullptr);
    ReleaseStgMedium(&back);
}

void GuiDragOutTests::explorerCopies_data() {
    QTest::addColumn<QString>("archive");
    QTest::addColumn<bool>("foreign");
    QTest::addColumn<QString>("password");
    QTest::newRow("sarc") << sarc_ << false << QString();
    QTest::newRow("zip") << zip_ << true << QString();
    QTest::newRow("locked 7z") << locked_ << true << QStringLiteral("open sesame");
}

void GuiDragOutTests::explorerCopies() {
    QFETCH(QString, archive);
    QFETCH(bool, foreign);
    QFETCH(QString, password);
    Run run = make(archive, {QStringLiteral("说明.txt"), QStringLiteral("照片")}, foreign,
                   password.isEmpty() ? std::optional<QString>() : password);
    const QString to = temp_->filePath(QStringLiteral("to"));
    QVERIFY(QDir().mkpath(to));
    const auto target = explorerFolder(to);
    QVERIFY(target);
    {
        const auto data = dataOf(run.drag);
        DWORD effect = DROPEFFECT_COPY;
        QCOMPARE(target->DragEnter(data.Get(), MK_LBUTTON, {}, &effect), S_OK);
        QCOMPARE(effect, DWORD{DROPEFFECT_COPY});
        for (int i = 0; i < 20; ++i) {
            effect = DROPEFFECT_COPY;
            target->DragOver(MK_LBUTTON, {}, &effect);
        }
        QVERIFY(!QFileInfo::exists(takenDirectory()));
        run.drag->drop();
        effect = DROPEFFECT_COPY;
        QCOMPARE(target->Drop(data.Get(), 0, {}, &effect), S_OK);
    }
    const auto source = snapshotTree(shared_->fsChild(QStringLiteral("src")));
    QVERIFY(source.has_value());
    const auto same = [&]() {
        const auto got = snapshotTree(toFsPath(to));
        return got && got->files == source->files && got->directories == source->directories;
    };
    QTRY_VERIFY_WITH_TIMEOUT(same(), 30'000);
    QTRY_COMPARE_WITH_TIMEOUT(snapshotTree(toFsPath(to))->mtimesNs.at(QStringLiteral("说明.txt")),
                              std::int64_t{1'600'000'000'000'000'000}, 10'000);
    // Once Explorer has let go of it, the temporary files go.
    const std::weak_ptr<DragOut> last = run.drag;
    run.drag.reset();
    QTRY_VERIFY_WITH_TIMEOUT(last.expired(), 30'000);
    QTRY_VERIFY(!QFileInfo::exists(takenDirectory()));
}

void GuiDragOutTests::explorerPassesTheMarkOn() {
    const QString marked = temp_->filePath(QStringLiteral("marked.sarc"));
    fs::copy_file(toFsPath(sarc_), toFsPath(marked));
    {
        QFile mark(marked + QStringLiteral(":Zone.Identifier"));
        QVERIFY(mark.open(QIODevice::WriteOnly));
        mark.write("[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=https://example.com/\r\n");
    }
    QCOMPARE(markedZone(marked), std::optional<std::uint32_t>(3));
    QCOMPARE(markedZone(sarc_), std::optional<std::uint32_t>());
    const Run run = make(marked, {QStringLiteral("说明.txt")});
    const QString to = temp_->filePath(QStringLiteral("to"));
    QVERIFY(QDir().mkpath(to));
    const auto target = explorerFolder(to);
    QVERIFY(target);
    const auto data = dataOf(run.drag);
    DWORD effect = DROPEFFECT_COPY;
    QCOMPARE(target->DragEnter(data.Get(), MK_LBUTTON, {}, &effect), S_OK);
    run.drag->drop();
    effect = DROPEFFECT_COPY;
    QCOMPARE(target->Drop(data.Get(), 0, {}, &effect), S_OK);
    const QString copied = to + QStringLiteral("/说明.txt");
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(copied), 30'000);
    QTRY_COMPARE_WITH_TIMEOUT(markedZone(copied), std::optional<std::uint32_t>(3), 10'000);
}

void GuiDragOutTests::failureReachesTheReader() {
    const Run run = make(locked_, {QStringLiteral("说明.txt")}, true);
    const auto data = dataOf(run.drag);
    run.drag->drop();
    ComPtr<IStream> stream;
    QCOMPARE(contentOf(data.Get(), 0, stream), S_OK);
    std::array<char, 16> buffer{};
    ULONG got = 1;
    QVERIFY(FAILED(stream->Read(buffer.data(), 16, &got)));
    QCOMPARE(got, ULONG{0});
    const auto ended = run.ended->get_future().get();
    QCOMPARE(ended.first, QString::fromUtf8(seedarc::experimental::foreign_password_needed));
    QVERIFY(!ended.second);
    QVERIFY(!QFileInfo::exists(takenDirectory()));
    QVERIFY(!run.drag->isBusy());
}

void GuiDragOutTests::cancelEndsTheWait() {
    const Run run = make(sarc_, {QStringLiteral("照片")});
    const auto data = dataOf(run.drag);
    run.drag->drop();
    run.drag->cancel();
    const auto &items = run.drag->items();
    const auto file = std::ranges::find_if(items, [](const auto &i) { return !i.folder; });
    QVERIFY(file != items.end());
    ComPtr<IStream> stream;
    QCOMPARE(contentOf(data.Get(), static_cast<LONG>(file - items.begin()), stream), S_OK);
    std::array<char, 16> buffer{};
    ULONG got = 0;
    QCOMPARE(stream->Read(buffer.data(), 16, &got), HRESULT_FROM_WIN32(ERROR_CANCELLED));
    QVERIFY(!QFileInfo::exists(takenDirectory()));
}

void GuiDragOutTests::closedDragNeverStarts() {
    const Run run = make(sarc_, {QStringLiteral("说明.txt")});
    run.drag->drop();
    run.drag->close();
    run.drag->start();
    QVERIFY(!run.drag->isBusy());
    QVERIFY(!run.drag->waitFor(0).has_value());
}

// ---- the window ---------------------------------------------------------------------------------

namespace {

struct Window {
    explicit Window(const ScopedTempDir &temp)
        : window(SettingsStore(temp.filePath(QStringLiteral("settings.ini"))), false) {
        window.setDragger([this](const std::shared_ptr<DragOut> &d) { drag = d; });
        window.show();
    }
    [[nodiscard]] bool open(const QString &path) {
        window.openArchive(path);
        return QTest::qWaitFor([&] { return !window.isBusy(); }, 30'000) &&
               window.openedArchive() == path;
    }
    [[nodiscard]] QTableView *table() const {
        return window.findChild<QTableView *>(QStringLiteral("FileList"));
    }
    AppWindow window;
    std::shared_ptr<DragOut> drag;
};

} // namespace

void GuiDragOutTests::draggingRowsStartsOne() {
    Window w(*temp_);
    QVERIFY(QTest::qWaitForWindowExposed(&w.window));
    QVERIFY(w.open(sarc_));
    QTableView *table = w.table();
    QCOMPARE(table->model()->rowCount(), 2);
    table->selectAll();
    QWidget *area = table->viewport();
    const QPoint from = table->visualRect(table->model()->index(0, 0)).center();
    QTest::mousePress(area, Qt::LeftButton, {}, from);
    QTest::mouseMove(area, from + QPoint(3, 0));
    QVERIFY(w.drag == nullptr); // a trembling click
    QTest::mouseMove(area, from + QPoint(60, 10));
    QVERIFY(w.drag != nullptr);
    QTest::mouseRelease(area, Qt::LeftButton, {}, from + QPoint(60, 10));
    QCOMPARE(table->selectionModel()->selectedRows().size(), 2);
    QCOMPARE(w.drag->items().size(), std::size_t{7});
    QVERIFY(!w.drag->isBusy());

    // Dropped: the banner tells of it and is gone in the end; the content comes through.
    const auto &items = w.drag->items();
    const auto big = std::ranges::find_if(
        items, [](const auto &i) { return i.name == QStringLiteral("照片/big.bin"); });
    QVERIFY(big != items.end());
    w.drag->drop();
    ComPtr<IStream> stream;
    QCOMPARE(contentOf(dataOf(w.drag).Get(), static_cast<LONG>(big - items.begin()), stream), S_OK);
    std::vector<std::uint8_t> bytes(big->bytes + 1);
    ULONG got = 0;
    QCOMPARE(stream->Read(bytes.data(), static_cast<ULONG>(bytes.size()), &got), S_FALSE);
    bytes.resize(got);
    QVERIFY(bytes == makeDeterministicBytes(5 * 1024 * 1024 + 3, 7));
    QTRY_VERIFY(!w.window.findChild<TaskBanner *>()->isVisible());

    // Nothing selected, nothing dragged.
    stream.Reset();
    w.drag.reset();
    table->clearSelection();
    w.window.dragOut();
    QVERIFY(w.drag == nullptr);
}

void GuiDragOutTests::windowAsksForThePassword() {
    Window w(*temp_);
    QVERIFY(w.open(locked_));
    w.table()->selectRow(1);
    w.window.dragOut();
    QVERIFY(w.drag != nullptr);
    bool asked = false;
    QTimer answer;
    connect(&answer, &QTimer::timeout, this, [&]() {
        if (auto *dialog = w.window.findChild<QInputDialog *>()) {
            asked = true;
            dialog->setTextValue(QStringLiteral("open sesame"));
            dialog->accept();
        }
    });
    answer.start(20);
    w.drag->drop();
    w.drag->start();
    auto *banner = w.window.findChild<TaskBanner *>();
    QTRY_VERIFY_WITH_TIMEOUT(asked && banner->text().contains(QStringLiteral("再拖一次")), 30'000);
    answer.stop();
    w.drag.reset();
    w.window.dragOut();
    QVERIFY(w.drag != nullptr);
    w.drag->drop();
    w.drag->start();
    const auto file =
        std::ranges::find_if(w.drag->items(), [](const auto &i) { return !i.folder; });
    QVERIFY(w.drag->waitFor(static_cast<std::size_t>(file - w.drag->items().begin())).has_value());
}

void GuiDragOutTests::windowAsksBeforeItCloses() {
    Window w(*temp_);
    QVERIFY(w.open(sarc_));
    w.table()->selectAll();
    w.window.dragOut();
    QVERIFY(w.drag != nullptr);
    w.drag->drop();
    w.drag->setCopying(true); // as Explorer says it
    QVERIFY(!w.window.close());
    auto *box = w.window.findChild<QMessageBox *>();
    QVERIFY(box != nullptr);
    QVERIFY(box->text().contains(QStringLiteral("还没有复制完")));
    // Not two at a time.
    const auto first = w.drag;
    w.window.dragOut();
    QCOMPARE(w.drag, first);
    for (QAbstractButton *b : box->buttons()) {
        if (b->text() == QStringLiteral("取消并退出")) {
            b->click();
        }
    }
    QTRY_VERIFY(!w.window.isVisible());
}

QTEST_MAIN(GuiDragOutTests)
#include "gui_drag_out_tests.moc"
