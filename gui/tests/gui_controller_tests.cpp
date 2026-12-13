// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive_browser_model.hpp"
#include "operation_runner.hpp"
#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"
#include "test_support.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QtTest/QtTest>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

using seedarc::ErrorCode;
using seedarc::experimental::ArchiveDescription;
using seedarc::experimental::ArchiveListing;
using seedarc::experimental::constrain_tier;
using seedarc::experimental::expansion_is_suspicious;
using seedarc::experimental::expansion_warn_min_bytes;
using seedarc::experimental::expansion_warn_ratio;
using seedarc::experimental::find_tier;
using seedarc::experimental::ListedFile;
using seedarc::experimental::ProgressPhase;
using seedarc::gui::ArchiveBrowserModel;
using seedarc::gui::ArchiveSortProxyModel;
using seedarc::gui::errorTitle;
using seedarc::gui::ExtractRequest;
using seedarc::gui::fromArchivePath;
using seedarc::gui::fromFsPath;
using seedarc::gui::OperationKind;
using seedarc::gui::OperationRunner;
using seedarc::gui::PackRequest;
using seedarc::gui::toFsPath;
using seedarc::gui::VerifyRequest;
using namespace seedarc::gui::test_support;

} // namespace

class GuiControllerTests : public QObject {
    Q_OBJECT

  private slots:
    void roundTripChineseTreeAndSelectiveExtract();
    void outputConflictLeavesExistingUntouched();
    void badArchivesRejectedWithoutCrashOrLeftovers();
    void cancellationMatrixAndEventLoopResponsiveness();
    void suspiciousExpansionConfirmationAndSafety();
    void singleFileAndMixedMultiInputRoundTrip();
    void packOptionsPassthroughAndConstraints();
    void runnerDestructionWhileRunningIsSafe();
};

void GuiControllerTests::roundTripChineseTreeAndSelectiveExtract() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    const QString srcDir = temp.filePath(QStringLiteral("源数据_中文根目录"));
    const fs::path srcFs = toFsPath(srcDir);

    std::string chineseText;
    for (int i = 0; i < 200; ++i) {
        chineseText += "SeedArc 中文测试内容 line " + std::to_string(i) + "：你好世界！\n";
    }
    const std::vector<std::uint8_t> binaryPayload = makeDeterministicBytes(64 * 1024 + 321, 42);
    const std::string smallAscii(512, 'A');
    const std::string pre1970Text = "Historical timestamp test file (pre-1970 UTC).\n";

    const fs::path fileHello = srcFs / toFsPath(QStringLiteral("测试目录/子目录/你好世界.txt"));
    const fs::path fileAlias = srcFs / toFsPath(QStringLiteral("测试目录/子目录/副本.txt"));
    const fs::path fileEmpty = srcFs / toFsPath(QStringLiteral("中文数据/空文件.dat"));
    const fs::path fileBinary = srcFs / toFsPath(QStringLiteral("中文数据/二进制/数据块.bin"));
    const fs::path fileAscii = srcFs / toFsPath(QStringLiteral("顶层/ASCII_file.txt"));
    const fs::path filePre1970 = srcFs / toFsPath(QStringLiteral("顶层/pre1970_时间戳.txt"));
    const fs::path emptyDir1 = srcFs / toFsPath(QStringLiteral("中文数据/空目录"));
    const fs::path emptyDir2 = srcFs / toFsPath(QStringLiteral("中文数据/嵌套/更深/空子目录"));

    QVERIFY(writeUtf8Text(fileHello, chineseText));
    QVERIFY(writeUtf8Text(fileAlias, chineseText));
    QVERIFY(writeBytes(fileEmpty, {}));
    QVERIFY(writeBytes(fileBinary, binaryPayload));
    QVERIFY(writeUtf8Text(fileAscii, smallAscii));
    QVERIFY(writeUtf8Text(filePre1970, pre1970Text));

    std::error_code ec;
    fs::create_directories(emptyDir1, ec);
    QVERIFY(!ec);
    fs::create_directories(emptyDir2, ec);
    QVERIFY(!ec);

    constexpr std::int64_t kBaseTimeNs = 1577934245000000000LL;
    setMtimeNs(fileHello, kBaseTimeNs + 300);
    setMtimeNs(fileAlias, kBaseTimeNs + 1'000'000'700LL);
    setMtimeNs(fileEmpty, kBaseTimeNs + 2'000'000'100LL);
    setMtimeNs(fileBinary, kBaseTimeNs + 86'400'000'000'500LL);
    setMtimeNs(fileAscii, 0LL);
    setMtimeNs(filePre1970, -14'182'940'000'000'000LL + 400LL);

    const auto srcSnap = snapshotTree(srcFs);
    QVERIFY(srcSnap.has_value());
    QCOMPARE(srcSnap->files.size(), std::size_t{6});

    std::uint64_t expectedInputBytes = 0;
    for (const auto &[path, bytes] : srcSnap->files) {
        (void)path;
        expectedInputBytes += bytes.size();
    }

    const QString archiveParent = temp.filePath(QStringLiteral("归档输出目录"));
    fs::create_directories(toFsPath(archiveParent), ec);
    QVERIFY(!ec);
    const QString archivePath = archiveParent + QStringLiteral("/中文测试包.sarc");

    OperationRunner runner;

    // 1. Pack + reject concurrent operation
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(srcDir, archivePath, QStringLiteral("fastest"))));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::Pack);
        QVERIFY(!runner.startVerify(makeVerifyReq(archivePath)));

        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!runner.isRunning());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.packSummary.has_value());
        QCOMPARE(waiter.packSummary->files, std::uint64_t{6});
        QCOMPARE(waiter.packSummary->empty_directories, std::uint64_t{2});
        QCOMPARE(waiter.packSummary->input_bytes, expectedInputBytes);
        verifyMonotonicProgress(
            waiter.progressEvents,
            {ProgressPhase::preparing, ProgressPhase::encoding, ProgressPhase::checking});
        QCOMPARE(waiter.progressEvents.front().total, quint64{0});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(archiveParent)));
    }

    // 2. Inspect + verify real archive through ArchiveBrowserModel + ArchiveSortProxyModel
    ArchiveDescription inspectedDesc;
    ArchiveListing inspectedList;
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startInspect(archivePath));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.description.has_value());
        QVERIFY(waiter.listing.has_value());

        inspectedDesc = *waiter.description;
        inspectedList = *waiter.listing;
        QCOMPARE(inspectedDesc.format_version, std::uint32_t{1});
        QVERIFY(!inspectedDesc.experimental);
        QCOMPARE(inspectedDesc.files, std::uint64_t{6});
        QCOMPARE(inspectedDesc.empty_directories, std::uint64_t{2});
        QVERIFY(inspectedDesc.alias_files >= 1);

        ArchiveBrowserModel browser;
        ArchiveSortProxyModel proxy;
        proxy.setSourceModel(&browser);
        browser.setListing(inspectedList);

        // Root has 3 top-level folders: 中文数据, 测试目录, 顶层
        QCOMPARE(browser.folderCount(), 3);
        QCOMPARE(browser.fileCount(), 0);
        QCOMPARE(proxy.rowCount(), 3);

        // Navigate into "中文数据/嵌套/更深/空子目录" and verify empty subdir state
        QVERIFY(browser.enterDirectory(QStringLiteral("中文数据/嵌套/更深/空子目录")));
        QCOMPARE(browser.folderCount(), 0);
        QCOMPARE(browser.fileCount(), 0);
        QCOMPARE(browser.rowCount(), 1);
        QVERIFY(browser.isParentNavAt(0));

        // Navigate to "测试目录/子目录" and verify alias + size sorting with ".." pinned at row 0
        QVERIFY(browser.enterDirectory(QStringLiteral("测试目录/子目录")));
        QCOMPARE(browser.fileCount(), 2);
        proxy.sort(ArchiveBrowserModel::ColumnName, Qt::DescendingOrder);
        QVERIFY(proxy.index(0, 0).data(ArchiveBrowserModel::RoleIsParentNav).toBool());

        // Global search across real archive + numeric size sort
        browser.setSearchFilter(QStringLiteral("."));
        QCOMPARE(browser.fileCount(), 6);
        proxy.sort(ArchiveBrowserModel::ColumnSize, Qt::AscendingOrder);
        quint64 prevSize = 0;
        for (int r = 0; r < proxy.rowCount(); ++r) {
            const quint64 sz = proxy.index(r, ArchiveBrowserModel::ColumnSize)
                                   .data(ArchiveBrowserModel::RoleSort)
                                   .toULongLong();
            QVERIFY(sz >= prevSize);
            prevSize = sz;
        }
        QCOMPARE(proxy.index(0, ArchiveBrowserModel::ColumnSize)
                     .data(ArchiveBrowserModel::RoleSort)
                     .toULongLong(),
                 quint64{0});
        QCOMPARE(proxy.index(proxy.rowCount() - 1, ArchiveBrowserModel::ColumnSize)
                     .data(ArchiveBrowserModel::RoleSort)
                     .toULongLong(),
                 static_cast<quint64>(binaryPayload.size()));

        // Modified time ascending: pre-1970 negative timestamp comes first
        proxy.sort(ArchiveBrowserModel::ColumnModified, Qt::AscendingOrder);
        QVERIFY(proxy.index(0, ArchiveBrowserModel::ColumnModified)
                    .data(ArchiveBrowserModel::RoleSort)
                    .toLongLong() < 0);
    }

    // 3. Verify
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startVerify(makeVerifyReq(archivePath)));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.verifySummary.has_value());
        QCOMPARE(waiter.verifySummary->files, inspectedDesc.files);
        QCOMPARE(waiter.verifySummary->bytes, inspectedDesc.expanded_bytes);
        verifyMonotonicProgress(waiter.progressEvents, {ProgressPhase::decoding});
    }

    // 4. Full extract
    const QString extractParent = temp.filePath(QStringLiteral("解压容器目录"));
    fs::create_directories(toFsPath(extractParent), ec);
    QVERIFY(!ec);
    const QString extractDir = extractParent + QStringLiteral("/完整解压目标");

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(makeExtractReq(archivePath, extractDir)));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.extractSummary.has_value());
        QCOMPARE(waiter.extractSummary->files, std::uint64_t{6});
        verifyMonotonicProgress(waiter.progressEvents,
                                {ProgressPhase::decoding, ProgressPhase::checking});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(extractParent)));
    }

    const auto dstSnap = snapshotTree(toFsPath(extractDir));
    QVERIFY(dstSnap.has_value());
    QCOMPARE(dstSnap->files, srcSnap->files);
    QCOMPARE(dstSnap->directories, srcSnap->directories);
    QCOMPARE(dstSnap->mtimesNs, srcSnap->mtimesNs);

    // 5. Selective extraction of a single Chinese file
    const QString selectiveFileDir = extractParent + QStringLiteral("/部分解压_单文件");
    const QString selectedRel = QStringLiteral("测试目录/子目录/你好世界.txt");
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(
            makeExtractReq(archivePath, selectiveFileDir, QStringList{selectedRel})));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QCOMPARE(waiter.extractSummary->files, std::uint64_t{1});
    }
    const auto selFileSnap = snapshotTree(toFsPath(selectiveFileDir));
    QVERIFY(selFileSnap.has_value());
    QCOMPARE(selFileSnap->files.size(), std::size_t{1});
    QCOMPARE(selFileSnap->files.at(selectedRel), srcSnap->files.at(selectedRel));

    // 6. Selective extraction of a directory (includes nested files and recorded empty subdirs)
    const QString selectiveDirTarget = extractParent + QStringLiteral("/部分解压_目录");
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(makeExtractReq(archivePath, selectiveDirTarget,
                                                   QStringList{QStringLiteral("中文数据")})));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QCOMPARE(waiter.extractSummary->files, std::uint64_t{2});
    }
    const auto selDirSnap = snapshotTree(toFsPath(selectiveDirTarget));
    QVERIFY(selDirSnap.has_value());
    QCOMPARE(selDirSnap->files.size(), std::size_t{2});
    QVERIFY(selDirSnap->files.contains(QStringLiteral("中文数据/空文件.dat")));
    QVERIFY(selDirSnap->files.contains(QStringLiteral("中文数据/二进制/数据块.bin")));
    QCOMPARE(selDirSnap->files.at(QStringLiteral("中文数据/二进制/数据块.bin")), binaryPayload);
    QVERIFY(selDirSnap->directories.contains(QStringLiteral("中文数据/空目录")));
    QVERIFY(selDirSnap->directories.contains(QStringLiteral("中文数据/嵌套/更深/空子目录")));
    QVERIFY(!selDirSnap->files.contains(selectedRel));
}

void GuiControllerTests::outputConflictLeavesExistingUntouched() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    const QString srcDir = temp.filePath(QStringLiteral("src"));
    QVERIFY(writeUtf8Text(toFsPath(srcDir) / "sample.txt", "SeedArc conflict test content\n"));

    const QString existingArchive = temp.filePath(QStringLiteral("already_exists.sarc"));
    const std::string archiveSentinel = "SENTINEL_ARCHIVE_MUST_NOT_BE_OVERWRITTEN_987654321";
    QVERIFY(writeUtf8Text(toFsPath(existingArchive), archiveSentinel));
    const auto archiveSentinelBytes = readBytes(toFsPath(existingArchive));
    QVERIFY(archiveSentinelBytes.has_value());

    OperationRunner runner;

    // 1. Pack into existing .sarc
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(srcDir, existingArchive, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Pack);
        QCOMPARE(waiter.failure->code, ErrorCode::output_conflict);
        QCOMPARE(waiter.failure->title, errorTitle(ErrorCode::output_conflict));
    }
    QCOMPARE(readBytes(toFsPath(existingArchive)), archiveSentinelBytes);
    QVERIFY(!hasSeedarcTempLeftovers(temp.fsPath()));

    const QString validArchive = temp.filePath(QStringLiteral("valid.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(srcDir, validArchive, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.packSummary.has_value());
    }

    // 2. Extract into existing directory
    const QString existingTargetDir = temp.filePath(QStringLiteral("existing_target_dir"));
    QVERIFY(writeUtf8Text(toFsPath(existingTargetDir) / "keep_untouched.txt",
                          "EXISTING_TARGET_DIR_SENTINEL"));
    const auto beforeTargetSnap = snapshotTree(toFsPath(existingTargetDir));
    QVERIFY(beforeTargetSnap.has_value());

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(makeExtractReq(validArchive, existingTargetDir)));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Extract);
        QCOMPARE(waiter.failure->code, ErrorCode::output_conflict);
    }

    const auto afterTargetSnap = snapshotTree(toFsPath(existingTargetDir));
    QVERIFY(afterTargetSnap.has_value());
    QCOMPARE(afterTargetSnap->files, beforeTargetSnap->files);
    QVERIFY(!hasSeedarcTempLeftovers(temp.fsPath()));

    // 3. Invalid tier name rejected cleanly
    {
        OperationWaiter waiter(runner);
        const QString unusedOut = temp.filePath(QStringLiteral("unused_bad_tier.sarc"));
        QVERIFY(
            runner.startPack(makePackReq(srcDir, unusedOut, QStringLiteral("nonexistent_tier"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, ErrorCode::invalid_argument);
        QVERIFY(!fs::exists(toFsPath(unusedOut)));
    }
}

void GuiControllerTests::badArchivesRejectedWithoutCrashOrLeftovers() {
    const fs::path badDir = toFsPath(QString::fromUtf8(SEEDARC_BAD_SAMPLES_DIR));
    QVERIFY2(fs::exists(badDir) && fs::is_directory(badDir),
             qPrintable(QStringLiteral("Missing bad samples directory: ") + fromFsPath(badDir)));

    struct BadCase {
        QString fileName;
        QString stage;
        ErrorCode expectedCode = ErrorCode::malformed_archive;
    };

    const fs::path casesFile = badDir / "cases.tsv";
    QVERIFY(fs::exists(casesFile));
    std::ifstream in(casesFile);
    QVERIFY(static_cast<bool>(in));

    std::vector<BadCase> cases;
    std::set<QString> listedNames;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        std::vector<std::string> fields;
        std::istringstream ss(line);
        for (std::string cell; std::getline(ss, cell, '\t');) {
            fields.push_back(cell);
        }
        QCOMPARE(fields.size(), std::size_t{4});
        const auto code = parseErrorCode(fields[2]);
        QVERIFY2(code.has_value(), fields[2].c_str());

        const QString fileName =
            QString::fromUtf8(fields[0].data(), static_cast<qsizetype>(fields[0].size()));
        listedNames.insert(fileName);
        cases.push_back(BadCase{
            fileName,
            QString::fromUtf8(fields[1].data(), static_cast<qsizetype>(fields[1].size())),
            *code,
        });
    }

    std::size_t diskBadCount = 0;
    for (const auto &entry : fs::directory_iterator(badDir)) {
        const QString name = fromFsPath(entry.path().filename());
        if (name.endsWith(QStringLiteral(".sarc")) && name != QStringLiteral("base.sarc")) {
            ++diskBadCount;
            QVERIFY(listedNames.contains(name));
        }
    }
    QVERIFY(diskBadCount > 0);
    QCOMPARE(diskBadCount, cases.size());

    ScopedTempDir work;
    QVERIFY(work.isValid());
    OperationRunner runner;

    int caseIndex = 0;
    for (const BadCase &tc : cases) {
        const QString archivePath = fromFsPath(badDir / toFsPath(tc.fileName));
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startInspect(archivePath));
            QVERIFY(waiter.wait());
            if (tc.stage == QStringLiteral("open")) {
                QVERIFY(waiter.failure.has_value());
                QCOMPARE(waiter.failure->code, tc.expectedCode);
            } else {
                QVERIFY(waiter.description.has_value() && waiter.listing.has_value());
            }
        }
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startVerify(makeVerifyReq(archivePath)));
            QVERIFY(waiter.wait());
            QVERIFY(waiter.failure.has_value());
            QCOMPARE(waiter.failure->code, tc.expectedCode);
        }
        const QString parentDir = work.filePath(QStringLiteral("extract_case_%1").arg(caseIndex++));
        std::error_code ec;
        fs::create_directories(toFsPath(parentDir), ec);
        QVERIFY(!ec);
        const QString targetDir = parentDir + QStringLiteral("/out");
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startExtract(makeExtractReq(archivePath, targetDir)));
            QVERIFY(waiter.wait());
            QVERIFY(waiter.failure.has_value());
            QCOMPARE(waiter.failure->code, tc.expectedCode);
        }
        QVERIFY(!fs::exists(toFsPath(targetDir)));
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(parentDir)));
    }
}

void GuiControllerTests::cancellationMatrixAndEventLoopResponsiveness() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    const QString largeSrcDir = temp.filePath(QStringLiteral("large_src"));
    const fs::path largeSrcFs = toFsPath(largeSrcDir);
    std::uint64_t totalBytes = 0;

    for (int i = 0; i < 9; ++i) {
        const fs::path p =
            largeSrcFs / toFsPath(QStringLiteral("chunk_%1.bin").arg(i, 2, 10, QLatin1Char('0')));
        const auto data =
            makeDeterministicBytes(4 * 1024 * 1024, 1000ULL + static_cast<std::uint64_t>(i));
        QVERIFY(writeBytes(p, data));
        totalBytes += data.size();
    }
    for (int i = 0; i < 64; ++i) {
        const fs::path p =
            largeSrcFs /
            toFsPath(QStringLiteral("many/file_%1.dat").arg(i, 3, 10, QLatin1Char('0')));
        const auto data =
            makeDeterministicBytes(32 * 1024, 5000ULL + static_cast<std::uint64_t>(i));
        QVERIFY(writeBytes(p, data));
        totalBytes += data.size();
    }

    OperationRunner runner;
    std::error_code ec;

    // 1. Pack cancel + assert maxTickGapMs stays bounded (UI event loop remains responsive)
    const QString packOutParent = temp.filePath(QStringLiteral("pack_cancel_dir"));
    fs::create_directories(toFsPath(packOutParent), ec);
    QVERIFY(!ec);
    const QString cancelledArchive = packOutParent + QStringLiteral("/cancelled.sarc");

    {
        OperationWaiter waiter(runner);
        QTimer heartbeat;
        heartbeat.setInterval(20);
        int heartbeatTicks = 0;
        qint64 maxTickGapMs = 0;
        QElapsedTimer gapTimer;

        bool cancelRequested = false;
        auto triggerCancel = [&]() {
            if (!cancelRequested) {
                cancelRequested = true;
                runner.cancel();
            }
        };

        QObject::connect(&heartbeat, &QTimer::timeout, [&]() {
            const qint64 gap = gapTimer.restart();
            if (heartbeatTicks > 0 && gap > maxTickGapMs) {
                maxTickGapMs = gap;
            }
            ++heartbeatTicks;
            if (heartbeatTicks >= 15 && !cancelRequested) {
                triggerCancel();
            }
        });
        waiter.onProgress = [&](ProgressPhase phase, quint64 /*done*/, quint64 /*total*/) {
            if (phase == ProgressPhase::encoding && heartbeatTicks >= 8 && !cancelRequested) {
                triggerCancel();
            }
        };

        gapTimer.start();
        heartbeat.start();
        QVERIFY(
            runner.startPack(makePackReq(largeSrcDir, cancelledArchive, QStringLiteral("faster"))));
        QVERIFY(waiter.wait(120000));
        heartbeat.stop();

        qInfo("Pack cancel + responsiveness: data=%llu MiB, ticks=%d, max_gap=%lld ms",
              static_cast<unsigned long long>(totalBytes / (1024ULL * 1024ULL)), heartbeatTicks,
              static_cast<long long>(maxTickGapMs));

        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Pack);
        QVERIFY2(heartbeatTicks >= 8, "UI timer must tick cleanly while worker encodes");
        QVERIFY2(
            maxTickGapMs < 500,
            qPrintable(QStringLiteral("Event loop stalled: maxTickGapMs=%1").arg(maxTickGapMs)));
        QVERIFY(!fs::exists(toFsPath(cancelledArchive)));
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(packOutParent)));
    }

    // 2. Pack complete archive for Extract / Verify / Inspect cancellation tests
    const QString fullArchiveParent = temp.filePath(QStringLiteral("extract_cancel_dir"));
    fs::create_directories(toFsPath(fullArchiveParent), ec);
    QVERIFY(!ec);
    const QString fullArchive = fullArchiveParent + QStringLiteral("/payload.sarc");

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(largeSrcDir, fullArchive, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait(120000));
        QVERIFY(waiter.packSummary.has_value());
        QVERIFY(waiter.packSummary->frames >= 2);
    }

    // 3. Mid-Extract cancellation (trigger cancel once decoding reports progress done > 0)
    const QString cancelledExtractDir = fullArchiveParent + QStringLiteral("/cancelled_extract");
    {
        OperationWaiter waiter(runner);
        bool cancelRequested = false;
        waiter.onProgress = [&](ProgressPhase phase, quint64 done, quint64 /*total*/) {
            if (!cancelRequested && phase == ProgressPhase::decoding && done > 0) {
                cancelRequested = true;
                runner.cancel();
            }
        };
        ExtractRequest ereq = makeExtractReq(fullArchive, cancelledExtractDir);
        ereq.runtime.extractJobs = std::size_t{1};
        QVERIFY(runner.startExtract(ereq));
        QVERIFY(waiter.wait(120000));

        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Extract);
        QVERIFY(!fs::exists(toFsPath(cancelledExtractDir)));
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(fullArchiveParent)));
    }

    // 4. Verify cancellation
    {
        OperationWaiter waiter(runner);
        bool cancelRequested = false;
        waiter.onProgress = [&](ProgressPhase phase, quint64 /*done*/, quint64 /*total*/) {
            if (!cancelRequested && phase == ProgressPhase::decoding) {
                cancelRequested = true;
                runner.cancel();
            }
        };
        VerifyRequest vreq = makeVerifyReq(fullArchive);
        vreq.runtime.extractJobs = std::size_t{1};
        QVERIFY(runner.startVerify(vreq));
        QVERIFY(waiter.wait(120000));

        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Verify);
    }

    // 5. Inspect immediate cancellation (must terminate cleanly with either cancelled or finished)
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startInspect(fullArchive));
        runner.cancel();
        QVERIFY(waiter.wait(30000));
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.cancelledKind.has_value() || waiter.description.has_value());
        QVERIFY(!runner.isRunning());
    }
}

void GuiControllerTests::suspiciousExpansionConfirmationAndSafety() {
    // 1. Threshold boundary checks
    constexpr std::uint64_t kMinBytes = expansion_warn_min_bytes;
    constexpr std::uint64_t kRatio = expansion_warn_ratio;
    QVERIFY(!expansion_is_suspicious(0, 0));
    QVERIFY(!expansion_is_suspicious(kMinBytes - 1, 1));
    QVERIFY(expansion_is_suspicious(kMinBytes, 0));
    QVERIFY(!expansion_is_suspicious(kMinBytes, kMinBytes / kRatio));
    QVERIFY(expansion_is_suspicious(kMinBytes, (kMinBytes / kRatio) - 1));

    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString srcDir = temp.filePath(QStringLiteral("expansion_src"));
    const fs::path srcFs = toFsPath(srcDir);
    QVERIFY(writeUtf8Text(srcFs / toFsPath(QStringLiteral("测试膨胀/说明.txt")),
                          "Suspicious expansion confirmation test payload.\n"));
    QVERIFY(writeBytes(srcFs / toFsPath(QStringLiteral("测试膨胀/数据.bin")),
                       makeDeterministicBytes(32 * 1024 + 77, 2026)));
    const auto srcSnap = snapshotTree(srcFs);
    QVERIFY(srcSnap.has_value());

    const QString archivePath = temp.filePath(QStringLiteral("expansion_sample.sarc"));
    OperationRunner runner;
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(srcDir, archivePath, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.packSummary.has_value());
    }

    runner.setExpansionPredicate([](std::uint64_t, std::uint64_t) { return true; });
    std::error_code ec;

    // (a) Unconnected expansionConfirmationRequired signal must NEVER deadlock (auto-declines)
    {
        const QString parent = temp.filePath(QStringLiteral("unconnected_parent"));
        fs::create_directories(toFsPath(parent), ec);
        QVERIFY(!ec);
        const QString target = parent + QStringLiteral("/out");

        OperationWaiter waiter(runner, /*connectExpansionPrompt=*/false);
        QVERIFY(runner.startExtract(makeExtractReq(archivePath, target)));
        QVERIFY2(waiter.wait(10000), "Worker deadlocked with unconnected expansion signal");
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Extract);
        QVERIFY(!fs::exists(toFsPath(target)));
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(parent)));
    }

    // (b) When maxOutputBytes is already exceeded, on_plan skips prompt and core returns
    //     resource_limit directly
    {
        const QString parent = temp.filePath(QStringLiteral("maxout_skip_parent"));
        fs::create_directories(toFsPath(parent), ec);
        QVERIFY(!ec);
        const QString target = parent + QStringLiteral("/out");

        OperationWaiter waiter(runner);
        ExtractRequest ereq = makeExtractReq(archivePath, target);
        ereq.runtime.maxOutputBytes = std::uint64_t{1};
        QVERIFY(runner.startExtract(ereq));
        QVERIFY(waiter.wait(10000));
        QVERIFY(waiter.expansionPrompts.empty());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, ErrorCode::resource_limit);
        QVERIFY(!fs::exists(toFsPath(target)));
    }

    // (c) Stale promptId is ignored; matching promptId declines cleanly
    {
        const QString parent = temp.filePath(QStringLiteral("decline_parent"));
        fs::create_directories(toFsPath(parent), ec);
        QVERIFY(!ec);
        const QString target = parent + QStringLiteral("/out");

        OperationWaiter waiter(runner);
        waiter.onExpansionPrompt = [&](quint64 promptId, quint64, quint64) {
            runner.respondToExpansionPrompt(promptId + 999, true); // stale/wrong token -> ignored
            runner.respondToExpansionPrompt(promptId, false);
        };
        QVERIFY(runner.startExtract(makeExtractReq(archivePath, target)));
        QVERIFY(waiter.wait(10000));
        QCOMPARE(waiter.expansionPrompts.size(), std::size_t{1});
        QVERIFY(waiter.cancelledKind.has_value());
        QVERIFY(!fs::exists(toFsPath(target)));
    }

    // (d) Matching promptId allows extraction with byte-for-byte match
    {
        const QString parent = temp.filePath(QStringLiteral("allow_parent"));
        fs::create_directories(toFsPath(parent), ec);
        QVERIFY(!ec);
        const QString target = parent + QStringLiteral("/out");

        OperationWaiter waiter(runner);
        waiter.onExpansionPrompt = [&](quint64 promptId, quint64, quint64) {
            runner.respondToExpansionPrompt(promptId, true);
        };
        QVERIFY(runner.startExtract(makeExtractReq(archivePath, target)));
        QVERIFY(waiter.wait(10000));
        QVERIFY(waiter.extractSummary.has_value());
        const auto dstSnap = snapshotTree(toFsPath(target));
        QVERIFY(dstSnap.has_value());
        QCOMPARE(dstSnap->files, srcSnap->files);
    }

    // (e) Cancel while prompt is pending wakes worker cleanly
    {
        const QString parent = temp.filePath(QStringLiteral("cancel_prompt_parent"));
        fs::create_directories(toFsPath(parent), ec);
        QVERIFY(!ec);
        const QString target = parent + QStringLiteral("/out");

        OperationWaiter waiter(runner);
        waiter.onExpansionPrompt = [&](quint64, quint64, quint64) { runner.cancel(); };
        QVERIFY(runner.startExtract(makeExtractReq(archivePath, target)));
        QVERIFY(waiter.wait(10000));
        QVERIFY(waiter.cancelledKind.has_value());
        QVERIFY(!fs::exists(toFsPath(target)));
    }
}

void GuiControllerTests::singleFileAndMixedMultiInputRoundTrip() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    OperationRunner runner;
    std::error_code ec;
    constexpr std::int64_t kBaseTimeNs = 1700000000000000000LL;

    // A: single Chinese-named file round-trip
    {
        const QString singleFileName = QStringLiteral("单文件测试.txt");
        const QString singleFilePath =
            temp.filePath(QStringLiteral("single_src/")) + singleFileName;
        const fs::path singleFileFs = toFsPath(singleFilePath);
        QVERIFY(writeUtf8Text(singleFileFs, "SeedArc 单文件打包测试：中文路径与内容\n"));
        setMtimeNs(singleFileFs, kBaseTimeNs + 500LL);

        const auto expectedBytes = readBytes(singleFileFs);
        QVERIFY(expectedBytes.has_value());
        const std::int64_t expectedMtimeNs = floorTo100Ns(readMtimeNs(singleFileFs));

        const QString archivePath = temp.filePath(QStringLiteral("单文件归档.sarc"));
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startPack(makePackReq(singleFilePath, archivePath)));
            QVERIFY(waiter.wait());
            QVERIFY(waiter.packSummary.has_value());
            QCOMPARE(waiter.packSummary->files, std::uint64_t{1});
        }

        const QString extractDir = temp.filePath(QStringLiteral("single_extract_out"));
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startExtract(makeExtractReq(archivePath, extractDir)));
            QVERIFY(waiter.wait());
            QVERIFY(waiter.extractSummary.has_value());
        }
        const auto snap = snapshotTree(toFsPath(extractDir));
        QVERIFY(snap.has_value());
        QCOMPARE(snap->files.at(singleFileName), *expectedBytes);
        QCOMPARE(snap->mtimesNs.at(singleFileName), expectedMtimeNs);
    }

    // B: mixed multi-input (files + nested directory with empty subdir)
    {
        const QString fileA = temp.filePath(QStringLiteral("mixed/a/独立文件A.txt"));
        const QString fileB = temp.filePath(QStringLiteral("mixed/b/数据B.bin"));
        const QString mixedDir = temp.filePath(QStringLiteral("mixed/c/混合目录"));
        QVERIFY(writeUtf8Text(toFsPath(fileA), "独立文件 A。\n"));
        QVERIFY(writeBytes(toFsPath(fileB), makeDeterministicBytes(16 * 1024 + 99, 701)));
        QVERIFY(writeUtf8Text(toFsPath(mixedDir) / toFsPath(QStringLiteral("子目录/说明.txt")),
                              "混合目录内部文本。\n"));
        fs::create_directories(toFsPath(mixedDir) / toFsPath(QStringLiteral("空子目录")), ec);
        QVERIFY(!ec);

        const QString archivePath = temp.filePath(QStringLiteral("混合多输入.sarc"));
        PackRequest req;
        req.inputPaths = QStringList{fileA, fileB, mixedDir};
        req.outputArchive = archivePath;
        req.compression.tierName = QStringLiteral("fastest");
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startPack(req));
            QVERIFY(waiter.wait());
            QVERIFY(waiter.packSummary.has_value());
            QCOMPARE(waiter.packSummary->files, std::uint64_t{3});
            QCOMPARE(waiter.packSummary->empty_directories, std::uint64_t{1});
        }
    }

    // C: case-colliding multi-input rejected cleanly
    {
        const QString upperFile = temp.filePath(QStringLiteral("clash_1/Alpha.txt"));
        const QString lowerFile = temp.filePath(QStringLiteral("clash_2/alpha.txt"));
        QVERIFY(writeUtf8Text(toFsPath(upperFile), "Upper\n"));
        QVERIFY(writeUtf8Text(toFsPath(lowerFile), "Lower\n"));

        const QString archivePath = temp.filePath(QStringLiteral("clash.sarc"));
        PackRequest req;
        req.inputPaths = QStringList{upperFile, lowerFile};
        req.outputArchive = archivePath;
        req.compression.tierName = QStringLiteral("fastest");

        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(req));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, ErrorCode::invalid_argument);
        QVERIFY(!fs::exists(toFsPath(archivePath)));
    }
}

void GuiControllerTests::packOptionsPassthroughAndConstraints() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    const QString srcDir = temp.filePath(QStringLiteral("passthrough_src"));
    const fs::path srcFs = toFsPath(srcDir);
    QVERIFY(writeUtf8Text(srcFs / toFsPath(QStringLiteral("文件一.txt")), "Payload 1.\n"));
    QVERIFY(writeBytes(srcFs / toFsPath(QStringLiteral("子目录/文件二.bin")),
                       makeDeterministicBytes(8 * 1024 + 17, 909)));

    OperationRunner runner;

    // 1. Pack with constrain_tier (medium + fastDecode -> Zstd recipe) + packJobs=1 + exactTimes
    const QString constrainedArchive = temp.filePath(QStringLiteral("constrained.sarc"));
    {
        PackRequest req;
        req.inputPaths = QStringList{srcDir};
        req.outputArchive = constrainedArchive;
        req.compression.tierName = QStringLiteral("medium");
        req.compression.fastDecode = true;
        req.compression.exactTimes = true;
        req.runtime.packJobs = 1u;

        const auto mediumTier = find_tier("medium");
        QVERIFY(mediumTier.has_value());
        const auto expectedConstrained =
            constrain_tier(*mediumTier, req.compression.toConstraints());
        QVERIFY(expectedConstrained.has_value());

        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(req));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.packSummary.has_value());
        QCOMPARE(waiter.packSummary->recipe, expectedConstrained->recipe);
        QCOMPARE(waiter.packSummary->jobs.workers, std::size_t{1});
        QVERIFY(!waiter.packSummary->jobs.automatic);
    }

    // 2. Verify with explicit extractJobs = 2
    {
        VerifyRequest vreq = makeVerifyReq(constrainedArchive);
        vreq.runtime.extractJobs = std::size_t{2};
        OperationWaiter waiter(runner);
        QVERIFY(runner.startVerify(vreq));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.verifySummary.has_value());
        QCOMPARE(waiter.verifySummary->files, std::uint64_t{2});
    }

    // 3. runtime.maxFiles = 1 on 2-file tree must fail with resource_limit
    {
        const QString tooManyArchive = temp.filePath(QStringLiteral("max_files_exceeded.sarc"));
        PackRequest req = makePackReq(srcDir, tooManyArchive, QStringLiteral("fastest"));
        req.runtime.maxFiles = 1;

        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(req));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, ErrorCode::resource_limit);
        QVERIFY(!fs::exists(toFsPath(tooManyArchive)));
    }

    // 4. runtime.maxOutputBytes = 1 fails extract with resource_limit
    {
        const QString limitTarget = temp.filePath(QStringLiteral("limit_extract_out"));
        ExtractRequest ereq = makeExtractReq(constrainedArchive, limitTarget);
        ereq.runtime.maxOutputBytes = std::uint64_t{1};

        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(ereq));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, ErrorCode::resource_limit);
        QVERIFY(!fs::exists(toFsPath(limitTarget)));
    }
}

void GuiControllerTests::runnerDestructionWhileRunningIsSafe() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    const QString srcDir = temp.filePath(QStringLiteral("destroy_src"));
    const fs::path srcFs = toFsPath(srcDir);
    for (int i = 0; i < 6; ++i) {
        QVERIFY(writeBytes(
            srcFs / ("blob_" + std::to_string(i) + ".bin"),
            makeDeterministicBytes(4 * 1024 * 1024, 9000ULL + static_cast<std::uint64_t>(i))));
    }
    const QString outDir = temp.filePath(QStringLiteral("destroy_out"));
    std::error_code ec;
    fs::create_directories(toFsPath(outDir), ec);
    QVERIFY(!ec);
    const QString outArchive = outDir + QStringLiteral("/aborted.sarc");

    {
        auto runner = std::make_unique<OperationRunner>();
        QVERIFY(runner->startPack(makePackReq(srcDir, outArchive, QStringLiteral("faster"))));
        QVERIFY(runner->isRunning());
        // Immediately destroy while worker is active: destructor must cancel & join cleanly.
        runner.reset();
    }
    QVERIFY(!fs::exists(toFsPath(outArchive)));
    QVERIFY(!hasSeedarcTempLeftovers(toFsPath(outDir)));
}

QTEST_GUILESS_MAIN(GuiControllerTests)

#include "gui_controller_tests.moc"
