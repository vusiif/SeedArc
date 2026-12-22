// SPDX-License-Identifier: GPL-3.0-or-later
// Single files out of an archive (ItemFetcher) and what the preview makes of them.
#include "item_fetcher.hpp"
#include "preview_pane.hpp"
#include "test_support.hpp"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLockFile>
#include <QProcess>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include <filesystem>
#include <memory>

using namespace seedarc::gui;
using namespace seedarc::gui::test_support;

namespace {

constexpr int kWait = 60'000;

bool putFile(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) &&
           file.write(bytes) == bytes.size();
}

QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<unreadable>");
}

FetchRequest want(const QString &item, bool keep = false) {
    FetchRequest request;
    request.item = item;
    request.keep = keep;
    return request;
}

} // namespace

class GuiPreviewTests final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanup();

    void takesOneFileOut();
    void onlyTheLastRequestAnswers();
    void cacheStaysWithinItsLimit();
    void changingTheArchiveDropsFiles();
    void openedFilesStay();
    void leftDirectoriesAreRemoved();
    void markOfTheWebIsPassedOn();
    void failuresAreReported();

    void kindsByName();
    void imagesAreReadWithinLimits();
    void textIsDecoded();
    void paneAsksOnlyWhenItShould();

  private:
    // The local file, or empty when it failed.
    QString take(ItemFetcher &fetcher, FetchRequest request);

    std::unique_ptr<ScopedTempDir> shared_;
    QString archive_;
    std::unique_ptr<ScopedTempDir> temp_;
    QString root_;
};

void GuiPreviewTests::initTestCase() {
    shared_ = std::make_unique<ScopedTempDir>();
    QVERIFY(shared_->isValid());
    const QString src = shared_->filePath(QStringLiteral("src"));
    QVERIFY(putFile(src + QStringLiteral("/a.txt"), "alpha"));
    QVERIFY(putFile(src + QStringLiteral("/文件夹/深/b.txt"), "beta"));
    for (const char *name : {"/one.bin", "/two.bin", "/three.bin"}) {
        QVERIFY(
            putFile(src + QString::fromLatin1(name), QByteArray(1000, name[1]) + QByteArray(name)));
    }
    archive_ = shared_->filePath(QStringLiteral("x.sarc"));
    OperationRunner runner;
    OperationWaiter waiter(runner);
    QVERIFY(runner.startPack(makePackReq(src, archive_, QStringLiteral("fastest"))));
    QVERIFY(waiter.wait());
}

void GuiPreviewTests::init() {
    temp_ = std::make_unique<ScopedTempDir>();
    QVERIFY(temp_->isValid());
    root_ = temp_->filePath(QStringLiteral("root"));
}

void GuiPreviewTests::cleanup() { temp_.reset(); }

QString GuiPreviewTests::take(ItemFetcher &fetcher, FetchRequest request) {
    QSignalSpy fetched(&fetcher, &ItemFetcher::fetched);
    QSignalSpy failed(&fetcher, &ItemFetcher::failed);
    const quint64 id = fetcher.fetch(std::move(request));
    if (id == 0 || !QTest::qWaitFor([&]() { return fetched.size() + failed.size() > 0; }, kWait) ||
        fetched.isEmpty() || fetched[0][0].toULongLong() != id) {
        return {};
    }
    return fetched[0][1].toString();
}

void GuiPreviewTests::takesOneFileOut() {
    {
        ItemFetcher fetcher(nullptr, root_);
        QCOMPARE(fetcher.fetch(want(QStringLiteral("a.txt"))), quint64{0}); // no archive yet
        QVERIFY(!QFileInfo::exists(root_));                                 // and nothing made
        fetcher.setArchive(archive_);
        const QString file = take(fetcher, want(QStringLiteral("文件夹/深/b.txt")));
        QCOMPARE(contents(file), QByteArray("beta"));
        QVERIFY(file.startsWith(fetcher.directory()));
        QCOMPARE(QFileInfo(file).fileName(), QStringLiteral("b.txt"));
        QVERIFY(!QFileInfo(file).isWritable());
        QVERIFY(!QFileInfo::exists(fetcher.directory() + QStringLiteral("/1/a.txt")));
        // A second look takes nothing out again.
        QCOMPARE(take(fetcher, want(QStringLiteral("文件夹/深/b.txt"))), file);
        FetchRequest prepared = want(QStringLiteral("a.txt"));
        prepared.prepare = [](const QString &path) { return QVariant(contents(path)); };
        QSignalSpy fetched(&fetcher, &ItemFetcher::fetched);
        QVERIFY(!take(fetcher, prepared).isEmpty());
        QCOMPARE(fetched.last()[2].toByteArray(), QByteArray("alpha"));
    }
    QVERIFY(QDir(root_).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden));
}

void GuiPreviewTests::onlyTheLastRequestAnswers() {
    ItemFetcher fetcher(nullptr, root_);
    fetcher.setArchive(archive_);
    QSignalSpy fetched(&fetcher, &ItemFetcher::fetched);
    QSignalSpy failed(&fetcher, &ItemFetcher::failed);
    quint64 last = 0;
    for (const char *name : {"one.bin", "two.bin", "three.bin", "a.txt"}) {
        last = fetcher.fetch(want(QString::fromLatin1(name)));
    }
    QTRY_COMPARE_WITH_TIMEOUT(fetched.size(), 1, kWait);
    QTest::qWait(200);
    QCOMPARE(fetched.size(), 1);
    QCOMPARE(fetched[0][0].toULongLong(), last);
    QCOMPARE(contents(fetched[0][1].toString()), QByteArray("alpha"));

    QVERIFY(fetcher.fetch(want(QStringLiteral("two.bin"))) != 0);
    fetcher.cancel();
    QTest::qWait(500);
    QCOMPARE(fetched.size(), 1);
    QCOMPARE(failed.size(), 0);
    // And it still works.
    QVERIFY(!take(fetcher, want(QStringLiteral("two.bin"))).isEmpty());
}

void GuiPreviewTests::cacheStaysWithinItsLimit() {
    ItemFetcher fetcher(nullptr, root_, 2500); // two of the files, not three
    fetcher.setArchive(archive_);
    const QString one = take(fetcher, want(QStringLiteral("one.bin")));
    const QString two = take(fetcher, want(QStringLiteral("two.bin")));
    QCOMPARE(take(fetcher, want(QStringLiteral("one.bin"))), one); // used again: two is the oldest
    const QString three = take(fetcher, want(QStringLiteral("three.bin")));
    QVERIFY(QFileInfo::exists(one));
    QVERIFY(!QFileInfo::exists(two));
    QVERIFY(QFileInfo::exists(three));
}

void GuiPreviewTests::changingTheArchiveDropsFiles() {
    ItemFetcher fetcher(nullptr, root_);
    fetcher.setArchive(archive_);
    const QString file = take(fetcher, want(QStringLiteral("a.txt")));
    QVERIFY(QFileInfo::exists(file));
    fetcher.setArchive(archive_);
    QVERIFY(!QFileInfo::exists(file));
    QVERIFY(QFileInfo::exists(take(fetcher, want(QStringLiteral("a.txt")))));
    fetcher.setArchive({});
    QCOMPARE(fetcher.fetch(want(QStringLiteral("a.txt"))), quint64{0});
}

void GuiPreviewTests::openedFilesStay() {
    QString opened;
    {
        ItemFetcher fetcher(nullptr, root_, 10);
        fetcher.setArchive(archive_);
        opened = take(fetcher, want(QStringLiteral("one.bin"), true));
        (void)take(fetcher, want(QStringLiteral("two.bin")));
        (void)take(fetcher, want(QStringLiteral("three.bin")));
        fetcher.setArchive({});
        QVERIFY(QFileInfo::exists(opened));
    }
    // Another program may still be about to read it; nothing else is left.
    QVERIFY(QFileInfo::exists(opened));
    const QDir own = QFileInfo(opened).dir().filePath(QStringLiteral(".."));
    QCOMPARE(own.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(), 1);
    // The next start removes it.
    const ItemFetcher next(nullptr, root_);
    QVERIFY(!QFileInfo::exists(opened));
    QVERIFY(QDir(root_).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden));
}

void GuiPreviewTests::leftDirectoriesAreRemoved() {
    const auto in = [this](const char *path) { return root_ + QString::fromUtf8(path); };
    QVERIFY(putFile(in("/open-0123456789abcdef/1/left.txt"), "x"));
    QVERIFY(putFile(in("/open-00000000000000ff/1/in use.txt"), "x"));
    QVERIFY(putFile(in("/open-mine/not ours.txt"), "x"));
    QVERIFY(putFile(in("/list.txt"), "x"));
    // What a link in a left directory points to is not ours either, nor a link with such a name.
    const QString outside = temp_->filePath(QStringLiteral("outside"));
    QVERIFY(putFile(outside + QStringLiteral("/precious.txt"), "x"));
#ifdef Q_OS_WIN
    for (const QString &link : {in("/open-0123456789abcdef/2"), in("/open-aaaaaaaaaaaaaaaa")}) {
        QCOMPARE(
            QProcess::execute(QStringLiteral("cmd"),
                              {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"),
                               QDir::toNativeSeparators(link), QDir::toNativeSeparators(outside)}),
            0);
    }
#endif
    QLockFile running(in("/open-00000000000000ff.lock"));
    QVERIFY(running.tryLock(0));
    const ItemFetcher fetcher(nullptr, root_);
    QVERIFY(!QFileInfo::exists(in("/open-0123456789abcdef")));
    QVERIFY(QFileInfo::exists(in("/open-00000000000000ff/1/in use.txt")));
    QVERIFY(QFileInfo::exists(in("/open-mine/not ours.txt")));
    QVERIFY(QFileInfo::exists(in("/list.txt")));
    QVERIFY(QFileInfo::exists(outside + QStringLiteral("/precious.txt")));
}

void GuiPreviewTests::markOfTheWebIsPassedOn() {
#ifdef Q_OS_WIN
    const QString marked = temp_->filePath(QStringLiteral("marked.sarc"));
    QVERIFY(QFile::copy(archive_, marked));
    const QByteArray mark("[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=about:internet\r\n");
    fs::path stream = toFsPath(marked);
    stream += L":Zone.Identifier";
    {
        std::ofstream out(stream, std::ios::binary);
        out.write(mark.constData(), mark.size());
        QVERIFY(out.good());
    }
    const auto markOf = [](const QString &file) {
        fs::path path = toFsPath(file);
        path += L":Zone.Identifier";
        std::ifstream in(path, std::ios::binary);
        return QByteArray::fromStdString(std::string(std::istreambuf_iterator<char>(in), {}));
    };
    ItemFetcher fetcher(nullptr, root_);
    fetcher.setArchive(marked);
    const QString file = take(fetcher, want(QStringLiteral("a.txt")));
    QCOMPARE(contents(file), QByteArray("alpha"));
    QCOMPARE(markOf(file), mark);
    fetcher.setArchive(archive_);
    QCOMPARE(markOf(take(fetcher, want(QStringLiteral("a.txt")))), QByteArray());
#else
    QSKIP("Windows only");
#endif
}

void GuiPreviewTests::failuresAreReported() {
    ItemFetcher fetcher(nullptr, root_);
    fetcher.setArchive(archive_);
    QSignalSpy failed(&fetcher, &ItemFetcher::failed);
    QVERIFY(take(fetcher, want(QStringLiteral("not there.txt"))).isEmpty());
    QCOMPARE(failed.size(), 1);
    QVERIFY(!failed[0][1].toString().isEmpty());
    fetcher.setArchive(temp_->filePath(QStringLiteral("gone.sarc")));
    QVERIFY(take(fetcher, want(QStringLiteral("a.txt"))).isEmpty());
    QCOMPARE(failed.size(), 2);
    QVERIFY(QDir(fetcher.directory()).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot));

    // No place for the temporary directory: a file stands where it should be.
    const QString blocked = temp_->filePath(QStringLiteral("blocked"));
    QVERIFY(putFile(blocked, "x"));
    ItemFetcher nowhere(nullptr, blocked);
    nowhere.setArchive(archive_);
    QSignalSpy refused(&nowhere, &ItemFetcher::failed);
    QVERIFY(take(nowhere, want(QStringLiteral("a.txt"))).isEmpty());
    QCOMPARE(refused.size(), 1);
}

void GuiPreviewTests::kindsByName() {
    QCOMPARE(previewKind(QStringLiteral("a/b.JPG")), PreviewKind::image);
    QCOMPARE(previewKind(QStringLiteral("a.b/README")), PreviewKind::text);
    QCOMPARE(previewKind(QStringLiteral("x.log")), PreviewKind::text);
    for (const char *name : {"x.svg", "x.mp4", "x.pdf", "x.exe", "x.zip"}) {
        QCOMPARE(previewKind(QString::fromLatin1(name)), PreviewKind::none);
    }
}

void GuiPreviewTests::imagesAreReadWithinLimits() {
    const auto load = [this](const QByteArray &bytes) {
        const QString path = temp_->filePath(QStringLiteral("picture.png"));
        return putFile(path, bytes) ? loadPreview(path, PreviewKind::image) : Preview{};
    };
    const auto encoded = [](const QSize &size, const char *format) {
        QImage image(size, QImage::Format_RGB32);
        image.fill(Qt::red);
        QByteArray bytes;
        QBuffer buffer(&bytes);
        return buffer.open(QIODevice::WriteOnly) && image.save(&buffer, format) ? bytes
                                                                                : QByteArray();
    };
    QCOMPARE(load(encoded({40, 30}, "PNG")).image.size(), QSize(40, 30));
    // A large one comes smaller, in its proportions; the extension is not believed.
    const Preview large = load(encoded({3000, 1500}, "JPG"));
    QCOMPARE(large.problem, QString());
    QCOMPARE(large.image.size(), QSize(1024, 512));
    QVERIFY(!load(encoded({5000, 2}, "PNG")).image.isNull());

    const QByteArray png = encoded({400, 300}, "PNG");
    for (const QByteArray &bad :
         {QByteArray(), QByteArray("not an image"), png.first(40),
          QByteArray("<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'></svg>")}) {
        const Preview preview = load(bad);
        QVERIFY(preview.image.isNull());
        QVERIFY(!preview.problem.isEmpty());
    }
    // A few bytes that declare 60000 x 60000 pixels.
    QByteArray bomb = encoded({4, 4}, "PNG");
    const auto put32 = [&bomb](qsizetype at, quint32 value) {
        for (int i = 0; i < 4; ++i) {
            bomb[at + i] = static_cast<char>(value >> (24 - 8 * i));
        }
    };
    put32(16, 60000);
    put32(20, 60000);
    quint32 crc = 0xffffffffU; // of the header chunk: its type and 13 bytes
    for (const char c : bomb.mid(12, 17)) {
        crc ^= static_cast<unsigned char>(c);
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1U) != 0 ? 0xedb88320U : 0U);
        }
    }
    put32(29, ~crc);
    const Preview preview = load(bomb);
    QVERIFY(preview.image.isNull());
    QCOMPARE(preview.problem, QStringLiteral("图片太大，不在这里预览。"));
}

void GuiPreviewTests::textIsDecoded() {
    const auto load = [this](const QByteArray &bytes) {
        const QString path = temp_->filePath(QStringLiteral("t.txt"));
        return putFile(path, bytes) ? loadPreview(path, PreviewKind::text) : Preview{};
    };
    QCOMPARE(load("<b>中文</b>\n").text, QStringLiteral("<b>中文</b>\n"));
    QCOMPARE(load(QByteArray("\xff\xfe\x2d\x4e", 4)).text, QStringLiteral("中")); // UTF-16 LE
    QCOMPARE(load("\xef\xbb\xbfok").text, QStringLiteral("ok"));
    QVERIFY(!load("\xd6\xd0").text.isEmpty()); // no UTF-8: the system's own encoding
    QVERIFY(!load(QByteArray("a\0b", 3)).problem.isEmpty());
    QVERIFY(!load({}).problem.isEmpty());
    // Cut inside a character: no damage shown.
    const Preview cut = load("a" + QStringLiteral("中").repeated(30'000).toUtf8());
    QVERIFY(cut.textCut);
    QVERIFY(!cut.text.contains(QChar::ReplacementCharacter));
    QVERIFY(cut.text.size() > 20'000);
}

void GuiPreviewTests::paneAsksOnlyWhenItShould() {
    PreviewPane pane;
    pane.resize(PreviewPane::kWidth, 500);
    pane.show();
    QVERIFY(QTest::qWaitForWindowExposed(&pane));
    QSignalSpy wanted(&pane, &PreviewPane::contentWanted);
    QSignalSpy dropped(&pane, &PreviewPane::contentDropped);
    const auto item = [](const char *path, std::uint64_t bytes) {
        return PreviewPane::Item{QString::fromUtf8(path), QStringLiteral("1 B"), bytes, false};
    };
    const auto button = [&pane](const char *text) -> QPushButton * {
        for (QPushButton *b : pane.findChildren<QPushButton *>()) {
            if (b->text() == QString::fromUtf8(text)) {
                return b;
            }
        }
        return nullptr;
    };
    // Passing over files asks for none but the last.
    pane.showItem(item("a.txt", 10), {});
    pane.showItem(item("b.txt", 10), {});
    QTRY_COMPARE(wanted.size(), 1);
    QCOMPARE(wanted[0][0].toString(), QStringLiteral("b.txt"));
    pane.showItem(item("c.mp4", 10), {}); // no longer waiting for b
    QCOMPARE(dropped.size(), 1);
    QTest::qWait(300);
    QCOMPARE(wanted.size(), 1);

    // Much to decode, nothing without a click.
    pane.showItem(item("d.txt", PreviewPane::kAutoDecodeBytes + 1), {});
    QTest::qWait(300);
    QCOMPARE(wanted.size(), 1);
    QVERIFY(button("预览")->isVisible());
    button("预览")->click();
    QCOMPARE(wanted.size(), 2);

    // Not to be had at all.
    pane.showItem(item("e.txt", 1), QStringLiteral("先解压"));
    QTest::qWait(300);
    QCOMPARE(wanted.size(), 2);
    QVERIFY(!button("打开")->isVisible());

    // Hidden it asks for nothing, shown again it does.
    pane.hide();
    pane.showItem(item("f.txt", 1), {});
    QTest::qWait(300);
    QCOMPARE(wanted.size(), 2);
    pane.show();
    QTRY_COMPARE(wanted.size(), 3);
}

QTEST_MAIN(GuiPreviewTests)
#include "gui_preview_tests.moc"
