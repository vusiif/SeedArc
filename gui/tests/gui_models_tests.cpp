// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive_browser_model.hpp"
#include "compression_axis.hpp"
#include "item_fetcher.hpp"
#include "level_habit.hpp"
#include "pack_queue_model.hpp"
#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"
#include "size_estimator.hpp"
#include "space_map_layout.hpp"
#include "test_support.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QObject>
#include <QProcess>
#include <QSettings>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;

namespace {

using seedarc::ErrorCode;
using seedarc::experimental::append_tree;
using seedarc::experimental::ArchiveListing;
using seedarc::experimental::constrain_tier;
using seedarc::experimental::default_max_files;
using seedarc::experimental::describe_archive;
using seedarc::experimental::find_tier;
using seedarc::experimental::list_archive;
using seedarc::experimental::ListedFile;
using seedarc::experimental::max_archive_files;
using seedarc::experimental::pack_tree;
using seedarc::experimental::PackOptions;
using seedarc::experimental::ProgressPhase;
using seedarc::experimental::resolve_recipe;
using seedarc::experimental::tiers;
using seedarc::gui::AddPathsResult;
using seedarc::gui::AppSettings;
using seedarc::gui::ArchiveBrowserModel;
using seedarc::gui::ArchiveGenerationsModel;
using seedarc::gui::ArchiveSortProxyModel;
using seedarc::gui::CompressionConfig;
using seedarc::gui::CompressionResolution;
using seedarc::gui::defaultParallelJobs;
using seedarc::gui::errorTitle;
using seedarc::gui::formatBytes;
using seedarc::gui::formatBytesDetailed;
using seedarc::gui::formatCompactByteLimit;
using seedarc::gui::formatElapsedMs;
using seedarc::gui::formatSavedPercent;
using seedarc::gui::formatSeedHex;
using seedarc::gui::formatTimestampNs;
using seedarc::gui::fromArchivePath;
using seedarc::gui::fromFsPath;
using seedarc::gui::OperationKind;
using seedarc::gui::PackItemKind;
using seedarc::gui::PackQueueModel;
using seedarc::gui::parseByteSize;
using seedarc::gui::progressPhaseText;
using seedarc::gui::resolveCompressionConfig;
using seedarc::gui::RuntimeConfig;
using seedarc::gui::SettingsStore;
using seedarc::gui::tierDisplayName;
using seedarc::gui::toFsPath;
using namespace seedarc::gui::test_support;

} // namespace

class GuiModelsTests : public QObject {
    Q_OBJECT

  private slots:
    void levelStartsByFilesAndHabit();
    void levelHabitIsKept();
    void pathUtilsAndFormatters();
    void packQueueModelAsyncScanAndCoreRules();
    void packQueueModelCancelAndDestroyDuringScan();
    void settingsStorePersistenceAndBadIniSanitization();
    void archiveBrowserModelNavigationSortingAndBoundedSearch();
    void generationHistoryMatchesDescribeAndList();
    void recheckSettingAndDecodeBytesTooltip();
    void spaceMapFillsItsArea();
    void spaceMapPutsTheRestTogether();
    void spaceMapIsFastForLargeFolders();
    void largestOfAFolder();
    void axisPointsAreRecipesInOrder();
    void sizeEstimateNeverGrows();
    void smallFilesArePackedWhole();
    void sampleTellsTheSize();
    void sizeEstimatorAnswersOnlyTheLatest();
};

namespace {

using seedarc::gui::layoutSpaceMap;
using seedarc::gui::SpaceMapBox;

// Empty: the blocks fill `area`, none lies over another or outside.
QString layoutProblem(const std::vector<SpaceMapBox> &blocks, const QRectF &area) {
    constexpr double slack = 1e-6;
    double sum = 0;
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const QRectF &a = blocks[i].box;
        sum += a.width() * a.height();
        if (!(a.width() > 0) || !(a.height() > 0) || a.left() < area.left() - slack ||
            a.top() < area.top() - slack || a.right() > area.right() + slack ||
            a.bottom() > area.bottom() + slack) {
            return QStringLiteral("block %1 is outside or empty").arg(i);
        }
        for (std::size_t k = i + 1; k < blocks.size(); ++k) {
            const QRectF both = a.intersected(blocks[k].box);
            if (both.width() > slack && both.height() > slack) {
                return QStringLiteral("blocks %1 and %2 overlap").arg(i).arg(k);
            }
        }
    }
    const double whole = area.width() * area.height();
    return std::abs(sum - whole) > whole * 1e-6
               ? QStringLiteral("%1 of %2 covered").arg(sum).arg(whole)
               : QString();
}

int restBlocks(const std::vector<SpaceMapBox> &blocks) {
    return static_cast<int>(std::ranges::count(blocks, SpaceMapBox::kRest, &SpaceMapBox::item));
}

} // namespace

void GuiModelsTests::spaceMapFillsItsArea() {
    const QRectF area(7, 11, 900, 500);
    QVERIFY(layoutSpaceMap({}, area).empty());
    QVERIFY(layoutSpaceMap(std::vector<std::uint64_t>{1, 2}, QRectF(0, 0, 0, 50)).empty());

    const auto one = layoutSpaceMap(std::vector<std::uint64_t>{42}, area);
    QCOMPARE(one.size(), std::size_t{1});
    QCOMPARE(one[0].item, 0);
    QCOMPARE(one[0].box, area);

    // As large as the sizes; the item numbers are those of the caller.
    const std::vector<std::uint64_t> sizes{100, 600, 300};
    const auto three = layoutSpaceMap(sizes, area);
    QCOMPARE(layoutProblem(three, area), QString());
    QCOMPARE(three.size(), std::size_t{3});
    for (const SpaceMapBox &b : three) {
        const double share = b.box.width() * b.box.height() / (900.0 * 500.0);
        QVERIFY(std::abs(share - static_cast<double>(sizes[static_cast<std::size_t>(b.item)]) /
                                     1000.0) < 1e-9);
    }

    // Equal, steep, huge, narrow and tiny.
    const std::vector<std::uint64_t> equal(777, 5);
    std::vector<std::uint64_t> steep;
    std::vector<std::uint64_t> mixed;
    std::uint64_t state = 1;
    for (int i = 0; i < 1'000; ++i) {
        steep.push_back(std::uint64_t{1} << (i % 60));
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        mixed.push_back((state >> 33) % 100'000);
    }
    const std::vector<std::uint64_t> huge(5, ~std::uint64_t{0});
    for (const QRectF &in : {area, QRectF(0, 0, 3, 2'000), QRectF(0, 0, 1, 1)}) {
        for (const std::vector<std::uint64_t> &list : {equal, steep, mixed, huge}) {
            QCOMPARE(layoutProblem(layoutSpaceMap(list, in), in), QString());
        }
    }
}

void GuiModelsTests::spaceMapPutsTheRestTogether() {
    const QRectF area(0, 0, 1'000, 600);
    // Nothing there has a size: one block, for all of them.
    const auto none = layoutSpaceMap(std::vector<std::uint64_t>{0, 0, 0}, area);
    QCOMPARE(none.size(), std::size_t{1});
    QCOMPARE(none[0].item, SpaceMapBox::kRest);
    QCOMPARE(none[0].box, area);

    // An empty file is not lost: the block it is in can be seen and hit.
    const auto some = layoutSpaceMap(std::vector<std::uint64_t>{10, 0, 20}, area);
    QCOMPARE(layoutProblem(some, area), QString());
    QCOMPARE(some.size(), std::size_t{3});
    QCOMPARE(restBlocks(some), 1);
    for (const SpaceMapBox &b : some) {
        QVERIFY(b.item != 1);
        QVERIFY(std::min(b.box.width(), b.box.height()) >= 10);
    }

    // Too many, and too small ones.
    const std::vector<std::uint64_t> many(5'000, 1'000);
    const auto most = layoutSpaceMap(many, area);
    QCOMPARE(most.size(), seedarc::gui::kSpaceMapMost + 1);
    QCOMPARE(restBlocks(most), 1);
    QCOMPARE(layoutProblem(most, area), QString());
    const auto small = layoutSpaceMap(std::vector<std::uint64_t>{1'000'000'000, 1, 1}, area);
    QCOMPARE(small.size(), std::size_t{2});
    QCOMPARE(small[0].item, 0);
    QCOMPARE(small[1].item, SpaceMapBox::kRest);

    // Large enough, but only as a sliver along the edge: nobody could hit it.
    const auto sliver = layoutSpaceMap(std::vector<std::uint64_t>{995, 3, 2}, area);
    QCOMPARE(sliver.size(), std::size_t{2});
    QCOMPARE(sliver[1].item, SpaceMapBox::kRest);
    QVERIFY(std::min(sliver[1].box.width(), sliver[1].box.height()) >= 10);
    QCOMPARE(layoutProblem(sliver, area), QString());
}

void GuiModelsTests::spaceMapIsFastForLargeFolders() {
    std::vector<std::uint64_t> sizes;
    std::uint64_t state = 3;
    for (int i = 0; i < 100'000; ++i) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        sizes.push_back(state >> (20 + i % 30));
    }
    const QRectF area(0, 0, 1'600, 900);
    QElapsedTimer timer;
    timer.start();
    const auto blocks = layoutSpaceMap(sizes, area);
    const qint64 us = timer.nsecsElapsed() / 1'000;
    qInfo("100000 items: %lld us, %zu blocks", static_cast<long long>(us), blocks.size());
    QVERIFY(us < 1'000'000); // a few ms in Release; this only finds a wrong order of growth
    QCOMPARE(layoutProblem(blocks, area), QString());
}

void GuiModelsTests::largestOfAFolder() {
    ArchiveListing listing;
    const auto file = [&listing](const char *path, std::uint64_t size) {
        ListedFile f;
        f.path = path;
        f.size = size;
        listing.files.push_back(f);
    };
    file("a/small", 1);
    file("a/deep/one", 40);
    file("a/deep/two", 60);
    file("a/large", 70);
    file("b", 5);
    ArchiveBrowserModel model;
    model.setListing(std::move(listing));
    int a = -1;
    int b = -1;
    for (int row = 0; row < model.rowCount(); ++row) {
        (model.isDirectoryAt(row) ? a : b) = row;
    }
    QCOMPARE(model.sizeAt(a), std::uint64_t{171});
    QCOMPARE(model.filesBelow(a), std::uint64_t{4});
    QCOMPARE(model.sizeAt(b), std::uint64_t{5});
    QCOMPARE(model.filesBelow(b), std::uint64_t{0});
    QVERIFY(model.largestIn(b, 9).empty());
    QVERIFY(model.largestIn(99, 9).empty());
    const auto all = model.largestIn(a, 9);
    QCOMPARE(all.size(), std::size_t{3});
    QCOMPARE(all[0].name, QStringLiteral("deep"));
    QVERIFY(all[0].folder);
    QCOMPARE(all[0].bytes, std::uint64_t{100});
    QCOMPARE(all[1].name, QStringLiteral("large"));
    QVERIFY(!all[1].folder);
    QCOMPARE(all[2].name, QStringLiteral("small"));
    QCOMPARE(model.largestIn(a, 1).size(), std::size_t{1});
}

void GuiModelsTests::pathUtilsAndFormatters() {
    // formatTimestampNs (epoch, positive, sub-second, pre-1970)
    QCOMPARE(formatTimestampNs(0LL), QStringLiteral("1970-01-01 00:00:00"));
    QCOMPARE(formatTimestampNs(1577934245000000000LL), QStringLiteral("2020-01-02 03:04:05"));
    QCOMPARE(formatTimestampNs(-100LL), QStringLiteral("1969-12-31 23:59:59"));
    QCOMPARE(formatTimestampNs(-1'000'000'100LL), QStringLiteral("1969-12-31 23:59:58"));
    QCOMPARE(formatTimestampNs(-631'152'000'000'000'000LL), QStringLiteral("1950-01-01 00:00:00"));

    // formatBytes & formatBytesDetailed
    QCOMPARE(formatBytes(0), QStringLiteral("0 B"));
    QCOMPARE(formatBytes(1024), QStringLiteral("1.00 KiB"));
    QCOMPARE(formatBytes(1536), QStringLiteral("1.50 KiB"));
    QCOMPARE(formatBytes(1024ULL * 1024ULL), QStringLiteral("1.00 MiB"));
    QCOMPARE(formatBytes(1024ULL * 1024ULL * 1024ULL), QStringLiteral("1.00 GiB"));
    QCOMPARE(formatBytesDetailed(1024), QStringLiteral("1.00 KiB (1024 B)"));

    // formatSeedHex
    QCOMPARE(formatSeedHex(0x0u), QStringLiteral("0x00000000"));
    QCOMPARE(formatSeedHex(0xdeadbeefu), QStringLiteral("0xdeadbeef"));

    // parseByteSize & formatCompactByteLimit & formatElapsedMs
    QCOMPARE(*parseByteSize(QStringLiteral("512 MiB")), std::uint64_t{512} << 20);
    QCOMPARE(*parseByteSize(QStringLiteral("  1.5 KiB  ")), std::uint64_t{1536});
    QCOMPARE(*parseByteSize(QStringLiteral("2gb")), std::uint64_t{2'000'000'000});
    QVERIFY(!parseByteSize(QStringLiteral("-10 MiB")).has_value());
    QVERIFY(!parseByteSize(QStringLiteral("1.5 B")).has_value());
    QVERIFY(!parseByteSize(QStringLiteral("999999999999 TiB")).has_value());
    QCOMPARE(formatCompactByteLimit(std::uint64_t{2} << 30), QStringLiteral("2 GiB"));
    QCOMPARE(formatElapsedMs(-500), QStringLiteral("00:00"));
    QCOMPARE(formatElapsedMs(65000), QStringLiteral("01:05"));
    QCOMPARE(formatElapsedMs(3725000), QStringLiteral("1:02:05"));

    // errorTitle distinctness
    const std::vector<ErrorCode> allCodes{
        ErrorCode::invalid_argument,    ErrorCode::arithmetic_overflow,
        ErrorCode::not_implemented,     ErrorCode::malformed_archive,
        ErrorCode::unsupported_feature, ErrorCode::resource_limit,
        ErrorCode::unsafe_path,         ErrorCode::io_error,
        ErrorCode::output_conflict,     ErrorCode::integrity_error,
        ErrorCode::cancelled,
    };
    std::set<QString> seenTitles;
    for (ErrorCode code : allCodes) {
        const QString title = errorTitle(code);
        QVERIFY(!title.isEmpty());
        QVERIFY(seenTitles.insert(title).second);
    }

    // Damage in plain words; what is said already, and every other kind of error, stays.
    using seedarc::gui::archiveProblem;
    const QString core = QStringLiteral("solid archive: too short");
    const auto opening = archiveProblem(ErrorCode::malformed_archive, core, true, false);
    QCOMPARE(opening, QStringLiteral("这个文件不是压缩包，或者已经损坏。"));
    const auto reading = archiveProblem(ErrorCode::integrity_error, core, false, false);
    QVERIFY(reading && !reading->contains(core) && !reading->contains(QStringLiteral("密码")));
    const auto locked = archiveProblem(ErrorCode::integrity_error, core, false, true);
    QVERIFY(locked && locked->contains(QStringLiteral("密码")));
    QVERIFY(archiveProblem(ErrorCode::unsupported_feature, core, true, false).has_value());
    QVERIFY(!archiveProblem(ErrorCode::io_error, core, true, false));
    QVERIFY(!archiveProblem(ErrorCode::invalid_argument, core, true, true));
    QVERIFY(!archiveProblem(ErrorCode::unsupported_feature, QStringLiteral("这种情况还做不了。"),
                            false, false));

    QCOMPARE(progressPhaseText(ProgressPhase::decoding, OperationKind::Verify),
             QStringLiteral("校验中…"));
    QCOMPARE(progressPhaseText(ProgressPhase::decoding, OperationKind::Extract),
             QStringLiteral("解压中…"));

    for (const auto &tier : tiers()) {
        QVERIFY(tierDisplayName(tier.name).contains(fromArchivePath(tier.name)));
    }
    // Space saved, not the remaining fraction; growth is called out.
    QCOMPARE(formatSavedPercent(25, 100), QStringLiteral("75.0%"));
    QCOMPARE(formatSavedPercent(110, 100), QStringLiteral("反增 10.0%"));
    QCOMPARE(formatSavedPercent(0, 0), QStringLiteral("—"));
    // UTC stays the default for formatTimestampNs; local time is opt-in.
    QCOMPARE(formatTimestampNs(0LL, true), formatTimestampNs(0LL));
    const QString chinesePath = QStringLiteral("C:/测试目录/子文件夹/你好世界_Grüße_種.sarc");
    QCOMPARE(fromFsPath(toFsPath(chinesePath)), chinesePath);
    QVERIFY(defaultParallelJobs() >= 1 && defaultParallelJobs() <= 8);
}

void GuiModelsTests::packQueueModelAsyncScanAndCoreRules() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    const QString dirOne = temp.filePath(QStringLiteral("队列目录"));
    QVERIFY(writeBytes(toFsPath(dirOne) / "a.bin", std::vector<std::uint8_t>(100, 0x11)));
    QVERIFY(writeBytes(toFsPath(dirOne) / "sub/b.bin", std::vector<std::uint8_t>(250, 0x22)));

    const QString standaloneFile = temp.filePath(QStringLiteral("extra/独立文档.txt"));
    QVERIFY(writeBytes(toFsPath(standaloneFile), std::vector<std::uint8_t>(512, 0x33)));

    const QString reportUpper = temp.filePath(QStringLiteral("folder_one/Report.txt"));
    const QString reportLower = temp.filePath(QStringLiteral("folder_two/report.txt"));
    QVERIFY(writeBytes(toFsPath(reportUpper), std::vector<std::uint8_t>(64, 0x44)));
    QVERIFY(writeBytes(toFsPath(reportLower), std::vector<std::uint8_t>(128, 0x55)));

    // Simple Case Folding check: "straße.txt" vs "strasse.txt" must NOT falsely collide (R2).
    const QString sharpS = temp.filePath(QStringLiteral("german_a/straße.txt"));
    const QString doubleS = temp.filePath(QStringLiteral("german_b/strasse.txt"));
    QVERIFY(writeBytes(toFsPath(sharpS), std::vector<std::uint8_t>(16, 0x66)));
    QVERIFY(writeBytes(toFsPath(doubleS), std::vector<std::uint8_t>(16, 0x77)));

    PackQueueModel model;
    QSignalSpy spy(&model, &PackQueueModel::queueChanged);
    QVERIFY(spy.isValid());

    // 1. Adding a directory inserts placeholder immediately and finishes async scan cleanly.
    QCOMPARE(model.addPaths(QStringList{dirOne}), 1);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.items()[0].archivePathPreview, QStringLiteral("(目录内容作为归档根)"));
    QTRY_VERIFY_WITH_TIMEOUT(!model.isScanning(), 10000);
    QCOMPARE(model.items()[0].fileCount, std::uint64_t{2});
    QCOMPARE(model.totalSizeBytes(), std::uint64_t{350});
    QCOMPARE(model.suggestedArchiveName(), QStringLiteral("队列目录.sarc"));

    // 2. Adding sharp-s & double-s must NOT trigger false collision.
    QCOMPARE(model.addPaths(QStringList{sharpS, doubleS}), 2);
    QVERIFY(!model.hasCollisions());

    // 3. Adding standalone + Windows extended-length prefix deduplication (R11)
    QCOMPARE(model.addPaths(QStringList{standaloneFile}), 1);
    QVERIFY(!model.hasCollisions());
#ifdef _WIN32
    {
        const QString nativeStandalone = QDir::toNativeSeparators(standaloneFile);
        if (nativeStandalone.size() >= 3 && nativeStandalone[1] == QLatin1Char(':') &&
            nativeStandalone[2] == QLatin1Char('\\')) {
            const QString extendedStandalone = QStringLiteral("\\\\?\\") + nativeStandalone;
            const AddPathsResult extDup = model.addPathsDetailed(QStringList{extendedStandalone});
            QCOMPARE(extDup.added, 0);
            QCOMPARE(extDup.skippedDuplicates, 1);
            QVERIFY(!model.hasCollisions());
        }
    }
#endif

    // 4. Adding case-colliding Report.txt / report.txt marks inline "[冲突]" badge.
    QCOMPARE(model.addPaths(QStringList{reportUpper, reportLower}), 2);
    QVERIFY(model.hasCollisions());
    const int reportRow = 4;
    QVERIFY(model.items()[static_cast<std::size_t>(reportRow)].hasNameCollision);
    QVERIFY(model.data(model.index(reportRow, PackQueueModel::ColumnArchivePath), Qt::DisplayRole)
                .toString()
                .startsWith(QStringLiteral("[冲突] ")));
    QVERIFY(model
                .data(model.index(reportRow, PackQueueModel::ColumnArchivePath),
                      PackQueueModel::RoleHasCollision)
                .toBool());

    // 5. Duplicate & missing path reporting via addPathsDetailed
    const AddPathsResult dupRes = model.addPathsDetailed(
        QStringList{standaloneFile, temp.filePath(QStringLiteral("missing_file.txt"))});
    QCOMPARE(dupRes.added, 0);
    QCOMPARE(dupRes.skippedDuplicates, 1);
    QCOMPARE(dupRes.skippedMissingOrUnsupported, 1);

    // 6. Remove colliding row resolves collision cleanly
    model.removeRowsByIndices(QList<int>{5});
    QVERIFY(!model.hasCollisions());

#ifdef _WIN32
    // 7. Windows NTFS junction (reparse point) must be rejected and reported as
    //    skippedReparseOrSymlink (capture stdout/stderr to avoid garbled OEM output).
    const QString junctionPath = temp.filePath(QStringLiteral("junction_dir"));
    QProcess mklinkProc;
    mklinkProc.setProcessChannelMode(QProcess::MergedChannels);
    mklinkProc.start(QStringLiteral("cmd.exe"),
                     QStringList{QStringLiteral("/c"), QStringLiteral("mklink"),
                                 QStringLiteral("/J"), QDir::toNativeSeparators(junctionPath),
                                 QDir::toNativeSeparators(dirOne)});
    const bool mklinkDone = mklinkProc.waitForFinished(10000);
    const bool mklinkOk =
        mklinkDone && mklinkProc.exitStatus() == QProcess::NormalExit && mklinkProc.exitCode() == 0;
    if (!mklinkOk) {
        model.clear();
        QSKIP("Skipping NTFS junction rejection check: mklink /J unavailable in this environment");
    }
    const AddPathsResult jRes = model.addPathsDetailed(QStringList{junctionPath});
    QCOMPARE(jRes.added, 0);
    QCOMPARE(jRes.skippedReparseOrSymlink, 1);
    // Clean up junction before temp teardown (suppress stdout/stderr).
    QProcess rmdirProc;
    rmdirProc.setProcessChannelMode(QProcess::MergedChannels);
    rmdirProc.start(QStringLiteral("cmd.exe"),
                    QStringList{QStringLiteral("/c"), QStringLiteral("rmdir"),
                                QDir::toNativeSeparators(junctionPath)});
    (void)rmdirProc.waitForFinished(10000);
#endif

    model.clear();
    QCOMPARE(model.rowCount(), 0);
    QCOMPARE(model.totalSizeBytes(), std::uint64_t{0});
}

void GuiModelsTests::packQueueModelCancelAndDestroyDuringScan() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    const QString busyDir = temp.filePath(QStringLiteral("scan_cancel_dir"));
    for (int i = 0; i < 400; ++i) {
        QVERIFY(writeBytes(toFsPath(busyDir) / ("sub_" + std::to_string(i % 20)) /
                               ("f_" + std::to_string(i) + ".bin"),
                           std::vector<std::uint8_t>(64, 0xAB)));
    }

    // Remove and clear while scanning is queued/running, drain queued events, then destroy cleanly
    auto model = std::make_unique<PackQueueModel>();
    QCOMPARE(model->addPaths(QStringList{busyDir}), 1);
    QVERIFY(model->isScanning());
    model->clear();
    QVERIFY(!model->isScanning());
    QCOMPARE(model->rowCount(), 0);

    // Pump event loop to ensure no stale queued scan completion mutates the cleared model.
    QCoreApplication::processEvents();
    QTest::qWait(50);
    QCoreApplication::processEvents();
    QVERIFY(!model->isScanning());
    QCOMPARE(model->rowCount(), 0);
    QCOMPARE(model->totalSizeBytes(), std::uint64_t{0});

    QCOMPARE(model->addPaths(QStringList{busyDir}), 1);
    QVERIFY(model->isScanning());
    model.reset(); // destructor must cancel and join scanThread_ without hanging
}

void GuiModelsTests::settingsStorePersistenceAndBadIniSanitization() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    const QString iniPath = temp.filePath(QStringLiteral("settings.ini"));
    const SettingsStore store(iniPath);
    const AppSettings defaults = SettingsStore::factoryDefaults();
    QVERIFY(store.load() == defaults);

    // 1. Round-trip valid custom settings
    AppSettings custom;
    custom.appearance.darkMode = false;
    custom.appearance.fileView = seedarc::gui::FileView::Map;
    custom.appearance.utcTimes = true; // round-trips with the rest (AppSettings ==)
    custom.compression.tierName = QStringLiteral("faster");
    custom.compression.exactTimes = true;
    custom.compression.fastDecode = true;
    custom.compression.maxExtractBytes = std::uint64_t{64} << 20;
    custom.compression.maxDecodeMemory = std::uint64_t{256} << 20;
    custom.compression.maxPackMemory = std::uint64_t{1} << 30;
    custom.runtime.packJobs = 4u;
    custom.runtime.extractJobs = std::size_t{2};
    custom.runtime.memoryBudgetBytes = std::uint64_t{2} << 30;
    custom.runtime.maxFiles = 50'000;
    custom.runtime.maxOutputBytes = std::uint64_t{512} << 20;
    {
        // Of version 1.0's window: no longer read, and not taken away either.
        QSettings old(iniPath, QSettings::IniFormat);
        old.setValue(QStringLiteral("appearance/paletteId"), QStringLiteral("pine"));
    }
    store.save(custom);
    QVERIFY(SettingsStore(iniPath).load() == custom);
    QCOMPARE(QSettings(iniPath, QSettings::IniFormat)
                 .value(QStringLiteral("appearance/paletteId"))
                 .toString(),
             QStringLiteral("pine"));

    // 2. Untrusted / corrupted INI values (R10): zero byte limits, oversized recipe, garbage bools
    {
        QSettings rawIni(iniPath, QSettings::IniFormat);
        rawIni.setValue(QStringLiteral("appearance/paletteId"), QStringLiteral("nonexistent"));
        rawIni.setValue(QStringLiteral("appearance/darkMode"), QStringLiteral("maybe"));
        rawIni.setValue(QStringLiteral("compression/tierName"), QStringLiteral("invalid_tier"));
        rawIni.setValue(QStringLiteral("compression/customRecipeOrSeed"),
                        QString(500, QLatin1Char('A')));
        rawIni.setValue(QStringLiteral("compression/exactTimes"), QStringLiteral("not_a_bool"));
        rawIni.setValue(QStringLiteral("compression/fastDecode"), QStringLiteral("2"));
        rawIni.setValue(QStringLiteral("compression/maxExtractBytes"), 0);
        rawIni.setValue(QStringLiteral("compression/maxDecodeMemory"), 0);
        rawIni.setValue(QStringLiteral("compression/maxPackMemory"), 0);
        rawIni.setValue(QStringLiteral("runtime/packJobs"), 99);
        rawIni.setValue(QStringLiteral("runtime/extractJobs"), 0);
        rawIni.setValue(QStringLiteral("runtime/memoryBudgetBytes"), 0);
        rawIni.setValue(QStringLiteral("runtime/maxOutputBytes"), 0);
        rawIni.setValue(QStringLiteral("runtime/maxFiles"),
                        QVariant::fromValue(static_cast<qulonglong>(max_archive_files + 1000)));
        rawIni.sync();
    }

    const AppSettings sanitized = SettingsStore(iniPath).load();
    QCOMPARE(sanitized.appearance.darkMode, defaults.appearance.darkMode);
    QCOMPARE(sanitized.compression.tierName, QStringLiteral("medium"));
    QVERIFY(sanitized.compression.customRecipeOrSeed.isEmpty());
    QCOMPARE(sanitized.compression.exactTimes, defaults.compression.exactTimes);
    QCOMPARE(sanitized.compression.fastDecode, defaults.compression.fastDecode);
    QVERIFY(!sanitized.compression.maxExtractBytes.has_value());
    QVERIFY(!sanitized.compression.maxDecodeMemory.has_value());
    QVERIFY(!sanitized.compression.maxPackMemory.has_value());
    QCOMPARE(*sanitized.runtime.packJobs, 16u);
    QCOMPARE(*sanitized.runtime.extractJobs, std::size_t{1});
    QVERIFY(!sanitized.runtime.memoryBudgetBytes.has_value());
    QVERIFY(!sanitized.runtime.maxOutputBytes.has_value());
    QCOMPARE(sanitized.runtime.maxFiles, max_archive_files);

    // 2b. R10: Tampered short invalid customRecipeOrSeed & bad recent/archives entries
    {
        QSettings rawIni(iniPath, QSettings::IniFormat);
        rawIni.setValue(QStringLiteral("compression/customRecipeOrSeed"),
                        QStringLiteral("not_a_valid_recipe_or_seed"));
        const QString validRecent = temp.filePath(QStringLiteral("good_recent.sarc"));
        const QString ctrlRecent = QStringLiteral("C:/bad\x01path.sarc");
        const QString delRecent = QStringLiteral("C:/bad\x7fpath.sarc");
        const QString overlongRecent = QString(4097, QLatin1Char('x')) + QStringLiteral(".sarc");
        rawIni.setValue(QStringLiteral("recent/archives"),
                        QStringList{ctrlRecent, validRecent, delRecent, overlongRecent});
        rawIni.sync();

        const SettingsStore checkStore(iniPath);
        QVERIFY(checkStore.load().compression.customRecipeOrSeed.isEmpty());
        const QStringList loadedRecents = checkStore.loadRecentArchives();
        QCOMPARE(loadedRecents.size(), 1);
        QCOMPARE(loadedRecents.first(), QDir::toNativeSeparators(validRecent));

        // recordRecentArchive also rejects control chars and overlong (>4096) entries.
        QCOMPARE(checkStore.recordRecentArchive(ctrlRecent).size(), 1);
        QCOMPARE(checkStore.recordRecentArchive(overlongRecent).size(), 1);
        QCOMPARE(checkStore.loadRecentArchives(), loadedRecents);
    }

    // 3. resolveCompressionConfig valid & invalid cases
    {
        CompressionConfig cfg;
        cfg.tierName = QStringLiteral("medium");
        cfg.fastDecode = true;
        cfg.maxExtractBytes = std::uint64_t{16} << 20;
        const CompressionResolution res = resolveCompressionConfig(cfg);
        const auto coreTier = find_tier("medium");
        QVERIFY(coreTier.has_value());
        const auto direct = constrain_tier(*coreTier, cfg.toConstraints());
        QVERIFY(direct.has_value());
        const auto directResolved = seedarc::experimental::resolve_recipe(direct->recipe);
        QVERIFY(directResolved.has_value());
        QVERIFY(res.valid);
        QCOMPARE(res.effectiveRecipe, fromArchivePath(directResolved->recipe));
        QVERIFY(res.canonicalSeed.has_value());
        QCOMPARE(*res.canonicalSeed, directResolved->recipe_seed);
    }
    {
        CompressionConfig seedCfg;
        seedCfg.customRecipeOrSeed = QStringLiteral("0x00000000");
        const CompressionResolution res = resolveCompressionConfig(seedCfg);
        QVERIFY(res.valid);
        QVERIFY(res.canonicalSeed.has_value());
        QCOMPARE(*res.canonicalSeed, std::uint32_t{0});
        QVERIFY(res.givenSeed.has_value());
        QCOMPARE(*res.givenSeed, std::uint32_t{0});
    }
    {
        // Optional 0x prefix and case-insensitive hex support
        QCOMPARE(seedarc::gui::normalizeSeedOrRecipeInput(QStringLiteral("0")),
                 QStringLiteral("0x0"));
        QCOMPARE(seedarc::gui::normalizeSeedOrRecipeInput(QStringLiteral("23F95")),
                 QStringLiteral("0x23f95"));
        QCOMPARE(seedarc::gui::normalizeSeedOrRecipeInput(QStringLiteral("0XFFFFFFFF")),
                 QStringLiteral("0xffffffff"));
        QCOMPARE(seedarc::gui::normalizeSeedOrRecipeInput(
                     QStringLiteral("solid/zstd-3/g1-r0/frame-32MiB/dedup")),
                 QStringLiteral("solid/zstd-3/g1-r0/frame-32MiB/dedup"));

        CompressionConfig bareSeedCfg;
        bareSeedCfg.customRecipeOrSeed = QStringLiteral("00023F95");
        const CompressionResolution bareRes = resolveCompressionConfig(bareSeedCfg);
        QVERIFY(bareRes.valid);
        QVERIFY(bareRes.givenSeed.has_value());
        QCOMPARE(*bareRes.givenSeed, std::uint32_t{0x00023f95U});

        CompressionConfig bareNonCanonicalCfg;
        bareNonCanonicalCfg.customRecipeOrSeed = QStringLiteral("FFFFFFFF");
        const CompressionResolution bareNonCanon = resolveCompressionConfig(bareNonCanonicalCfg);
        QVERIFY(bareNonCanon.valid);
        QVERIFY(bareNonCanon.givenSeed.has_value());
        QCOMPARE(*bareNonCanon.givenSeed, std::uint32_t{0xffffffffU});
        QVERIFY(bareNonCanon.canonicalSeed.has_value());
        QVERIFY(*bareNonCanon.canonicalSeed != *bareNonCanon.givenSeed);

        CompressionConfig tooLongHex;
        tooLongHex.customRecipeOrSeed = QStringLiteral("123456789");
        QVERIFY(!resolveCompressionConfig(tooLongHex).valid);
    }
    {
        CompressionConfig nonCanonicalCfg;
        nonCanonicalCfg.customRecipeOrSeed = QStringLiteral("0xffffffff");
        const CompressionResolution res = resolveCompressionConfig(nonCanonicalCfg);
        QVERIFY(res.valid);
        QVERIFY(res.givenSeed.has_value());
        QCOMPARE(*res.givenSeed, std::uint32_t{0xffffffffU});
        QVERIFY(res.canonicalSeed.has_value());
        QVERIFY(*res.canonicalSeed != *res.givenSeed);
    }
    {
        CompressionConfig badCfg;
        badCfg.customRecipeOrSeed = QStringLiteral("0xZZZ");
        QVERIFY(!resolveCompressionConfig(badCfg).valid);
    }

    // 4. Recent archives persistence (dedup + cap at 6 + clear)
    for (int i = 0; i < 8; ++i) {
        (void)store.recordRecentArchive(temp.filePath(QStringLiteral("arc_%1.sarc").arg(i)));
    }
    const QStringList recents = store.loadRecentArchives();
    QCOMPARE(recents.size(), 6);
    QVERIFY(recents.first().endsWith(QStringLiteral("arc_7.sarc")));
    (void)store.recordRecentArchive(temp.filePath(QStringLiteral("arc_5.sarc")));
    QCOMPARE(store.loadRecentArchives().size(), 6);
    QVERIFY(store.loadRecentArchives().first().endsWith(QStringLiteral("arc_5.sarc")));
    store.clearRecentArchives();
    QVERIFY(store.loadRecentArchives().isEmpty());

    store.resetToFactory();
    QVERIFY(SettingsStore(iniPath).load() == defaults);
}

void GuiModelsTests::archiveBrowserModelNavigationSortingAndBoundedSearch() {
    ArchiveBrowserModel model;
    ArchiveSortProxyModel proxy;
    proxy.setSourceModel(&model);

    ArchiveListing listing;
    ListedFile rootFile;
    rootFile.path = "readme.txt";
    rootFile.size = 128;
    rootFile.modified = 1'700'000'000'000'000'000LL;
    rootFile.generation = 0;
    rootFile.frames = 1;
    listing.files.push_back(rootFile);

    ListedFile nestedA;
    nestedA.path = "docs/guide/intro.md";
    nestedA.size = 1024;
    nestedA.modified = 1'700'000'100'000'000'000LL;
    nestedA.generation = 0;
    nestedA.frames = 1;
    nestedA.decode_bytes = 512ULL << 20;
    listing.files.push_back(nestedA);

    ListedFile nestedB;
    nestedB.path = "docs/notes.txt";
    nestedB.size = 256;
    nestedB.modified = 1'700'000'200'000'000'000LL;
    nestedB.generation = 1;
    nestedB.frames = 2;
    nestedB.alias = true;
    listing.files.push_back(nestedB);

    ListedFile nestedCjk1;
    nestedCjk1.path = "中文文档/说明手册.txt";
    nestedCjk1.size = 512;
    nestedCjk1.modified = 1'700'000'300'000'000'000LL;
    nestedCjk1.generation = 2;
    nestedCjk1.frames = 3;
    listing.files.push_back(nestedCjk1);

    ListedFile nestedCjk2;
    nestedCjk2.path = "中文文档/数据报表.bin";
    nestedCjk2.size = 2048;
    nestedCjk2.modified = 1'700'000'050'000'000'000LL;
    nestedCjk2.generation = 1;
    nestedCjk2.frames = 1;
    listing.files.push_back(nestedCjk2);

    listing.empty_directories.push_back("empty_root");
    listing.empty_directories.push_back("docs/empty_sub");
    model.setListing(std::move(listing));

    // Root: 3 folders + 1 file, folders stay above files in BOTH asc & desc sort orders!
    QCOMPARE(model.folderCount(), 3);
    QCOMPARE(model.fileCount(), 1);
    proxy.sort(ArchiveBrowserModel::ColumnName, Qt::AscendingOrder);
    QVERIFY(proxy.index(0, 0).data(ArchiveBrowserModel::RoleIsDirectory).toBool());
    QVERIFY(proxy.index(1, 0).data(ArchiveBrowserModel::RoleIsDirectory).toBool());
    QVERIFY(proxy.index(2, 0).data(ArchiveBrowserModel::RoleIsDirectory).toBool());
    QVERIFY(!proxy.index(3, 0).data(ArchiveBrowserModel::RoleIsDirectory).toBool());

    proxy.sort(ArchiveBrowserModel::ColumnName, Qt::DescendingOrder);
    QVERIFY(proxy.index(0, 0).data(ArchiveBrowserModel::RoleIsDirectory).toBool());
    QVERIFY(proxy.index(1, 0).data(ArchiveBrowserModel::RoleIsDirectory).toBool());
    QVERIFY(proxy.index(2, 0).data(ArchiveBrowserModel::RoleIsDirectory).toBool());
    QVERIFY(!proxy.index(3, 0).data(ArchiveBrowserModel::RoleIsDirectory).toBool());

    // Enter "docs": ".." pinned at row 0 in BOTH asc & desc orders
    QVERIFY(model.enterDirectory(QStringLiteral("docs")));
    proxy.sort(ArchiveBrowserModel::ColumnSize, Qt::AscendingOrder);
    QVERIFY(proxy.index(0, 0).data(ArchiveBrowserModel::RoleIsParentNav).toBool());
    proxy.sort(ArchiveBrowserModel::ColumnSize, Qt::DescendingOrder);
    QVERIFY(proxy.index(0, 0).data(ArchiveBrowserModel::RoleIsParentNav).toBool());

    // Enter empty subdir -> folderCount == 0 && fileCount == 0
    QVERIFY(model.enterDirectory(QStringLiteral("docs/empty_sub")));
    QCOMPARE(model.folderCount(), 0);
    QCOMPARE(model.fileCount(), 0);
    QVERIFY(model.goUp());

    // Global ASCII search & restore
    model.setSearchFilter(QStringLiteral("INTRO"));
    QVERIFY(model.isSearching());
    QVERIFY(!model.isSearchTruncated());
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.archivePathAt(0), QStringLiteral("docs/guide/intro.md"));
    // The preview asks before it unpacks this much, for a search result too.
    QCOMPARE(model.decodeBytesAt(0), 512ULL << 20);

    // R8: Caseless CJK UTF-8 search fast path + typed sorting across columns
    model.setSearchFilter(QStringLiteral("中文文档"));
    QVERIFY(model.isSearching());
    QCOMPARE(model.folderCount(), 1);
    QCOMPARE(model.fileCount(), 2);
    proxy.sort(ArchiveBrowserModel::ColumnSize, Qt::DescendingOrder);
    QVERIFY(proxy.index(0, 0).data(ArchiveBrowserModel::RoleIsDirectory).toBool());
    QCOMPARE(proxy.index(1, ArchiveBrowserModel::ColumnSize)
                 .data(ArchiveBrowserModel::RoleSort)
                 .toULongLong(),
             quint64{2048});
    QCOMPARE(proxy.index(2, ArchiveBrowserModel::ColumnSize)
                 .data(ArchiveBrowserModel::RoleSort)
                 .toULongLong(),
             quint64{512});

    proxy.sort(ArchiveBrowserModel::ColumnGeneration, Qt::AscendingOrder);
    QCOMPARE(proxy.index(1, ArchiveBrowserModel::ColumnGeneration)
                 .data(ArchiveBrowserModel::RoleSort)
                 .toUInt(),
             quint32{1});
    QCOMPARE(proxy.index(2, ArchiveBrowserModel::ColumnGeneration)
                 .data(ArchiveBrowserModel::RoleSort)
                 .toUInt(),
             quint32{2});

    proxy.sort(ArchiveBrowserModel::ColumnFrames, Qt::DescendingOrder);
    QCOMPARE(proxy.index(1, ArchiveBrowserModel::ColumnFrames)
                 .data(ArchiveBrowserModel::RoleSort)
                 .toULongLong(),
             quint64{3});
    QCOMPARE(proxy.index(2, ArchiveBrowserModel::ColumnFrames)
                 .data(ArchiveBrowserModel::RoleSort)
                 .toULongLong(),
             quint64{1});

    model.setSearchFilter(QStringLiteral("说明手册"));
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.archivePathAt(0), QStringLiteral("中文文档/说明手册.txt"));

    model.setSearchFilter(QStringLiteral("不存在的关键词"));
    QCOMPARE(model.rowCount(), 0);

    model.setSearchFilter(QString{});
    QCOMPARE(model.currentPath(), QStringLiteral("docs"));

    // Bounded search truncation check on a large listing (> kMaxSearchResults)
    ArchiveListing bigListing;
    const std::size_t kBigCount = ArchiveBrowserModel::kMaxSearchResults + 50;
    bigListing.files.reserve(kBigCount);
    for (std::size_t i = 0; i < kBigCount; ++i) {
        ListedFile lf;
        lf.path = "dir_" + std::to_string(i % 20) + "/item_" + std::to_string(i) + ".txt";
        lf.size = 10;
        bigListing.files.push_back(std::move(lf));
    }
    model.setListing(std::move(bigListing));
    model.setSearchFilter(QStringLiteral("item_"));
    QVERIFY(model.isSearchTruncated());
    QCOMPARE(static_cast<std::size_t>(model.rowCount()), ArchiveBrowserModel::kMaxSearchResults);
}

void GuiModelsTests::generationHistoryMatchesDescribeAndList() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;

    // 1. Build a real 3-generation archive with distinct tiers/recipes, Chinese names, and nested
    //    subdirectories.
    const QString g0Dir = temp.filePath(QStringLiteral("hist_g0"));
    QVERIFY(writeUtf8Text(toFsPath(g0Dir) / toFsPath(QStringLiteral("第一代/说明.txt")),
                          "Gen 0 Chinese readme.\n第一代内容。\n"));
    QVERIFY(writeBytes(toFsPath(g0Dir) / toFsPath(QStringLiteral("第一代/嵌套/数据0.bin")),
                       makeDeterministicBytes(16 * 1024 + 13, 1001)));
    QVERIFY(writeUtf8Text(toFsPath(g0Dir) / "shared/alpha.txt", "Gen 0 shared alpha.\n"));
    fs::create_directories(toFsPath(g0Dir) / toFsPath(QStringLiteral("第一代/空目录")), ec);
    QVERIFY(!ec);

    const QString g1Dir = temp.filePath(QStringLiteral("hist_g1"));
    QVERIFY(writeUtf8Text(toFsPath(g1Dir) / toFsPath(QStringLiteral("第二代/中文报告.md")),
                          "# 第二代报告\n内容。\n"));
    QVERIFY(writeUtf8Text(toFsPath(g1Dir) / "shared/beta.txt", "Gen 1 shared beta.\n"));
    QVERIFY(writeBytes(toFsPath(g1Dir) / toFsPath(QStringLiteral("第二代/子目录/负载1.bin")),
                       makeDeterministicBytes(20 * 1024 + 37, 2002)));

    const QString g2Dir = temp.filePath(QStringLiteral("hist_g2"));
    QVERIFY(writeUtf8Text(toFsPath(g2Dir) / toFsPath(QStringLiteral("第三代/最终清单.txt")),
                          "Gen 2 manifest.\n"));
    QVERIFY(writeUtf8Text(toFsPath(g2Dir) / toFsPath(QStringLiteral("shared/gamma_中文.txt")),
                          "Gen 2 shared Chinese gamma.\n"));

    const auto tier0 = find_tier("fastest");
    QVERIFY(tier0.has_value());
    const auto tier1 = find_tier("faster");
    QVERIFY(tier1.has_value());
    const auto mediumTier = find_tier("medium");
    QVERIFY(mediumTier.has_value());
    seedarc::experimental::Constraints fastDec;
    fastDec.fast_decode = true;
    const auto constrained2 = constrain_tier(*mediumTier, fastDec);
    QVERIFY(constrained2.has_value());

    const auto expected0 = resolve_recipe(tier0->recipe);
    const auto expected1 = resolve_recipe(tier1->recipe);
    const auto expected2 = resolve_recipe(constrained2->recipe);
    QVERIFY(expected0.has_value() && expected1.has_value() && expected2.has_value());

    const fs::path arc0 = toFsPath(temp.filePath(QStringLiteral("hist_0.sarc")));
    const fs::path arc1 = toFsPath(temp.filePath(QStringLiteral("hist_1.sarc")));
    const fs::path arc2 = toFsPath(temp.filePath(QStringLiteral("hist_2.sarc")));

    {
        PackOptions opts;
        opts.recipe = expected0->recipe;
        const auto r = pack_tree(toFsPath(g0Dir), arc0, opts);
        QVERIFY2(r.has_value(), r ? "" : r.error().message.c_str());
    }
    {
        PackOptions opts;
        opts.recipe = expected1->recipe;
        const auto r = append_tree(arc0, toFsPath(g1Dir), arc1, opts);
        QVERIFY2(r.has_value(), r ? "" : r.error().message.c_str());
    }
    {
        PackOptions opts;
        opts.recipe = expected2->recipe;
        const auto r = append_tree(arc1, toFsPath(g2Dir), arc2, opts);
        QVERIFY2(r.has_value(), r ? "" : r.error().message.c_str());
    }

    // 2. Describe and list the real 3-generation archive
    const auto desc = describe_archive(arc2);
    QVERIFY2(desc.has_value(), desc ? "" : desc.error().message.c_str());
    QCOMPARE(desc->generations.size(), std::size_t{3});

    const auto listing = list_archive(arc2);
    QVERIFY2(listing.has_value(), listing ? "" : listing.error().message.c_str());
    QCOMPARE(listing->files.size(), std::size_t{8});

    // 3. Verify ArchiveGenerationsModel DisplayRole and custom roles match describe_archive exactly
    ArchiveGenerationsModel genModel;
    QCOMPARE(genModel.rowCount(), 0);
    QCOMPARE(genModel.columnCount(), static_cast<int>(ArchiveGenerationsModel::ColumnCount));
    for (int col = 0; col < ArchiveGenerationsModel::ColumnCount; ++col) {
        QVERIFY(!genModel.headerData(col, Qt::Horizontal, Qt::DisplayRole).toString().isEmpty());
    }

    genModel.setGenerations(desc->generations);
    QCOMPARE(genModel.rowCount(), 3);
    QVERIFY(!genModel.generationAt(-1).has_value());
    QVERIFY(!genModel.generationAt(3).has_value());

    const std::vector<seedarc::experimental::ResolvedRecipe> expectedRecipes{*expected0, *expected1,
                                                                             *expected2};

    for (int i = 0; i < 3; ++i) {
        const auto &gd = desc->generations[static_cast<std::size_t>(i)];
        QCOMPARE(gd.recipe, expectedRecipes[static_cast<std::size_t>(i)].recipe);
        QCOMPARE(gd.recipe_seed, expectedRecipes[static_cast<std::size_t>(i)].recipe_seed);

        const auto at = genModel.generationAt(i);
        QVERIFY(at.has_value());
        QCOMPARE(at->index, gd.index);
        QCOMPARE(at->files, gd.files);
        QCOMPARE(at->frames, gd.frames);
        QCOMPARE(at->raw_bytes, gd.raw_bytes);
        QCOMPARE(at->recipe, gd.recipe);
        QCOMPARE(at->recipe_seed, gd.recipe_seed);

        const QModelIndex idx0 = genModel.index(i, ArchiveGenerationsModel::ColumnIndex);
        QCOMPARE(idx0.data(Qt::DisplayRole).toString(), QString::number(gd.index));
        QCOMPARE(genModel.index(i, ArchiveGenerationsModel::ColumnFiles)
                     .data(Qt::DisplayRole)
                     .toString(),
                 QString::number(gd.files));
        QCOMPARE(genModel.index(i, ArchiveGenerationsModel::ColumnFrames)
                     .data(Qt::DisplayRole)
                     .toString(),
                 QString::number(gd.frames));
        QCOMPARE(genModel.index(i, ArchiveGenerationsModel::ColumnRawBytes)
                     .data(Qt::DisplayRole)
                     .toString(),
                 formatBytes(gd.raw_bytes));
        QCOMPARE(
            genModel.index(i, ArchiveGenerationsModel::ColumnSeed).data(Qt::DisplayRole).toString(),
            formatSeedHex(gd.recipe_seed));
        QCOMPARE(genModel.index(i, ArchiveGenerationsModel::ColumnRecipe)
                     .data(Qt::DisplayRole)
                     .toString(),
                 fromArchivePath(gd.recipe));

        QCOMPARE(idx0.data(ArchiveGenerationsModel::RoleGenerationIndex).toUInt(),
                 static_cast<quint32>(gd.index));
        QCOMPARE(idx0.data(ArchiveGenerationsModel::RoleFileCount).toULongLong(),
                 static_cast<quint64>(gd.files));
        QCOMPARE(idx0.data(ArchiveGenerationsModel::RoleFrameCount).toULongLong(),
                 static_cast<quint64>(gd.frames));
        QCOMPARE(idx0.data(ArchiveGenerationsModel::RoleRawBytes).toULongLong(),
                 static_cast<quint64>(gd.raw_bytes));
        QCOMPARE(idx0.data(ArchiveGenerationsModel::RoleSeedValue).toUInt(),
                 static_cast<quint32>(gd.recipe_seed));
        QCOMPARE(idx0.data(ArchiveGenerationsModel::RoleRecipeText).toString(),
                 fromArchivePath(gd.recipe));
    }

    // 4. Verify ArchiveBrowserModel generation filtering matches list_archive() 1-to-1
    ArchiveBrowserModel browser;
    ArchiveSortProxyModel proxy;
    proxy.setSourceModel(&browser);
    browser.setListing(*listing);

    QVERIFY(!browser.isGenerationFiltered());
    QCOMPARE(browser.headerData(ArchiveBrowserModel::ColumnName, Qt::Horizontal, Qt::DisplayRole)
                 .toString(),
             QStringLiteral("名称"));

    const int initialRootFolders = browser.folderCount();
    const int initialRootFiles = browser.fileCount();
    std::vector<QString> initialRootPaths;
    for (int r = 0; r < browser.rowCount(); ++r) {
        initialRootPaths.push_back(browser.archivePathAt(r));
    }
    QCOMPARE(initialRootFolders, 4); // shared, 第一代, 第二代, 第三代
    QCOMPARE(initialRootFiles, 0);

    using RowInfo = std::tuple<std::uint64_t, std::uint32_t>;
    for (std::uint32_t g = 0; g < 3; ++g) {
        browser.setGenerationFilter(g);
        QVERIFY(browser.isGenerationFiltered());
        QCOMPARE(browser.generationFilter(), std::optional<std::uint32_t>{g});
        QCOMPARE(browser.folderCount(), 0);
        QCOMPARE(
            browser.headerData(ArchiveBrowserModel::ColumnName, Qt::Horizontal, Qt::DisplayRole)
                .toString(),
            QStringLiteral("路径"));

        std::map<QString, RowInfo> expectedRows;
        for (const auto &lf : listing->files) {
            if (lf.generation == g) {
                expectedRows.emplace(fromArchivePath(lf.path), RowInfo{lf.size, lf.generation});
            }
        }
        QVERIFY(!expectedRows.empty());

        std::map<QString, RowInfo> observedRows;
        QCOMPARE(browser.rowCount(), static_cast<int>(expectedRows.size()));
        QCOMPARE(browser.fileCount(), static_cast<int>(expectedRows.size()));
        for (int r = 0; r < browser.rowCount(); ++r) {
            QVERIFY(!browser.isParentNavAt(r));
            QVERIFY(!browser.isDirectoryAt(r));
            const QString path = browser.archivePathAt(r);
            const quint64 size = browser.index(r, ArchiveBrowserModel::ColumnSize)
                                     .data(ArchiveBrowserModel::RoleSort)
                                     .toULongLong();
            const QString genText = browser.index(r, ArchiveBrowserModel::ColumnGeneration)
                                        .data(Qt::DisplayRole)
                                        .toString();
            QCOMPARE(genText, QString::number(g));
            observedRows.emplace(path, RowInfo{static_cast<std::uint64_t>(size), g});
        }
        QCOMPARE(observedRows, expectedRows);

        // Proxy sort works cleanly in generation-filtered mode
        proxy.sort(ArchiveBrowserModel::ColumnSize, Qt::DescendingOrder);
        QCOMPARE(proxy.rowCount(), static_cast<int>(expectedRows.size()));
    }

    // 5. Combined generation filter + search filter (ASCII & Chinese)
    browser.setGenerationFilter(std::uint32_t{1});
    browser.setSearchFilter(QStringLiteral("SHARED"));
    QCOMPARE(browser.rowCount(), 1);
    QCOMPARE(browser.archivePathAt(0), QStringLiteral("shared/beta.txt"));

    browser.setGenerationFilter(std::uint32_t{2});
    browser.setSearchFilter(QStringLiteral("中文"));
    QCOMPARE(browser.rowCount(), 1);
    QCOMPARE(browser.archivePathAt(0), QStringLiteral("shared/gamma_中文.txt"));

    // Clear search while keeping generation filter -> shows all gen 2 files
    browser.setSearchFilter(QString{});
    QCOMPARE(browser.rowCount(), 2);

    // 6. Clearing generation filter restores full root directory tree
    browser.setGenerationFilter(std::nullopt);
    QVERIFY(!browser.isGenerationFiltered());
    QVERIFY(!browser.generationFilter().has_value());
    QCOMPARE(browser.headerData(ArchiveBrowserModel::ColumnName, Qt::Horizontal, Qt::DisplayRole)
                 .toString(),
             QStringLiteral("名称"));
    QCOMPARE(browser.folderCount(), initialRootFolders);
    QCOMPARE(browser.fileCount(), initialRootFiles);
    std::vector<QString> restoredRootPaths;
    for (int r = 0; r < browser.rowCount(); ++r) {
        restoredRootPaths.push_back(browser.archivePathAt(r));
    }
    QCOMPARE(restoredRootPaths, initialRootPaths);

    genModel.clear();
    QCOMPARE(genModel.rowCount(), 0);
}

void GuiModelsTests::recheckSettingAndDecodeBytesTooltip() {
    // recheckContents persistence and sanitization
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString ini = temp.filePath(QStringLiteral("recheck.ini"));
    seedarc::gui::SettingsStore store(ini);
    AppSettings s = store.load();
    QVERIFY(s.runtime.recheckContents);
    s.runtime.recheckContents = false;
    store.save(s);
    const AppSettings reloaded = store.load();
    QVERIFY(!reloaded.runtime.recheckContents);

    // ArchiveBrowserModel tooltip surfaces decode_bytes
    ArchiveListing listing;
    ListedFile lf;
    lf.path = "dir/sample.bin";
    lf.size = 4096;
    lf.modified = 1577934245000000000LL;
    lf.generation = 0;
    lf.first_frame = 0;
    lf.frames = 1;
    lf.decode_bytes = 32ULL * 1024ULL * 1024ULL;
    lf.alias = false;
    listing.files.push_back(lf);

    ArchiveBrowserModel model;
    model.setListing(listing);
    QVERIFY(model.enterDirectory(QStringLiteral("dir")));
    QCOMPARE(model.rowCount(), 2); // ".." + sample.bin
    const QString tip =
        model.index(1, ArchiveBrowserModel::ColumnName).data(Qt::ToolTipRole).toString();
    QVERIFY(tip.contains(QStringLiteral("单独提取需解码")));
    QVERIFY(tip.contains(QStringLiteral("32.00 MiB")));
}

void GuiModelsTests::axisPointsAreRecipesInOrder() {
    using namespace seedarc::gui;
    const auto &points = axisPoints();
    std::size_t tierPoints = 0;
    std::set<std::string> recipes;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const QString name = fromArchivePath(points[i].name);
        QCOMPARE(axisIndex(name), i);
        if (i > 0) {
            QVERIFY(points[i].time > points[i - 1].time && points[i].size < points[i - 1].size);
        }
        const auto level = findLevel(points[i].name);
        QVERIFY(level.has_value());
        QVERIFY(resolve_recipe(level->recipe).has_value());
        QVERIFY(recipes.insert(std::string(level->recipe)).second);
        QCOMPARE(levelOfRecipe(level->recipe), name);
        QVERIFY(levelDisplayName(name).contains(name));
        QVERIFY(find_tier(nearestTier(name).toStdString()).has_value());
        if (isTierPoint(i)) {
            ++tierPoints;
            QCOMPARE(nearestTier(name), name);
        }
        // It is kept, and packs with its own recipe and Seed.
        CompressionConfig config;
        config.tierName = name;
        const CompressionResolution resolved = resolveCompressionConfig(config);
        QVERIFY(resolved.valid && resolved.canonicalSeed.has_value());
        QCOMPARE(resolved.effectiveRecipe.toStdString(), std::string(level->recipe));
        const ScopedTempDir temp;
        const SettingsStore store(temp.filePath(QStringLiteral("settings.ini")));
        AppSettings settings;
        settings.compression = config;
        store.save(settings);
        QCOMPARE(store.load().compression.tierName, name);
    }
    QCOMPARE(tierPoints, tiers().size());
    QCOMPARE(nearestTier(QStringLiteral("zstd-9")), QStringLiteral("fastest"));
    QCOMPARE(nearestTier(QStringLiteral("zstd-14")), QStringLiteral("faster"));
    QCOMPARE(nearestTier(QStringLiteral("lzma2-5")), QStringLiteral("faster"));
    QCOMPARE(nearestTier(QStringLiteral("lzma2-9e-128")), QStringLiteral("smaller"));
    QCOMPARE(axisIndex(QStringLiteral("nonsense")), axisIndex(QStringLiteral("medium")));
    QVERIFY(!findLevel("nonsense").has_value());
    QVERIFY(levelOfRecipe("nonsense").isEmpty());
    QCOMPARE(levelDisplayName(QStringLiteral("lzma2-5")),
             QStringLiteral("较快与均衡之间 (lzma2-5)"));
}

void GuiModelsTests::levelStartsByFilesAndHabit() {
    using namespace seedarc::gui;
    const auto start = [](const LevelHabit &habit, double share) {
        return fromArchivePath(axisPoints()[startingPoint(habit, share)].name);
    };
    // Nothing learned: medium, unless something faster is as good as the same size.
    QCOMPARE(start({}, 0), QStringLiteral("medium"));
    QCOMPARE(start({}, 0.5), QStringLiteral("lzma2-5"));
    QCOMPARE(start({}, 0.95), QStringLiteral("zstd-6"));
    QCOMPARE(start({}, 1), QStringLiteral("zstd-6"));
    // As research/scripts/start_by_files.py says for India and these shares.
    QCOMPARE(start({.larger = 0.07}, 0), QStringLiteral("lzma2-5"));
    QCOMPARE(start({.larger = 0.25}, 0), QStringLiteral("zstd-9"));
    QCOMPARE(start({.larger = 0.07}, 0.5), QStringLiteral("zstd-6"));
    // Learned before zstd-14 was a point: the same place as then.
    QCOMPARE(start({.larger = 0.1871}, 0), QStringLiteral("zstd-12"));
    QCOMPARE(start({.larger = 0.1533}, 0), QStringLiteral("faster"));
    QCOMPARE(start({.larger = 0.17}, 0), QStringLiteral("zstd-14"));

    // The same files start where they were moved to, except at the two ends.
    for (const double share : {0.0, 0.2, 0.4}) {
        for (std::size_t i = 0; i < kAxisPointCount; ++i) {
            const LevelHabit habit = learnedHabit({}, i, share);
            QVERIFY(sanitizeLevelHabit(habit) == habit);
            const std::size_t again = startingPoint(habit, share);
            const std::size_t inside = std::clamp<std::size_t>(i, 1, kAxisPointCount - 2);
            // Less than 1 % larger is no difference, so there it may be a faster one.
            QVERIFY(again == inside || (again < inside && inside <= axisIndex({}) &&
                                        startingPoint({}, share) == again));
        }
    }
    // More compressed files never start slower; nobody starts at an end.
    for (std::size_t i = 0; i < kAxisPointCount; ++i) {
        const LevelHabit habit = learnedHabit({}, i, 0);
        std::size_t before = kAxisPointCount;
        for (int percent = 0; percent <= 100; ++percent) {
            const std::size_t now = startingPoint(habit, percent / 100.0);
            QVERIFY(now >= 1 && now <= kAxisPointCount - 2 && now <= before);
            before = now;
        }
    }
    // Photos do not tell how much larger is accepted, only that it is no longer to be smaller.
    const LevelHabit fast = learnedHabit({}, axisIndex(QStringLiteral("zstd-9")), 0);
    QCOMPARE(learnedHabit(fast, axisIndex({}), 0.95), fast);
    const LevelHabit small = learnedHabit(fast, axisIndex(QStringLiteral("smallest")), 0.95);
    QCOMPARE(start(small, 0), QStringLiteral("smaller"));
    QCOMPARE(learnedHabit(small, axisIndex(QStringLiteral("faster")), 0.95), fast);

    QVERIFY(!sanitizeLevelHabit({.larger = std::numeric_limits<double>::quiet_NaN()}));
    QCOMPARE(*sanitizeLevelHabit({-3, 1e9}), (LevelHabit{0.01, 3.0}));
}

void GuiModelsTests::levelHabitIsKept() {
    using namespace seedarc::gui;
    const ScopedTempDir temp;
    const QString ini = temp.filePath(QStringLiteral("settings.ini"));
    const SettingsStore store(ini);
    QVERIFY(store.load().levelByHabit);
    QVERIFY(!store.loadLevelHabit().has_value());
    const LevelHabit habit{0.125, 1.0};
    store.recordLevelHabit(habit);
    store.save(SettingsStore::factoryDefaults()); // leaves it alone
    QVERIFY(store.loadLevelHabit() == std::optional(habit));
    store.clearLevelHabit();
    QVERIFY(!store.loadLevelHabit().has_value());
    store.recordLevelHabit(habit);
    store.resetToFactory();
    QVERIFY(!store.loadLevelHabit().has_value());

    // From before there was a habit: a level that had been chosen stays.
    for (const char *tier : {"fastest", "medium"}) {
        QSettings raw(ini, QSettings::IniFormat);
        raw.clear();
        raw.setValue(QStringLiteral("compression/tierName"), QString::fromLatin1(tier));
        raw.setValue(QStringLiteral("habit/larger"), QStringLiteral("nonsense"));
        raw.setValue(QStringLiteral("habit/slower"), 1.0);
        raw.sync();
        QCOMPARE(store.load().levelByHabit, std::string_view(tier) == "medium");
        QVERIFY(!store.loadLevelHabit().has_value());
    }

    // The share is counted by name, in folders and for single files.
    const fs::path tree = temp.fsChild(QStringLiteral("树"));
    fs::create_directories(tree / "deep");
    QVERIFY(writeBytes(tree / "deep" / "A.JPG", makeDeterministicBytes(6000, 1)));
    QVERIFY(writeBytes(tree / "jpg", makeDeterministicBytes(2000, 2)));
    const fs::path film = temp.fsChild(QStringLiteral("b.mp4"));
    QVERIFY(writeBytes(film, makeDeterministicBytes(2000, 3)));
    PackQueueModel queue;
    QCOMPARE(queue.packedShare(), 0.0);
    QCOMPARE(queue.addPaths({fromFsPath(tree), fromFsPath(film)}), 2);
    QTRY_VERIFY(!queue.isScanning());
    QCOMPARE(queue.packedShare(), 0.8);
}

void GuiModelsTests::sizeEstimateNeverGrows() {
    using namespace seedarc::gui;
    QCOMPARE(formatRoughBytes(7), QStringLiteral("7 B"));
    QCOMPARE(formatRoughBytes(2'086'666), QStringLiteral("1.99 MiB"));
    QCOMPARE(formatRoughBytes(48'600'000), QStringLiteral("46.3 MiB"));
    QCOMPARE(formatRoughBytes(224'727), QStringLiteral("219 KiB"));
    QCOMPARE(formatRoughBytes(1023 * 1024), QStringLiteral("1.00 MiB"));
    const SizeEstimate usual = sizeEstimate({1000, 1'000'000, 100'000, 50'000});
    QVERIFY(!usual.exact);
    QCOMPARE(usual.bytes.front(), std::uint64_t{1000 + 491'600});
    // Slower is always smaller where something compresses: all points are told from one sample.
    QVERIFY(std::ranges::adjacent_find(usual.bytes, std::less_equal<>()) == usual.bytes.end());
    QCOMPARE(startingPoint({}, axisIndex({}), usual), axisIndex({}));
    // Next to a lot of compressed files it does not matter, and the faster one is as good.
    const SizeEstimate photos = sizeEstimate({1'000'000'000, 1'000'000, 100'000, 50'000});
    QCOMPARE(startingPoint({}, axisIndex({}), photos), std::size_t{1});
    // Does not compress: as large as it is, not larger. Nothing to compress: what is stored.
    QCOMPARE(sizeEstimate({7, 1000, 1000, 1200}).bytes.back(), std::uint64_t{1007});
    QCOMPARE(sizeEstimate({7, 0, 0, 0}).bytes.back(), std::uint64_t{7});
}

void GuiModelsTests::smallFilesArePackedWhole() {
    using namespace seedarc::gui;
    const ScopedTempDir temp;
    const fs::path tree = temp.fsChild(QStringLiteral("小"));
    fs::create_directories(tree);
    std::string text;
    for (std::uint32_t i = 0, x = 1; i < 700; ++i) {
        x = x * 1'664'525U + 1'013'904'223U;
        text += "line " + std::to_string(x % 1000) + "\n";
    }
    QVERIFY(writeUtf8Text(tree / "a.txt", text));
    const fs::path other = temp.fsChild(QStringLiteral("b.txt"));
    QVERIFY(writeUtf8Text(other, text.substr(0, 3000)));
    const auto sample = sampleFiles({fromFsPath(tree), fromFsPath(other)}, {});
    QVERIFY(sample.has_value() && sample->whole.has_value());
    const SizeEstimate estimate = sizeEstimate(*sample);
    QVERIFY(estimate.exact);
    const std::vector<fs::path> inputs{tree, other};
    for (std::size_t i = 0; i < kAxisPointCount; ++i) {
        PackOptions options;
        options.recipe = findLevel(axisPoints()[i].name)->recipe;
        const fs::path archive = temp.fsChild(QString::number(i) + QStringLiteral(".sarc"));
        const auto made = pack_tree(inputs, archive, options);
        QVERIFY(made.has_value());
        QCOMPARE(estimate.bytes[i], made->archive_bytes);
    }

    // Those of a real folder of 8.8 KB: medium saves 30 bytes, which is no reason to wait. Only
    // the one at zstd-14 was not measured; it is taken to be that of zstd-12.
    SizeEstimate real;
    real.exact = true;
    real.bytes = {5237, 5097, 5089, 4811, 4811, 4785, 4753, 4753, 4755, 4753, 4753, 4753};
    const std::size_t faster = axisIndex(QStringLiteral("faster"));
    QCOMPARE(startingPoint({}, axisIndex({}), real), faster);
    // Nothing is won with a larger archive when every point is quick.
    QCOMPARE(startingPoint({.larger = 0.25}, std::size_t{2}, real), faster);
    const std::size_t smaller = axisIndex(QStringLiteral("smaller"));
    QCOMPARE(startingPoint({.slower = 1.83}, smaller, real), faster);
}

void GuiModelsTests::sampleTellsTheSize() {
    using namespace seedarc::gui;
    const ScopedTempDir temp;
    const fs::path tree = temp.fsChild(QStringLiteral("树"));
    fs::create_directories(tree / "deep");
    std::string text;
    for (int i = 0; text.size() < 24U * 1024 * 1024; ++i) {
        text += "line " + std::to_string(i * 7919 % 100'003) + " of a log\n";
    }
    QVERIFY(writeUtf8Text(tree / "deep" / "a.log", text));
    QVERIFY(writeBytes(tree / "photo.jpg", makeDeterministicBytes(3'000'000, 5)));
    QVERIFY(writeUtf8Text(tree / "empty.txt", ""));
    const QStringList paths{fromFsPath(tree)};
    fs::copy_file(tree / "photo.jpg", tree / "copy of photo.jpg"); // packed once
    const auto sample = sampleFiles(paths, {});
    QVERIFY(sample.has_value());
    QCOMPARE(sample->packedBytes, std::uint64_t{3'000'000});
    QCOMPARE(sample->plainBytes, std::uint64_t{text.size()});
    QCOMPARE(sample->sampleBytes, std::uint64_t{16} << 20);
    QVERIFY(sample->packedSampleBytes > 0);
    QVERIFY(sample->packedSampleBytes < sample->sampleBytes / 2);

    const SizeEstimate estimate = sizeEstimate(*sample);
    PackOptions options;
    options.recipe = find_tier("medium")->recipe;
    const auto made = pack_tree(tree, temp.fsChild(QStringLiteral("real.sarc")), options);
    QVERIFY(made.has_value());
    const double ratio = static_cast<double>(estimate.bytes[axisIndex({})]) /
                         static_cast<double>(made->archive_bytes);
    QVERIFY2(ratio > 0.6 && ratio < 1.7, qPrintable(QString::number(ratio)));

    // Stopped, missing and empty: nothing is told.
    std::stop_source stopped;
    stopped.request_stop();
    QVERIFY(!sampleFiles(paths, stopped.get_token()).has_value());
    QVERIFY(!sampleFiles({temp.filePath(QStringLiteral("none"))}, {}).has_value());
    QVERIFY(!sampleFiles({fromFsPath(tree / "empty.txt")}, {}).has_value());
    // Only compressed files: known without a sample.
    const auto photo = sampleFiles({fromFsPath(tree / "photo.jpg")}, {});
    QVERIFY(photo.has_value() && photo->sampleBytes == 0);
    QCOMPARE(photo->packedBytes, std::uint64_t{3'000'000});
}

void GuiModelsTests::sizeEstimatorAnswersOnlyTheLatest() {
    using namespace seedarc::gui;
    const ScopedTempDir temp;
    const fs::path big = temp.fsChild(QStringLiteral("big.bin"));
    const fs::path small = temp.fsChild(QStringLiteral("small.jpg"));
    QVERIFY(writeBytes(big, makeDeterministicBytes(8 * 1024 * 1024, 3)));
    QVERIFY(writeBytes(small, makeDeterministicBytes(1000, 4)));
    const auto ownDirectories = []() {
        return QDir(ItemFetcher::defaultRoot())
            .entryList({QStringLiteral("open-*")}, QDir::Dirs | QDir::Hidden)
            .size();
    };
    const auto before = ownDirectories();
    int answers = 0;
    std::optional<SizeEstimate> last;
    {
        SizeEstimator estimator;
        connect(&estimator, &SizeEstimator::finished, this,
                [&](const std::optional<SizeEstimate> &estimate) {
                    ++answers;
                    last = estimate;
                });
        estimator.start({fromFsPath(big)});
        estimator.start({fromFsPath(small)});
        QTRY_COMPARE(answers, 1);
        QVERIFY(last.has_value());
        QVERIFY(last->exact && last->bytes.front() > 1000 && last->bytes.front() < 2000);
        estimator.start({fromFsPath(big)});
        estimator.cancel();
        estimator.start({fromFsPath(big)}); // left running
    }
    QVERIFY(QThreadPool::globalInstance()->waitForDone(60'000));
    QCoreApplication::processEvents();
    QCOMPARE(answers, 1);
    QVERIFY(ownDirectories() <= before); // no sample is left behind
}

QTEST_GUILESS_MAIN(GuiModelsTests)

#include "gui_models_tests.moc"
