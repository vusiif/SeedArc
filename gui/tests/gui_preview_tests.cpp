// SPDX-License-Identifier: GPL-3.0-or-later
// Single files out of an archive (ItemFetcher) and what the preview makes of them.
#include "item_fetcher.hpp"
#include "preview_pane.hpp"
#include "take_out.hpp"
#include "test_support.hpp"
#include "thumbnail_loader.hpp"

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

#include <algorithm>
#include <array>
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
    void takeOutHonorsOutputLimit_data();
    void takeOutHonorsOutputLimit();
    void onlyTheLastRequestAnswers();
    void cacheStaysWithinItsLimit();
    void changingTheArchiveDropsFiles();
    void openedFilesStay();
    void leftDirectoriesAreRemoved();
    void markOfTheWebIsPassedOn();
    void otherFormatsGiveSingleFiles();
    void passwordsAreAskedFor();
    void failuresAreReported();

    void kindsByName();
    void imagesAreReadWithinLimits();
    void largePngSaysTooLargeNotDamaged();
    void textIsDecoded();
    void paneAsksOnlyWhenItShould();

    void imagesOfOneFrameGoTogether();
    void solidBlocksAreGuessed();
    void thumbnailsComeInBatches();
    void costlyThumbnailsWait();
    void thumbnailsStopWithTheFolder();
    void thumbnailsNeedThePassword();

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

void GuiPreviewTests::takeOutHonorsOutputLimit_data() {
    QTest::addColumn<bool>("foreign");
    QTest::newRow("sarc") << false;
    QTest::newRow("zip") << true;
}

void GuiPreviewTests::takeOutHonorsOutputLimit() {
    QFETCH(bool, foreign);
    const QByteArray expected = foreign ? QByteArray("hello\n") : QByteArray("alpha");
    const auto size = static_cast<std::uint64_t>(expected.size());
    const QString item = QStringLiteral("a.txt");
    TakeRequest request;
    request.archive = foreign ? QStringLiteral(SEEDARC_FOREIGN_FIXTURES_DIR "/tree.zip") : archive_;
    request.paths = {item};
    request.foreign = foreign;
    const auto progress = [](std::uint64_t, std::uint64_t) {};

    request.runtime.maxOutputBytes = size;
    const QString allowed = temp_->filePath(QStringLiteral("allowed"));
    std::stop_source allowStop;
    const Taken taken = takeOut(request, allowed, allowStop, progress);
    QVERIFY2(taken.problem.isEmpty(), qPrintable(taken.problem));
    QCOMPARE(taken.bytes, size);
    QCOMPARE(contents(QDir(allowed).filePath(item)), expected);

    request.runtime.maxOutputBytes = size - 1;
    const QString refused = temp_->filePath(QStringLiteral("refused"));
    std::stop_source refuseStop;
    const Taken rejection = takeOut(request, refused, refuseStop, progress);
    QVERIFY(!rejection.problem.isEmpty());
    QCOMPARE(rejection.bytes, std::uint64_t{0});
    QVERIFY(!QFileInfo::exists(refused));

    // The preview shows only the problem: the core's English goes into the details (REV-0101 L9).
    request.archive = temp_->filePath(QStringLiteral("gone"));
    std::stop_source goneStop;
    const Taken gone = takeOut(request, refused, goneStop, progress);
    QVERIFY(!gone.problem.isEmpty() && !gone.details.isEmpty());
    QVERIFY2(!gone.problem.contains(gone.details), qPrintable(gone.problem));
    QVERIFY2(
        std::ranges::none_of(gone.problem, [](QChar c) { return c.isLetter() && c < u'\x80'; }),
        qPrintable(gone.problem));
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

void GuiPreviewTests::otherFormatsGiveSingleFiles() {
    const QString fixtures = QStringLiteral(SEEDARC_FOREIGN_FIXTURES_DIR);
    ItemFetcher fetcher(nullptr, root_);
    for (const char *name : {"tree.zip", "tree.7z", "tree.rar", "tree.tar.gz", "vol.part1.rar"}) {
        fetcher.setArchive(fixtures + QLatin1Char('/') + QString::fromLatin1(name));
        for (const auto &[item, bytes] :
             {std::pair{"a.txt", QByteArray("hello\n")},
              std::pair{"é.txt", QByteArray("nfd name\n")},
              std::pair{"dir/子.txt", QByteArray("子\n").repeated(1000)}}) {
            FetchRequest request = want(QString::fromUtf8(item));
            request.foreign = true;
            const QString file = take(fetcher, request);
            QVERIFY2(contents(file) == bytes, name);
            QVERIFY(!QFileInfo(file).isWritable());
        }
    }
#ifdef Q_OS_WIN
    const QString marked = temp_->filePath(QStringLiteral("marked.zip"));
    QVERIFY(QFile::copy(fixtures + QStringLiteral("/tree.zip"), marked));
    const QByteArray mark("[ZoneTransfer]\r\nZoneId=3\r\n");
    fs::path stream = toFsPath(marked);
    stream += L":Zone.Identifier";
    {
        std::ofstream out(stream, std::ios::binary);
        out.write(mark.constData(), mark.size());
        QVERIFY(out.good());
    }
    fetcher.setArchive(marked);
    FetchRequest request = want(QStringLiteral("a.txt"));
    request.foreign = true;
    fs::path passed = toFsPath(take(fetcher, request));
    passed += L":Zone.Identifier";
    std::ifstream in(passed, std::ios::binary);
    QCOMPARE(QByteArray::fromStdString(std::string(std::istreambuf_iterator<char>(in), {})), mark);
#endif
}

void GuiPreviewTests::passwordsAreAskedFor() {
    using namespace seedarc::experimental;
    const QString archive =
        QStringLiteral(SEEDARC_FOREIGN_FIXTURES_DIR) + QStringLiteral("/enc-aes.zip");
    const auto listing = list_foreign_archive(toFsPath(archive));
    QVERIFY(listing && !listing->entries.empty());
    ItemFetcher fetcher(nullptr, root_);
    fetcher.setArchive(archive);
    QSignalSpy failed(&fetcher, &ItemFetcher::failed);
    FetchRequest request = want(QString::fromStdString(listing->entries.front().path));
    request.foreign = true;
    QVERIFY(take(fetcher, request).isEmpty());
    QCOMPARE(failed.last()[1].toString(), QString(QLatin1StringView(foreign_password_needed)));
    request.password = QStringLiteral("nope");
    QVERIFY(take(fetcher, request).isEmpty());
    QCOMPARE(failed.last()[1].toString(), QString(QLatin1StringView(foreign_wrong_password)));
    request.password = QStringLiteral("pw");
    QVERIFY(!take(fetcher, request).isEmpty());
    QCOMPARE(request.password, QStringLiteral("pw")); // the caller's own copy stays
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

namespace {

ThumbnailFile imageFile(const QString &path, std::size_t place, std::uint32_t frame,
                        std::uint64_t size = 100, std::uint64_t decode = 1'000,
                        std::uint32_t frames = 1) {
    return {path, place, size, frame, frames, decode};
}

QString png(QColor color, int side) {
    QImage image(side, side / 2, QImage::Format_RGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return QString::fromLatin1(bytes.toBase64());
}

// Pictures in an archive, and a loader for them that works below a directory of its own.
struct Pictures {
    explicit Pictures(const ScopedTempDir &temp) {
        const QString src = temp.filePath(QStringLiteral("pictures"));
        const auto put = [&src](const char *name, const QByteArray &bytes) {
            return putFile(src + QLatin1Char('/') + QString::fromUtf8(name), bytes);
        };
        const auto bytes = [](QColor c, int side) {
            return QByteArray::fromBase64(png(c, side).toLatin1());
        };
        ok = put("红.png", bytes(Qt::red, 600)) && put("green.png", bytes(Qt::green, 40)) &&
             put("sub/blue.png", bytes(Qt::blue, 600)) && put("broken.png", "no picture");
        request.archive = temp.filePath(QStringLiteral("pictures.sarc"));
        OperationRunner runner;
        OperationWaiter waiter(runner);
        ok = ok && runner.startPack(makePackReq(src, request.archive, QStringLiteral("fastest"))) &&
             waiter.wait();
        files = {imageFile(QStringLiteral("红.png"), 0, 0),
                 imageFile(QStringLiteral("green.png"), 1, 0),
                 imageFile(QStringLiteral("broken.png"), 2, 0),
                 imageFile(QStringLiteral("sub/blue.png"), 3, 1)};
    }

    bool ok = false;
    TakeRequest request;
    std::vector<ThumbnailFile> files; // as if the last one had a frame of its own
};

bool settles(const ThumbnailLoader &loader) {
    return QTest::qWaitFor([&]() { return !loader.isWorking(); }, kWait);
}

} // namespace

void GuiPreviewTests::imagesOfOneFrameGoTogether() {
    QVERIFY(groupThumbnails({}, false).empty());
    // Out of order, a split file over the frames 3 to 5, and an empty one.
    const std::vector<ThumbnailFile> files{
        imageFile(QStringLiteral("d"), 9, 5, 100, 70),
        imageFile(QStringLiteral("a"), 0, 0, 100, 50),
        imageFile(QStringLiteral("c"), 7, 3, 900, 210, 3),
        imageFile(QStringLiteral("empty"), 5, 1, 0, 0, 0),
        imageFile(QStringLiteral("b"), 1, 0, 100, 50),
    };
    const auto groups = groupThumbnails(files, false);
    QCOMPARE(groups.size(), std::size_t{2});
    QVERIFY((groups[0].files == std::vector<int>{1, 4}));
    QCOMPARE(groups[0].cost, std::uint64_t{50}); // the frame counts once
    QVERIFY((groups[1].files == std::vector<int>{2, 0}));
    QCOMPARE(groups[1].cost, std::uint64_t{280});
}

void GuiPreviewTests::solidBlocksAreGuessed() {
    constexpr std::uint64_t mib = std::uint64_t{1} << 20;
    const auto at = [](std::size_t place, std::uint64_t size, std::uint64_t decode) {
        return imageFile(QString::number(place), place, 0, size, decode);
    };
    // As a zip has them: each on its own, so a few at a time.
    std::vector<ThumbnailFile> alone;
    for (std::size_t i = 0; i < 10; ++i) {
        alone.push_back(at(i, 5 * mib, 5 * mib));
    }
    const auto few = groupThumbnails(alone, true);
    QCOMPARE(few.size(), std::size_t{4});
    QCOMPARE(few[0].files.size(), std::size_t{3});
    QCOMPARE(few[0].cost, 15 * mib);
    // Two solid blocks of a 7z, and a tar, of which everything is decoded each time.
    const auto blocks = groupThumbnails(
        {at(0, mib, 2 * mib), at(1, mib, 3 * mib), at(2, mib, 2 * mib), at(3, mib, 9 * mib)}, true);
    QCOMPARE(blocks.size(), std::size_t{2});
    QCOMPARE(blocks[0].cost, 3 * mib);
    QCOMPARE(blocks[1].cost, 9 * mib);
    QCOMPARE(groupThumbnails({at(0, mib, 90 * mib), at(1, mib, 90 * mib)}, true).size(),
             std::size_t{1});
}

void GuiPreviewTests::thumbnailsComeInBatches() {
    const Pictures pictures(*temp_);
    QVERIFY(pictures.ok);
    ItemFetcher fetcher(nullptr, root_);
    {
        ThumbnailLoader loader([&]() { return pictures.request; },
                               [&]() { return fetcher.newDirectory(); });
        QSignalSpy started(&loader, &ThumbnailLoader::started);
        QSignalSpy loaded(&loader, &ThumbnailLoader::loaded);
        loader.setSide(100);
        loader.setFolder(pictures.files, false);
        QVERIFY(!loader.isWorking()); // nobody looks yet
        loader.setVisible({QStringLiteral("green.png"), QStringLiteral("no image")});
        QVERIFY(settles(loader));
        // What shares the frame comes along, what is seen first.
        QCOMPARE(started.size(), 1);
        QCOMPARE(started[0][0].toStringList(),
                 (QStringList{QStringLiteral("green.png"), QStringLiteral("红.png"),
                              QStringLiteral("broken.png")}));
        QCOMPARE(loaded.size(), 2);
        const QImage *red = loader.image(QStringLiteral("红.png"));
        QVERIFY(red != nullptr);
        QCOMPARE(red->size(), QSize(100, 50));
        QCOMPARE(red->pixelColor(50, 25), QColor(Qt::red));
        QCOMPARE(loader.image(QStringLiteral("green.png"))->size(), QSize(40, 20)); // not enlarged
        QVERIFY(loader.image(QStringLiteral("broken.png")) == nullptr);

        // The frame is not decoded again, not even for the broken one.
        loader.setVisible({QStringLiteral("红.png"), QStringLiteral("broken.png")});
        loader.setFolder(pictures.files, false);
        QVERIFY(!loader.isWorking());
        loader.setVisible({QStringLiteral("broken.png"), QStringLiteral("sub/blue.png")});
        QVERIFY(settles(loader));
        QCOMPARE(started.size(), 2);
        QCOMPARE(started[1][0].toStringList(), QStringList{QStringLiteral("sub/blue.png")});
        QVERIFY(QDir(fetcher.directory()).isEmpty());

        // Another size: from the start.
        loader.setSide(50);
        QVERIFY(settles(loader));
        QCOMPARE(loader.image(QStringLiteral("sub/blue.png"))->size(), QSize(50, 25));

        // A file that is not there: icons, and no second try.
        loader.forgetArchive();
        QVERIFY(loader.image(QStringLiteral("sub/blue.png")) == nullptr);
        loader.setFolder({imageFile(QStringLiteral("gone.png"), 0, 0)}, false);
        loader.setVisible({QStringLiteral("gone.png")});
        QVERIFY(settles(loader));
        const qsizetype tries = started.size();
        loader.setVisible({QStringLiteral("gone.png")});
        QVERIFY(settles(loader));
        QCOMPARE(started.size(), tries);
    }
    QVERIFY(QDir(fetcher.directory()).isEmpty());
}

void GuiPreviewTests::costlyThumbnailsWait() {
    const Pictures pictures(*temp_);
    QVERIFY(pictures.ok);
    ItemFetcher fetcher(nullptr, root_);
    ThumbnailLoader loader([&]() { return pictures.request; },
                           [&]() { return fetcher.newDirectory(); });
    QSignalSpy started(&loader, &ThumbnailLoader::started);
    loader.setBudget(1'500); // each frame is 1,000
    loader.setFolder(pictures.files, false);
    const QStringList all{QStringLiteral("红.png"), QStringLiteral("sub/blue.png")};
    loader.setVisible(all);
    QVERIFY(settles(loader));
    QCOMPARE(started.size(), 1);
    QCOMPARE(loader.heldBack(), std::uint64_t{1'000});
    QVERIFY(loader.image(all[0]) != nullptr && loader.image(all[1]) == nullptr);
    loader.setVisible({all[0]}); // out of sight
    QCOMPARE(loader.heldBack(), std::uint64_t{0});
    loader.setVisible(all);
    loader.loadAnyway();
    QVERIFY(settles(loader));
    QCOMPARE(loader.heldBack(), std::uint64_t{0});
    QVERIFY(loader.image(all[1]) != nullptr);
}

void GuiPreviewTests::thumbnailsStopWithTheFolder() {
    const Pictures pictures(*temp_);
    QVERIFY(pictures.ok);
    ItemFetcher fetcher(nullptr, root_);
    bool busy = false;
    ThumbnailLoader loader([&]() { return busy ? TakeRequest{} : pictures.request; },
                           [&]() { return fetcher.newDirectory(); });
    QSignalSpy loaded(&loader, &ThumbnailLoader::loaded);
    loader.setFolder({pictures.files[0]}, false);
    loader.setVisible({pictures.files[0].path});
    QVERIFY(loader.isWorking());
    loader.setFolder({pictures.files[3]}, false);
    loader.setVisible({pictures.files[3].path});
    QVERIFY(settles(loader));
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded[0][0].toString(), pictures.files[3].path);
    QVERIFY(QDir(fetcher.directory()).isEmpty());

    // An operation runs: nothing starts, and what was stopped comes afterwards.
    loader.setFolder({pictures.files[1]}, false);
    loader.setVisible({pictures.files[1].path});
    busy = true;
    loader.pause();
    QVERIFY(settles(loader));
    QVERIFY(loader.image(pictures.files[1].path) == nullptr);
    busy = false;
    loader.resume();
    QVERIFY(settles(loader));
    QVERIFY(loader.image(pictures.files[1].path) != nullptr);
}

void GuiPreviewTests::thumbnailsNeedThePassword() {
    const Pictures pictures(*temp_);
    QVERIFY(pictures.ok);
    seedarc::experimental::ForeignCreateOptions options;
    options.format = {seedarc::experimental::ForeignFormat::seven_zip, std::nullopt};
    options.tier = "fastest";
    options.password = "pw";
    TakeRequest request;
    request.archive = temp_->filePath(QStringLiteral("locked.7z"));
    request.foreign = true;
    const std::array inputs{toFsPath(temp_->filePath(QStringLiteral("pictures/红.png")))};
    QVERIFY(
        seedarc::experimental::create_foreign_archive(inputs, toFsPath(request.archive), options)
            .has_value());
    ItemFetcher fetcher(nullptr, root_);
    ThumbnailLoader loader([&]() { return request; }, [&]() { return fetcher.newDirectory(); });
    QSignalSpy started(&loader, &ThumbnailLoader::started);
    const QStringList red{QStringLiteral("红.png")};
    loader.setFolder({imageFile(red[0], 0, 0)}, true);
    loader.setVisible(red);
    QVERIFY(settles(loader));
    loader.setVisible(red);
    QVERIFY(!loader.isWorking());
    QCOMPARE(started.size(), 1); // it does not go on trying
    request.password = QStringLiteral("pw");
    loader.resume();
    QVERIFY(settles(loader));
    QVERIFY(loader.image(red[0]) != nullptr);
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

void GuiPreviewTests::largePngSaysTooLargeNotDamaged() {
    const auto save = [this](const QString &name, const QSize &size, QImage::Format fmt,
                             const char *codec) {
        QImage image(size, fmt);
        image.fill(0);
        const QString path = temp_->filePath(name);
        return image.save(path, codec) ? path : QString();
    };
    const QString colorPng =
        save(QStringLiteral("color.png"), {8000, 9000}, QImage::Format_RGB32, "PNG");
    const QString grayPng =
        save(QStringLiteral("gray.png"), {8000, 9000}, QImage::Format_Grayscale8, "PNG");
    const QString okPng = save(QStringLiteral("ok.png"), {7000, 9000}, QImage::Format_RGB32, "PNG");
    const QString okJpg =
        save(QStringLiteral("ok.jpg"), {9000, 9000}, QImage::Format_Grayscale8, "JPG");
    QVERIFY(!colorPng.isEmpty() && !grayPng.isEmpty() && !okPng.isEmpty() && !okJpg.isEmpty());

    // REV-1227 M10: PNGs above Qt's 256 MB decode limit report "too large", not "damaged".
    const Preview color = loadPreview(colorPng, PreviewKind::image);
    QVERIFY(color.image.isNull());
    QCOMPARE(color.problem, QStringLiteral("图片太大，不在这里预览。"));

    const Preview gray = loadPreview(grayPng, PreviewKind::image);
    QVERIFY(gray.image.isNull());
    QCOMPARE(gray.problem, QStringLiteral("图片太大，不在这里预览。"));

    // 7000x9000 PNG and 9000x9000 JPG must still preview normally.
    const Preview okP = loadPreview(okPng, PreviewKind::image);
    QVERIFY2(!okP.image.isNull(), qPrintable(okP.problem));
    QCOMPARE(okP.problem, QString());

    const Preview okJ = loadPreview(okJpg, PreviewKind::image);
    QVERIFY2(!okJ.image.isNull(), qPrintable(okJ.problem));
    QCOMPARE(okJ.problem, QString());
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
    pane.showItem(item("a.txt", 10));
    pane.showItem(item("b.txt", 10));
    QTRY_COMPARE(wanted.size(), 1);
    QCOMPARE(wanted[0][0].toString(), QStringLiteral("b.txt"));
    pane.showItem(item("c.mp4", 10)); // no longer waiting for b
    QCOMPARE(dropped.size(), 1);
    QTest::qWait(300);
    QCOMPARE(wanted.size(), 1);

    // Much to decode, nothing without a click.
    pane.showItem(item("d.txt", PreviewPane::kAutoDecodeBytes + 1));
    QTest::qWait(300);
    QCOMPARE(wanted.size(), 1);
    QVERIFY(button("预览")->isVisible());
    button("预览")->click();
    QCOMPARE(wanted.size(), 2);

    // Hidden it asks for nothing, shown again it does.
    pane.hide();
    pane.showItem(item("f.txt", 1));
    QTest::qWait(300);
    QCOMPARE(wanted.size(), 2);
    pane.show();
    QTRY_COMPARE(wanted.size(), 3);
}

QTEST_MAIN(GuiPreviewTests)
#include "gui_preview_tests.moc"
