// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive_browser_model.hpp"
#include "operation_runner.hpp"
#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"
#include "test_support.hpp"

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QtTest/QtTest>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

using seedarc::ErrorCode;
using seedarc::experimental::ArchiveDescription;
using seedarc::experimental::ArchiveListing;
using seedarc::experimental::constrain_tier;
using seedarc::experimental::describe_archive;
using seedarc::experimental::expansion_is_suspicious;
using seedarc::experimental::expansion_warn_min_bytes;
using seedarc::experimental::expansion_warn_ratio;
using seedarc::experimental::find_tier;
using seedarc::experimental::GenerationsCheck;
using seedarc::experimental::GenerationSource;
using seedarc::experimental::ListedFile;
using seedarc::experimental::PlanIssue;
using seedarc::experimental::ProgressPhase;
using seedarc::experimental::resolve_recipe;
using seedarc::experimental::SpliceSummary;
using seedarc::experimental::SplitSummary;
using seedarc::experimental::verify_archive;
using seedarc::gui::AppendRequest;
using seedarc::gui::ArchiveBrowserModel;
using seedarc::gui::ArchiveSortProxyModel;
using seedarc::gui::ConsolidateRequest;
using seedarc::gui::errorTitle;
using seedarc::gui::ExtractRequest;
using seedarc::gui::fromArchivePath;
using seedarc::gui::fromFsPath;
using seedarc::gui::OperationKind;
using seedarc::gui::OperationRunner;
using seedarc::gui::PackRequest;
using seedarc::gui::RemoveCheckRequest;
using seedarc::gui::RemoveRequest;
using seedarc::gui::SpliceCheckRequest;
using seedarc::gui::SpliceRequest;
using seedarc::gui::SplitCheckRequest;
using seedarc::gui::SplitRequest;
using seedarc::gui::toFsPath;
using seedarc::gui::VerifyRequest;
using namespace seedarc::gui::test_support;

[[nodiscard]] bool hasIssueCode(const GenerationsCheck &check, ErrorCode code) {
    return std::ranges::any_of(check.issues,
                               [code](const PlanIssue &issue) { return issue.code == code; });
}

[[nodiscard]] std::uint32_t readLe32(const std::vector<std::uint8_t> &bytes, std::size_t offset) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        v |= static_cast<std::uint32_t>(bytes[offset + i]) << (8U * i);
    }
    return v;
}

[[nodiscard]] std::uint64_t readLe64(const std::vector<std::uint8_t> &bytes, std::size_t offset) {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        v |= static_cast<std::uint64_t>(bytes[offset + i]) << (8U * i);
    }
    return v;
}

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
    void appendRoundTripUnicodeAndEmptyDir();
    void appendPathAndCaseConflict();
    void consolidateRoundTripAndExplicitRecipe();
    void cancelAppendAndConsolidateBothPhases();
    void describeArchiveAsync();
    void spliceRoundTripAndSources();
    void splitNoRecompressionByteIdentical();
    void spliceConflictPreflight();
    void splitSelectionAndValidation();
    void spliceCorruptedFrameAndTruncatedInput();
    void cancelSpliceAndSplitCleanup();
    void spliceAndSplitOutputConflict();
    void preflightCheckCancellationWins();
    void removeCheckAndExecutionRoundTrip();
    void foreignArchivesBrowseAndExtract();
    void foreignPasswordsAndRefusals();
    void foreignLegacyNames();
    void foreignPackRoundTrips();
    void takenNameKeepsTheFinishedOutput();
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

        PackRequest packCancelReq =
            makePackReq(largeSrcDir, cancelledArchive, QStringLiteral("faster"));
        packCancelReq.runtime.packJobs = 1u;
        gapTimer.start();
        heartbeat.start();
        QVERIFY(runner.startPack(packCancelReq));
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

    // B: mixed multi-input (files + nested directory with empty subdir) full round-trip
    {
        const QString fileA = temp.filePath(QStringLiteral("mixed/a/独立文件A.txt"));
        const QString fileB = temp.filePath(QStringLiteral("mixed/b/数据B.bin"));
        const QString mixedDir = temp.filePath(QStringLiteral("mixed/c/混合目录"));
        const fs::path mixedNestedFile =
            toFsPath(mixedDir) / toFsPath(QStringLiteral("子目录/说明.txt"));
        const fs::path mixedEmptySubdir = toFsPath(mixedDir) / toFsPath(QStringLiteral("空子目录"));
        QVERIFY(writeUtf8Text(toFsPath(fileA), "独立文件 A。\n"));
        QVERIFY(writeBytes(toFsPath(fileB), makeDeterministicBytes(16 * 1024 + 99, 701)));
        QVERIFY(writeUtf8Text(mixedNestedFile, "混合目录内部文本。\n"));
        fs::create_directories(mixedEmptySubdir, ec);
        QVERIFY(!ec);

        setMtimeNs(toFsPath(fileA), kBaseTimeNs + 100LL);
        setMtimeNs(toFsPath(fileB), kBaseTimeNs + 2'000'000'300LL);
        setMtimeNs(mixedNestedFile, kBaseTimeNs + 4'000'000'700LL);

        const auto bytesA = readBytes(toFsPath(fileA));
        const auto bytesB = readBytes(toFsPath(fileB));
        const auto bytesNested = readBytes(mixedNestedFile);
        QVERIFY(bytesA.has_value() && bytesB.has_value() && bytesNested.has_value());

        TreeSnapshot expectedMixed;
        expectedMixed.files.emplace(QStringLiteral("独立文件A.txt"), *bytesA);
        expectedMixed.files.emplace(QStringLiteral("数据B.bin"), *bytesB);
        expectedMixed.files.emplace(QStringLiteral("混合目录/子目录/说明.txt"), *bytesNested);
        expectedMixed.mtimesNs.emplace(QStringLiteral("独立文件A.txt"),
                                       floorTo100Ns(readMtimeNs(toFsPath(fileA))));
        expectedMixed.mtimesNs.emplace(QStringLiteral("数据B.bin"),
                                       floorTo100Ns(readMtimeNs(toFsPath(fileB))));
        expectedMixed.mtimesNs.emplace(QStringLiteral("混合目录/子目录/说明.txt"),
                                       floorTo100Ns(readMtimeNs(mixedNestedFile)));
        expectedMixed.directories.insert(QStringLiteral("混合目录"));
        expectedMixed.directories.insert(QStringLiteral("混合目录/子目录"));
        expectedMixed.directories.insert(QStringLiteral("混合目录/空子目录"));

        const QString archivePath = temp.filePath(QStringLiteral("混合多输入.sarc"));
        PackRequest req;
        req.inputPaths = QStringList{fileA, fileB, mixedDir};
        req.outputArchive = archivePath;
        req.compression.tierName = QStringLiteral("fastest");
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startPack(req));
            QVERIFY(waiter.wait());
            QVERIFY2(!waiter.failure.has_value(),
                     waiter.failure ? qPrintable(waiter.failure->message) : "");
            QVERIFY(waiter.packSummary.has_value());
            QCOMPARE(waiter.packSummary->files, std::uint64_t{3});
            QCOMPARE(waiter.packSummary->empty_directories, std::uint64_t{1});
        }

        const QString extractDir = temp.filePath(QStringLiteral("mixed_extract_out"));
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startExtract(makeExtractReq(archivePath, extractDir)));
            QVERIFY(waiter.wait());
            QVERIFY2(!waiter.failure.has_value(),
                     waiter.failure ? qPrintable(waiter.failure->message) : "");
            QVERIFY(waiter.extractSummary.has_value());
            QCOMPARE(waiter.extractSummary->files, std::uint64_t{3});
        }

        const auto mixedSnap = snapshotTree(toFsPath(extractDir));
        QVERIFY(mixedSnap.has_value());
        QCOMPARE(mixedSnap->files, expectedMixed.files);
        QCOMPARE(mixedSnap->directories, expectedMixed.directories);
        QCOMPARE(mixedSnap->mtimesNs, expectedMixed.mtimesNs);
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

void GuiControllerTests::appendRoundTripUnicodeAndEmptyDir() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;

    // 1. Build initial generation (gen 0)
    const QString gen0Dir = temp.filePath(QStringLiteral("gen0_src"));
    const fs::path gen0Fs = toFsPath(gen0Dir);
    const fs::path f0Text = gen0Fs / toFsPath(QStringLiteral("初始目录/readme.txt"));
    const fs::path f0Bin = gen0Fs / toFsPath(QStringLiteral("初始目录/二进制/blob0.bin"));
    const fs::path empty0 = gen0Fs / toFsPath(QStringLiteral("初始空目录"));
    QVERIFY(writeUtf8Text(f0Text, "SeedArc generation 0 initial file.\n初始内容第一代。\n"));
    QVERIFY(writeBytes(f0Bin, makeDeterministicBytes(32 * 1024 + 73, 101)));
    fs::create_directories(empty0, ec);
    QVERIFY(!ec);

    constexpr std::int64_t kBaseTimeNs = 1704067200000000000LL; // 2024-01-01T00:00:00Z
    setMtimeNs(f0Text, kBaseTimeNs + 300LL);
    setMtimeNs(f0Bin, kBaseTimeNs + 5'000'000'700LL);

    const auto gen0Snap = snapshotTree(gen0Fs);
    QVERIFY(gen0Snap.has_value());
    QCOMPARE(gen0Snap->files.size(), std::size_t{2});

    const QString gen0OutDir = temp.filePath(QStringLiteral("gen0_out"));
    fs::create_directories(toFsPath(gen0OutDir), ec);
    QVERIFY(!ec);
    const QString gen0Archive = gen0OutDir + QStringLiteral("/初始包.sarc");

    OperationRunner runner;
    seedarc::experimental::PackSummary gen0Summary;
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(gen0Dir, gen0Archive, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.packSummary.has_value());
        gen0Summary = *waiter.packSummary;
    }

    const auto origArchiveBytes = readBytes(toFsPath(gen0Archive));
    QVERIFY(origArchiveBytes.has_value());
    QVERIFY(!origArchiveBytes->empty());

    // 2. Build second batch (gen 1): Chinese filenames, nested file, and an empty directory
    const QString gen1Dir = temp.filePath(QStringLiteral("gen1_src"));
    const fs::path gen1Fs = toFsPath(gen1Dir);
    const fs::path f1Doc = gen1Fs / toFsPath(QStringLiteral("中文新增/说明文档.txt"));
    const fs::path f1Nested = gen1Fs / toFsPath(QStringLiteral("中文新增/嵌套/附加数据.bin"));
    const fs::path empty1 = gen1Fs / toFsPath(QStringLiteral("空目录新增"));
    QVERIFY(writeUtf8Text(f1Doc, "SeedArc 追加批次中文文档。\n包含多行 UTF-8 文本。\n"));
    QVERIFY(writeBytes(f1Nested, makeDeterministicBytes(24 * 1024 + 111, 202)));
    fs::create_directories(empty1, ec);
    QVERIFY(!ec);

    setMtimeNs(f1Doc, kBaseTimeNs + 86'400'000'000'100LL);
    setMtimeNs(f1Nested, -14'182'940'000'000'000LL + 400LL); // pre-1970 UTC

    const auto gen1Snap = snapshotTree(gen1Fs);
    QVERIFY(gen1Snap.has_value());
    QCOMPARE(gen1Snap->files.size(), std::size_t{2});

    // Expected union of gen 0 and gen 1
    TreeSnapshot expectedUnion = *gen0Snap;
    for (const auto &[path, bytes] : gen1Snap->files) {
        expectedUnion.files.emplace(path, bytes);
    }
    for (const auto &[path, mtime] : gen1Snap->mtimesNs) {
        expectedUnion.mtimesNs.emplace(path, mtime);
    }
    for (const auto &dir : gen1Snap->directories) {
        expectedUnion.directories.insert(dir);
    }

    // 3. Append with default inheritLastRecipe = true into a NEW archive
    const QString appendOutDir = temp.filePath(QStringLiteral("append_inherit_out"));
    fs::create_directories(toFsPath(appendOutDir), ec);
    QVERIFY(!ec);
    const QString twoGenArchive = appendOutDir + QStringLiteral("/两代归档.sarc");

    {
        OperationWaiter waiter(runner);
        const AppendRequest req =
            makeAppendReq(gen0Archive, QStringList{gen1Dir}, twoGenArchive, true);
        QVERIFY(runner.startAppend(req));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::Append);
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!runner.isRunning());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.appendSummary.has_value());

        const auto &summary = *waiter.appendSummary;
        QCOMPARE(summary.generation, std::uint32_t{1});
        QVERIFY(summary.recipe_from_last);
        QCOMPARE(summary.old_archive_bytes, static_cast<std::uint64_t>(origArchiveBytes->size()));
        QVERIFY(summary.added.archive_bytes > 0);
        QCOMPARE(summary.added.files, std::uint64_t{2});
        QCOMPARE(summary.added.empty_directories, std::uint64_t{2});
        QCOMPARE(summary.added.recipe, gen0Summary.recipe);
        QCOMPARE(summary.added.recipe_seed, gen0Summary.recipe_seed);
        verifyMonotonicProgress(
            waiter.progressEvents,
            {ProgressPhase::preparing, ProgressPhase::encoding, ProgressPhase::checking});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(appendOutDir)));
    }

    // Original archive must be byte-for-byte unchanged
    QCOMPARE(readBytes(toFsPath(gen0Archive)), origArchiveBytes);

    // 4. Extract 2-gen archive and verify byte-for-byte + 100 ns mtime + empty dirs
    const QString extractDir = temp.filePath(QStringLiteral("append_extracted"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(makeExtractReq(twoGenArchive, extractDir)));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.extractSummary.has_value());
        QCOMPARE(waiter.extractSummary->files, std::uint64_t{4});
    }

    const auto extractedSnap = snapshotTree(toFsPath(extractDir));
    QVERIFY(extractedSnap.has_value());
    QCOMPARE(extractedSnap->files, expectedUnion.files);
    QCOMPARE(extractedSnap->directories, expectedUnion.directories);
    QCOMPARE(extractedSnap->mtimesNs, expectedUnion.mtimesNs);
    QVERIFY(extractedSnap->directories.contains(QStringLiteral("空目录新增")));
    QVERIFY(extractedSnap->directories.contains(QStringLiteral("初始空目录")));

    // 5. Append with inheritLastRecipe = false (explicit tier) and verify via resolve_recipe
    const auto fasterTier = find_tier("faster");
    QVERIFY(fasterTier.has_value());
    const auto expectedFaster = resolve_recipe(fasterTier->recipe);
    QVERIFY(expectedFaster.has_value());

    const QString explicitOutDir = temp.filePath(QStringLiteral("append_explicit_out"));
    fs::create_directories(toFsPath(explicitOutDir), ec);
    QVERIFY(!ec);
    const QString explicitArchive = explicitOutDir + QStringLiteral("/显式配方追加.sarc");

    {
        OperationWaiter waiter(runner);
        const AppendRequest req = makeAppendReq(gen0Archive, QStringList{gen1Dir}, explicitArchive,
                                                false, QStringLiteral("faster"));
        QVERIFY(runner.startAppend(req));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.appendSummary.has_value());
        QCOMPARE(waiter.appendSummary->generation, std::uint32_t{1});
        QVERIFY(!waiter.appendSummary->recipe_from_last);
        QCOMPARE(waiter.appendSummary->added.recipe, expectedFaster->recipe);
        QCOMPARE(waiter.appendSummary->added.recipe_seed, expectedFaster->recipe_seed);
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(explicitOutDir)));
    }
    QCOMPARE(readBytes(toFsPath(gen0Archive)), origArchiveBytes);
}

void GuiControllerTests::appendPathAndCaseConflict() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;

    const QString baseSrc = temp.filePath(QStringLiteral("base_src"));
    QVERIFY(writeUtf8Text(toFsPath(baseSrc) / "docs/hello.txt", "Base hello file.\n"));
    QVERIFY(writeUtf8Text(toFsPath(baseSrc) / "root.txt", "Base root file.\n"));

    const QString baseArchive = temp.filePath(QStringLiteral("base.sarc"));
    OperationRunner runner;
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(baseSrc, baseArchive, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.packSummary.has_value());
    }

    // 1. Exact duplicate archive path -> ErrorCode::output_conflict, message names path, no output
    const QString dupSrc = temp.filePath(QStringLiteral("dup_src"));
    QVERIFY(writeUtf8Text(toFsPath(dupSrc) / "docs/hello.txt", "Duplicate path payload.\n"));

    const QString dupOutParent = temp.filePath(QStringLiteral("dup_out_parent"));
    fs::create_directories(toFsPath(dupOutParent), ec);
    QVERIFY(!ec);
    const QString dupOutArchive = dupOutParent + QStringLiteral("/should_not_exist_exact.sarc");

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startAppend(
            makeAppendReq(baseArchive, QStringList{dupSrc}, dupOutArchive, true)));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Append);
        QCOMPARE(waiter.failure->code, ErrorCode::output_conflict);
        QCOMPARE(waiter.failure->title, errorTitle(ErrorCode::output_conflict));
        QVERIFY2(waiter.failure->message.contains(QStringLiteral("docs/hello.txt")),
                 qPrintable(waiter.failure->message));
        QVERIFY(!fs::exists(toFsPath(dupOutArchive)));
        QVERIFY(isDirEmpty(toFsPath(dupOutParent)));
    }

    // 2. Case-only path conflict (docs/Hello.TXT vs docs/hello.txt) -> ErrorCode::output_conflict,
    //    nothing written
    const QString caseSrc = temp.filePath(QStringLiteral("case_src"));
    QVERIFY(writeUtf8Text(toFsPath(caseSrc) / "docs/Hello.TXT", "Case-conflicting payload.\n"));

    const QString caseOutParent = temp.filePath(QStringLiteral("case_out_parent"));
    fs::create_directories(toFsPath(caseOutParent), ec);
    QVERIFY(!ec);
    const QString caseOutArchive = caseOutParent + QStringLiteral("/should_not_exist_case.sarc");

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startAppend(
            makeAppendReq(baseArchive, QStringList{caseSrc}, caseOutArchive, true)));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Append);
        QCOMPARE(waiter.failure->code, ErrorCode::output_conflict);
        QCOMPARE(waiter.failure->title, errorTitle(ErrorCode::output_conflict));
        QVERIFY(!waiter.failure->message.isEmpty());
        qInfo("Append case-conflict core message: %s", qPrintable(waiter.failure->message));
        QVERIFY2(
            waiter.failure->message.contains(QStringLiteral("case-colliding"),
                                             Qt::CaseInsensitive) ||
                waiter.failure->message.contains(QStringLiteral("Hello.TXT"), Qt::CaseInsensitive),
            qPrintable(waiter.failure->message));
        QVERIFY(!fs::exists(toFsPath(caseOutArchive)));
        QVERIFY(isDirEmpty(toFsPath(caseOutParent)));
    }

    // 3. Existing output file conflict -> ErrorCode::output_conflict and sentinel untouched
    const QString newSrc = temp.filePath(QStringLiteral("non_conflicting_src"));
    QVERIFY(writeUtf8Text(toFsPath(newSrc) / "fresh.txt", "Fresh payload.\n"));
    const QString existingOut = temp.filePath(QStringLiteral("existing_append_target.sarc"));
    QVERIFY(writeUtf8Text(toFsPath(existingOut), "SENTINEL_APPEND_OUTPUT_CONFLICT"));
    const auto sentinelBytes = readBytes(toFsPath(existingOut));
    QVERIFY(sentinelBytes.has_value());

    {
        OperationWaiter waiter(runner);
        QVERIFY(
            runner.startAppend(makeAppendReq(baseArchive, QStringList{newSrc}, existingOut, true)));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Append);
        QCOMPARE(waiter.failure->code, ErrorCode::output_conflict);
        QCOMPARE(readBytes(toFsPath(existingOut)), sentinelBytes);
    }
}

void GuiControllerTests::consolidateRoundTripAndExplicitRecipe() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;

    constexpr std::int64_t kBaseTimeNs = 1710000000000000000LL;

    // 1. Build a 2-generation archive with Chinese filenames, binary data, and empty directories
    const QString gen0Dir = temp.filePath(QStringLiteral("cons_gen0_src"));
    const fs::path gen0Fs = toFsPath(gen0Dir);
    const fs::path g0File = gen0Fs / toFsPath(QStringLiteral("基础目录/说明0.txt"));
    const fs::path g0Bin = gen0Fs / toFsPath(QStringLiteral("基础目录/数据0.bin"));
    const fs::path g0Empty = gen0Fs / toFsPath(QStringLiteral("基础目录/空子目录0"));
    QVERIFY(writeUtf8Text(g0File, "Consolidate test gen 0 中文文本。\n"));
    QVERIFY(writeBytes(g0Bin, makeDeterministicBytes(40 * 1024 + 19, 303)));
    fs::create_directories(g0Empty, ec);
    QVERIFY(!ec);
    setMtimeNs(g0File, kBaseTimeNs + 200LL);
    setMtimeNs(g0Bin, kBaseTimeNs + 3'000'000'600LL);

    const QString gen1Dir = temp.filePath(QStringLiteral("cons_gen1_src"));
    const fs::path gen1Fs = toFsPath(gen1Dir);
    const fs::path g1File = gen1Fs / toFsPath(QStringLiteral("新增目录/中文文档1.txt"));
    const fs::path g1Bin = gen1Fs / toFsPath(QStringLiteral("新增目录/子层/数据1.bin"));
    const fs::path g1Empty = gen1Fs / toFsPath(QStringLiteral("新增空目录1"));
    QVERIFY(writeUtf8Text(g1File, "Consolidate test gen 1 中文追加文本。\n"));
    QVERIFY(writeBytes(g1Bin, makeDeterministicBytes(28 * 1024 + 55, 404)));
    fs::create_directories(g1Empty, ec);
    QVERIFY(!ec);
    setMtimeNs(g1File, kBaseTimeNs + 7'000'000'900LL);
    setMtimeNs(g1Bin, kBaseTimeNs - 50'000'000'000LL + 100LL);

    OperationRunner runner;
    const QString gen0Archive = temp.filePath(QStringLiteral("cons_gen0.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(gen0Dir, gen0Archive, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.packSummary.has_value());
    }

    const QString twoGenArchive = temp.filePath(QStringLiteral("cons_two_gen.sarc"));
    seedarc::experimental::AppendSummary gen1Summary;
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startAppend(makeAppendReq(gen0Archive, QStringList{gen1Dir}, twoGenArchive,
                                                 false, QStringLiteral("faster"))));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.appendSummary.has_value());
        gen1Summary = *waiter.appendSummary;
    }

    const auto twoGenBytes = readBytes(toFsPath(twoGenArchive));
    QVERIFY(twoGenBytes.has_value());

    // Extract pre-consolidate archive as ground truth
    const QString preExtractDir = temp.filePath(QStringLiteral("cons_pre_extract"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(makeExtractReq(twoGenArchive, preExtractDir)));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.extractSummary.has_value());
    }
    const auto preSnap = snapshotTree(toFsPath(preExtractDir));
    QVERIFY(preSnap.has_value());
    QCOMPARE(preSnap->files.size(), std::size_t{4});
    QVERIFY(preSnap->directories.contains(QStringLiteral("基础目录/空子目录0")));
    QVERIFY(preSnap->directories.contains(QStringLiteral("新增空目录1")));

    // 2. Consolidate with inheritLastRecipe = true
    const QString inheritOutDir = temp.filePath(QStringLiteral("cons_inherit_out"));
    fs::create_directories(toFsPath(inheritOutDir), ec);
    QVERIFY(!ec);
    const QString inheritArchive = inheritOutDir + QStringLiteral("/整理沿用.sarc");

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startConsolidate(makeConsolidateReq(twoGenArchive, inheritArchive, true)));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::Consolidate);
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!runner.isRunning());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.consolidateSummary.has_value());

        const auto &summary = *waiter.consolidateSummary;
        QCOMPARE(summary.generations_before, std::uint32_t{2});
        QCOMPARE(summary.archive_bytes_before, static_cast<std::uint64_t>(twoGenBytes->size()));
        QVERIFY(summary.recipe_from_last);
        QVERIFY(summary.leftover.empty());
        QCOMPARE(summary.packed.recipe, gen1Summary.added.recipe);
        QCOMPARE(summary.packed.recipe_seed, gen1Summary.added.recipe_seed);
        verifyMonotonicProgress(
            waiter.progressEvents,
            {ProgressPhase::preparing, ProgressPhase::encoding, ProgressPhase::checking});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(inheritOutDir)));
    }

    // Source 2-gen archive must remain byte-for-byte unchanged
    QCOMPARE(readBytes(toFsPath(twoGenArchive)), twoGenBytes);

    const auto inheritDesc = describe_archive(toFsPath(inheritArchive));
    QVERIFY(inheritDesc.has_value());
    QCOMPARE(inheritDesc->generations.size(), std::size_t{1});

    const QString postExtractDir = temp.filePath(QStringLiteral("cons_post_extract"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(makeExtractReq(inheritArchive, postExtractDir)));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.extractSummary.has_value());
    }
    const auto postSnap = snapshotTree(toFsPath(postExtractDir));
    QVERIFY(postSnap.has_value());
    QCOMPARE(postSnap->files, preSnap->files);
    QCOMPARE(postSnap->directories, preSnap->directories);
    QCOMPARE(postSnap->mtimesNs, preSnap->mtimesNs);

    // 3. Consolidate with inheritLastRecipe = false + explicit tier (fastest) & verify via
    //    resolve_recipe
    const auto fastestTier = find_tier("fastest");
    QVERIFY(fastestTier.has_value());
    const auto expectedFastest = resolve_recipe(fastestTier->recipe);
    QVERIFY(expectedFastest.has_value());

    const QString explicitOutDir = temp.filePath(QStringLiteral("cons_explicit_out"));
    fs::create_directories(toFsPath(explicitOutDir), ec);
    QVERIFY(!ec);
    const QString explicitArchive = explicitOutDir + QStringLiteral("/整理指定档位.sarc");

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startConsolidate(
            makeConsolidateReq(twoGenArchive, explicitArchive, false, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.consolidateSummary.has_value());

        const auto &summary = *waiter.consolidateSummary;
        QCOMPARE(summary.generations_before, std::uint32_t{2});
        QVERIFY(!summary.recipe_from_last);
        QVERIFY(summary.leftover.empty());
        QCOMPARE(summary.packed.recipe, expectedFastest->recipe);
        QCOMPARE(summary.packed.recipe_seed, expectedFastest->recipe_seed);
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(explicitOutDir)));
    }

    const auto explicitDesc = describe_archive(toFsPath(explicitArchive));
    QVERIFY(explicitDesc.has_value());
    QCOMPARE(explicitDesc->generations.size(), std::size_t{1});

    // 4. Consolidate with inheritLastRecipe = false + explicit custom canonical recipe
    const auto mediumTier = find_tier("medium");
    QVERIFY(mediumTier.has_value());
    seedarc::experimental::Constraints fastConstraints;
    fastConstraints.fast_decode = true;
    const auto constrained = constrain_tier(*mediumTier, fastConstraints);
    QVERIFY(constrained.has_value());
    const auto expectedCustom = resolve_recipe(constrained->recipe);
    QVERIFY(expectedCustom.has_value());

    const QString customArchive = explicitOutDir + QStringLiteral("/整理自定义配方.sarc");
    {
        OperationWaiter waiter(runner);
        ConsolidateRequest req = makeConsolidateReq(twoGenArchive, customArchive, false);
        req.compression.customRecipeOrSeed = fromArchivePath(constrained->recipe);
        QVERIFY(runner.startConsolidate(req));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.consolidateSummary.has_value());
        QCOMPARE(waiter.consolidateSummary->packed.recipe, expectedCustom->recipe);
        QCOMPARE(waiter.consolidateSummary->packed.recipe_seed, expectedCustom->recipe_seed);
        QVERIFY(waiter.consolidateSummary->leftover.empty());
    }
}

void GuiControllerTests::cancelAppendAndConsolidateBothPhases() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;

    // Build a 2-gen dataset (~34 MiB + 280 small files) so both extraction (single-threaded disk
    // staging + re-read check) and repacking take measurable time while completing quickly.
    const QString g0Dir = temp.filePath(QStringLiteral("cancel_g0_src"));
    const fs::path g0Fs = toFsPath(g0Dir);
    for (int i = 0; i < 4; ++i) {
        const fs::path p =
            g0Fs / toFsPath(QStringLiteral("g0_chunk_%1.bin").arg(i, 2, 10, QLatin1Char('0')));
        QVERIFY(writeBytes(
            p, makeDeterministicBytes(4 * 1024 * 1024, 11000ULL + static_cast<std::uint64_t>(i))));
    }
    for (int i = 0; i < 140; ++i) {
        const fs::path p =
            g0Fs / toFsPath(QStringLiteral("g0_many/f_%1.dat").arg(i, 3, 10, QLatin1Char('0')));
        QVERIFY(writeBytes(
            p, makeDeterministicBytes(8 * 1024, 12000ULL + static_cast<std::uint64_t>(i))));
    }

    const QString g1Dir = temp.filePath(QStringLiteral("cancel_g1_src"));
    const fs::path g1Fs = toFsPath(g1Dir);
    for (int i = 0; i < 4; ++i) {
        const fs::path p =
            g1Fs / toFsPath(QStringLiteral("g1_chunk_%1.bin").arg(i, 2, 10, QLatin1Char('0')));
        QVERIFY(writeBytes(
            p, makeDeterministicBytes(4 * 1024 * 1024, 21000ULL + static_cast<std::uint64_t>(i))));
    }
    for (int i = 0; i < 140; ++i) {
        const fs::path p =
            g1Fs / toFsPath(QStringLiteral("g1_many/f_%1.dat").arg(i, 3, 10, QLatin1Char('0')));
        QVERIFY(writeBytes(
            p, makeDeterministicBytes(8 * 1024, 22000ULL + static_cast<std::uint64_t>(i))));
    }

    const QString g2Dir = temp.filePath(QStringLiteral("cancel_g2_src"));
    const fs::path g2Fs = toFsPath(g2Dir);
    for (int i = 0; i < 4; ++i) {
        const fs::path p =
            g2Fs / toFsPath(QStringLiteral("g2_chunk_%1.bin").arg(i, 2, 10, QLatin1Char('0')));
        QVERIFY(writeBytes(
            p, makeDeterministicBytes(4 * 1024 * 1024, 31000ULL + static_cast<std::uint64_t>(i))));
    }

    OperationRunner runner;
    const QString g0Archive = temp.filePath(QStringLiteral("cancel_g0.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(g0Dir, g0Archive, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait(120000));
        QVERIFY(waiter.packSummary.has_value());
    }

    const QString twoGenArchive = temp.filePath(QStringLiteral("cancel_two_gen.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(
            runner.startAppend(makeAppendReq(g0Archive, QStringList{g1Dir}, twoGenArchive, true)));
        QVERIFY(waiter.wait(120000));
        QVERIFY(waiter.appendSummary.has_value());
    }

    // (a) Append cancellation: cancel when progressChanged fires -> zero new entries in output dir
    {
        const QString outParent = temp.filePath(QStringLiteral("append_cancel_out"));
        fs::create_directories(toFsPath(outParent), ec);
        QVERIFY(!ec);
        const QString outArchive = outParent + QStringLiteral("/aborted_append.sarc");

        OperationWaiter waiter(runner);
        bool cancelRequested = false;
        ProgressPhase cancelPhase = ProgressPhase::preparing;
        QElapsedTimer elapsed;
        waiter.onProgress = [&](ProgressPhase phase, quint64 /*done*/, quint64 /*total*/) {
            if (!cancelRequested && phase == ProgressPhase::encoding) {
                cancelRequested = true;
                cancelPhase = phase;
                runner.cancel();
            }
        };

        AppendRequest req = makeAppendReq(twoGenArchive, QStringList{g2Dir}, outArchive, false,
                                          QStringLiteral("faster"));
        req.runtime.packJobs = 1u;
        elapsed.start();
        QVERIFY(runner.startAppend(req));
        QVERIFY(waiter.wait(120000));
        const qint64 elapsedMs = elapsed.elapsed();

        qInfo("Append cancel: elapsed=%lld ms, progressEvents=%zu, phase=%u",
              static_cast<long long>(elapsedMs), waiter.progressEvents.size(),
              static_cast<unsigned>(cancelPhase));

        QVERIFY(cancelRequested);
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Append);
        QVERIFY(!fs::exists(toFsPath(outArchive)));
        QVERIFY(isDirEmpty(toFsPath(outParent)));
    }

    // (b) Consolidate cancellation during extraction phase (BEFORE any progressChanged arrives)
    {
        const QString outParent = temp.filePath(QStringLiteral("consolidate_extract_cancel_out"));
        fs::create_directories(toFsPath(outParent), ec);
        QVERIFY(!ec);
        const fs::path outParentFs = toFsPath(outParent);
        const QString outArchive = outParent + QStringLiteral("/aborted_cons_extract.sarc");

        OperationWaiter waiter(runner);
        bool cancelRequested = false;
        bool sawZeroProgressBeforeCancel = false;
        bool sawStagingDirBeforeCancel = false;
        QElapsedTimer elapsed;

        QTimer pollTimer;
        pollTimer.setInterval(2);
        QObject::connect(&pollTimer, &QTimer::timeout, [&]() {
            if (cancelRequested) {
                return;
            }
            const bool stagingPresent = !isDirEmpty(outParentFs);
            if (stagingPresent || elapsed.elapsed() >= 15000) {
                cancelRequested = true;
                sawStagingDirBeforeCancel = stagingPresent;
                sawZeroProgressBeforeCancel = waiter.progressEvents.empty();
                pollTimer.stop();
                runner.cancel();
            }
        });

        ConsolidateRequest req =
            makeConsolidateReq(twoGenArchive, outArchive, false, QStringLiteral("faster"));
        req.runtime.packJobs = 1u;
        elapsed.start();
        pollTimer.start();
        QVERIFY(runner.startConsolidate(req));
        QVERIFY(waiter.wait(120000));
        pollTimer.stop();
        const qint64 elapsedMs = elapsed.elapsed();

        qInfo("Consolidate extract-phase cancel: elapsed=%lld ms, sawStaging=%d, "
              "sawZeroProgressBeforeCancel=%d, totalProgressEvents=%zu",
              static_cast<long long>(elapsedMs), sawStagingDirBeforeCancel ? 1 : 0,
              sawZeroProgressBeforeCancel ? 1 : 0, waiter.progressEvents.size());

        QVERIFY2(
            sawStagingDirBeforeCancel,
            "Consolidate extraction-phase cancel must observe staging directory before cancel");
        QVERIFY2(sawZeroProgressBeforeCancel,
                 "Consolidate extraction-phase cancel must trigger before any progressChanged");
        QVERIFY2(waiter.progressEvents.empty(),
                 "No repacking progressChanged should arrive when cancelled during extraction");
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Consolidate);
        QVERIFY(!fs::exists(toFsPath(outArchive)));
        QVERIFY(isDirEmpty(outParentFs));
    }

    // (c) Consolidate cancellation during repacking phase (after progressChanged fires)
    {
        const QString outParent = temp.filePath(QStringLiteral("consolidate_repack_cancel_out"));
        fs::create_directories(toFsPath(outParent), ec);
        QVERIFY(!ec);
        const fs::path outParentFs = toFsPath(outParent);
        const QString outArchive = outParent + QStringLiteral("/aborted_cons_repack.sarc");

        OperationWaiter waiter(runner);
        bool sawRepackProgress = false;
        bool cancelRequested = false;
        ProgressPhase cancelPhase = ProgressPhase::preparing;
        QElapsedTimer elapsed;
        qint64 cancelAtMs = 0;

        waiter.onProgress = [&](ProgressPhase phase, quint64 /*done*/, quint64 /*total*/) {
            if (!cancelRequested &&
                (phase == ProgressPhase::preparing || phase == ProgressPhase::encoding)) {
                sawRepackProgress = true;
                if (phase == ProgressPhase::encoding) {
                    cancelRequested = true;
                    cancelPhase = phase;
                    cancelAtMs = elapsed.elapsed();
                    runner.cancel();
                }
            }
        };

        ConsolidateRequest req =
            makeConsolidateReq(twoGenArchive, outArchive, false, QStringLiteral("faster"));
        req.runtime.packJobs = 1u;
        elapsed.start();
        QVERIFY(runner.startConsolidate(req));
        QVERIFY(waiter.wait(120000));
        const qint64 elapsedMs = elapsed.elapsed();

        qInfo("Consolidate repack-phase cancel: cancelAt=%lld ms, total=%lld ms, "
              "progressEvents=%zu, phase=%u",
              static_cast<long long>(cancelAtMs), static_cast<long long>(elapsedMs),
              waiter.progressEvents.size(), static_cast<unsigned>(cancelPhase));

        QVERIFY2(sawRepackProgress && cancelRequested,
                 "Consolidate repack-phase cancel must trigger on repacking progressChanged");
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Consolidate);
        QVERIFY(!fs::exists(toFsPath(outArchive)));
        QVERIFY(isDirEmpty(outParentFs));
    }
}

void GuiControllerTests::describeArchiveAsync() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    const QString g0Dir = temp.filePath(QStringLiteral("desc_g0"));
    QVERIFY(writeUtf8Text(toFsPath(g0Dir) / "a.txt", "Describe gen 0.\n"));
    const QString g1Dir = temp.filePath(QStringLiteral("desc_g1"));
    QVERIFY(writeUtf8Text(toFsPath(g1Dir) / toFsPath(QStringLiteral("中文/b.txt")),
                          "Describe gen 1 中文.\n"));

    OperationRunner runner;
    const QString g0Archive = temp.filePath(QStringLiteral("desc_g0.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(g0Dir, g0Archive, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.packSummary.has_value());
    }

    const QString twoGenArchive = temp.filePath(QStringLiteral("desc_two_gen.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startAppend(makeAppendReq(g0Archive, QStringList{g1Dir}, twoGenArchive,
                                                 false, QStringLiteral("faster"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.appendSummary.has_value());
    }

    const auto directDesc = describe_archive(toFsPath(twoGenArchive));
    QVERIFY(directDesc.has_value());
    QCOMPARE(directDesc->generations.size(), std::size_t{2});

    // 1. Valid multi-gen archive describe via OperationRunner::startDescribe
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startDescribe(twoGenArchive));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::Describe);
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.description.has_value());
        QCOMPARE(waiter.describedArchivePath.value_or(QString{}), twoGenArchive);

        const auto &desc = *waiter.description;
        QCOMPARE(desc.archive_bytes, directDesc->archive_bytes);
        QCOMPARE(desc.files, directDesc->files);
        QCOMPARE(desc.empty_directories, directDesc->empty_directories);
        QCOMPARE(desc.expanded_bytes, directDesc->expanded_bytes);
        QCOMPARE(desc.recipe, directDesc->recipe);
        QCOMPARE(desc.recipe_seed, directDesc->recipe_seed);
        QCOMPARE(desc.generations.size(), directDesc->generations.size());
        for (std::size_t i = 0; i < desc.generations.size(); ++i) {
            QCOMPARE(desc.generations[i].index, directDesc->generations[i].index);
            QCOMPARE(desc.generations[i].files, directDesc->generations[i].files);
            QCOMPARE(desc.generations[i].frames, directDesc->generations[i].frames);
            QCOMPARE(desc.generations[i].raw_bytes, directDesc->generations[i].raw_bytes);
            QCOMPARE(desc.generations[i].recipe, directDesc->generations[i].recipe);
            QCOMPARE(desc.generations[i].recipe_seed, directDesc->generations[i].recipe_seed);
        }
    }

    // 2. Corrupted archive from tests/golden/v1-bad/ (open-stage failure)
    const fs::path badDir = toFsPath(QString::fromUtf8(SEEDARC_BAD_SAMPLES_DIR));
    const fs::path casesFile = badDir / "cases.tsv";
    QVERIFY(fs::exists(casesFile));
    std::ifstream in(casesFile);
    QVERIFY(static_cast<bool>(in));

    QString openBadArchive;
    ErrorCode expectedBadCode = ErrorCode::malformed_archive;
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
        if (fields.size() == 4 && fields[1] == "open") {
            const auto code = parseErrorCode(fields[2]);
            QVERIFY(code.has_value());
            openBadArchive = fromFsPath(
                badDir / toFsPath(QString::fromUtf8(fields[0].data(),
                                                    static_cast<qsizetype>(fields[0].size()))));
            expectedBadCode = *code;
            break;
        }
    }
    QVERIFY(!openBadArchive.isEmpty());

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startDescribe(openBadArchive));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Describe);
        QCOMPARE(waiter.failure->code, expectedBadCode);
    }

    // 3. Empty path fails cleanly with invalid_argument
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startDescribe(QString{}));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Describe);
        QCOMPARE(waiter.failure->code, ErrorCode::invalid_argument);
    }
}

void GuiControllerTests::spliceRoundTripAndSources() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;

    constexpr std::int64_t kBaseTimeNs = 1715000000000000000LL;

    // 1. Pack archive A (fastest) with files + empty directory "empty_a"
    const QString srcADir = temp.filePath(QStringLiteral("splice_a_src"));
    const fs::path srcAFs = toFsPath(srcADir);
    const fs::path fileA1 = srcAFs / "alpha/readme_a.txt";
    const fs::path fileA2 = srcAFs / "alpha/nested/data_a.bin";
    const fs::path emptyA = srcAFs / "empty_a";
    QVERIFY(writeUtf8Text(fileA1, "SeedArc splice archive A text payload.\nLine 2.\n"));
    QVERIFY(writeBytes(fileA2, makeDeterministicBytes(32 * 1024 + 19, 1001)));
    fs::create_directories(emptyA, ec);
    QVERIFY(!ec);
    setMtimeNs(fileA1, kBaseTimeNs + 100LL);
    setMtimeNs(fileA2, kBaseTimeNs + 2'000'000'300LL);

    const auto snapA = snapshotTree(srcAFs);
    QVERIFY(snapA.has_value());
    QCOMPARE(snapA->files.size(), std::size_t{2});

    // 2. Pack archive B (faster, different tier) with distinct files including Chinese names
    const QString srcBDir = temp.filePath(QStringLiteral("splice_b_src"));
    const fs::path srcBFs = toFsPath(srcBDir);
    const fs::path fileB1 = srcBFs / toFsPath(QStringLiteral("中文目录/说明文档.txt"));
    const fs::path fileB2 = srcBFs / toFsPath(QStringLiteral("中文目录/子目录/二进制数据.bin"));
    QVERIFY(writeUtf8Text(fileB1, "SeedArc 拼包归档 B 中文说明。\n保留原始配方不重压。\n"));
    QVERIFY(writeBytes(fileB2, makeDeterministicBytes(28 * 1024 + 77, 2002)));
    setMtimeNs(fileB1, kBaseTimeNs + 5'000'000'500LL);
    setMtimeNs(fileB2, kBaseTimeNs + 9'000'000'900LL);

    const auto snapB = snapshotTree(srcBFs);
    QVERIFY(snapB.has_value());
    QCOMPARE(snapB->files.size(), std::size_t{2});

    TreeSnapshot expectedUnion = *snapA;
    for (const auto &[path, bytes] : snapB->files) {
        expectedUnion.files.emplace(path, bytes);
    }
    for (const auto &[path, mtime] : snapB->mtimesNs) {
        expectedUnion.mtimesNs.emplace(path, mtime);
    }
    for (const auto &dir : snapB->directories) {
        expectedUnion.directories.insert(dir);
    }

    OperationRunner runner;
    const QString archiveA = temp.filePath(QStringLiteral("archive_a.sarc"));
    const QString archiveB = temp.filePath(QStringLiteral("archive_b.sarc"));
    seedarc::experimental::PackSummary packSummaryA;
    seedarc::experimental::PackSummary packSummaryB;

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(srcADir, archiveA, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.packSummary.has_value());
        packSummaryA = *waiter.packSummary;
    }
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(srcBDir, archiveB, QStringLiteral("faster"))));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.packSummary.has_value());
        packSummaryB = *waiter.packSummary;
    }
    QVERIFY(packSummaryA.recipe != packSummaryB.recipe);

    const auto origBytesA = readBytes(toFsPath(archiveA));
    const auto origBytesB = readBytes(toFsPath(archiveB));
    QVERIFY(origBytesA.has_value() && origBytesB.has_value());

    const QString spliceOutDir = temp.filePath(QStringLiteral("splice_out_dir"));
    fs::create_directories(toFsPath(spliceOutDir), ec);
    QVERIFY(!ec);
    const QString splicedArchive = spliceOutDir + QStringLiteral("/spliced_ab.sarc");
    const QStringList inputArchives{archiveA, archiveB};

    // 3. Preflight check via startCheckSplice
    GenerationsCheck checkResult;
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startCheckSplice(makeSpliceCheckReq(inputArchives, splicedArchive)));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::CheckSplice);
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!runner.isRunning());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.spliceCheck.has_value());
        QCOMPARE(waiter.checkedSpliceArchives.value_or(QStringList{}), inputArchives);
        QCOMPARE(waiter.checkedSpliceOutput.value_or(QString{}), splicedArchive);

        checkResult = *waiter.spliceCheck;
        QVERIFY(checkResult.ok());
        QCOMPARE(checkResult.path_conflicts, std::uint64_t{0});
        QCOMPARE(checkResult.generations.size(), std::size_t{2});
        QCOMPARE(checkResult.generations[0].input, std::uint32_t{0});
        QCOMPARE(checkResult.generations[0].generation, std::uint32_t{0});
        QCOMPARE(checkResult.generations[1].input, std::uint32_t{1});
        QCOMPARE(checkResult.generations[1].generation, std::uint32_t{0});
        QCOMPARE(checkResult.files, std::uint64_t{4});
        QCOMPARE(checkResult.empty_directories, std::uint64_t{1});
        QVERIFY(checkResult.bytes_before_trailer > 0);
        // Preflight is read-only and must write nothing
        QVERIFY(!fs::exists(toFsPath(splicedArchive)));
        QVERIFY(isDirEmpty(toFsPath(spliceOutDir)));
    }

    // 4. Execute splice via startSplice
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(inputArchives, splicedArchive)));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::Splice);
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!runner.isRunning());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.spliceSummary.has_value());

        const SpliceSummary &summary = *waiter.spliceSummary;
        QCOMPARE(summary.generations.size(), std::size_t{2});
        QCOMPARE(summary.generations[0].input, std::uint32_t{0});
        QCOMPARE(summary.generations[0].generation, std::uint32_t{0});
        QCOMPARE(summary.generations[1].input, std::uint32_t{1});
        QCOMPARE(summary.generations[1].generation, std::uint32_t{0});
        QCOMPARE(summary.files, std::uint64_t{4});
        QCOMPARE(summary.empty_directories, std::uint64_t{1});
        QVERIFY(summary.archive_bytes > checkResult.bytes_before_trailer);
        QCOMPARE(summary.input_archive_bytes,
                 static_cast<std::uint64_t>(origBytesA->size() + origBytesB->size()));
        verifyMonotonicProgress(waiter.progressEvents,
                                {ProgressPhase::decoding, ProgressPhase::checking});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(spliceOutDir)));
    }

    // Input archives must remain byte-for-byte untouched
    QCOMPARE(readBytes(toFsPath(archiveA)), origBytesA);
    QCOMPARE(readBytes(toFsPath(archiveB)), origBytesB);

    // 5. describe_archive confirms 2 generations with exact original recipes preserved
    const auto desc = describe_archive(toFsPath(splicedArchive));
    QVERIFY(desc.has_value());
    QCOMPARE(desc->generations.size(), std::size_t{2});
    QCOMPARE(desc->generations[0].index, std::uint32_t{0});
    QCOMPARE(desc->generations[0].recipe, packSummaryA.recipe);
    QCOMPARE(desc->generations[0].recipe_seed, packSummaryA.recipe_seed);
    QCOMPARE(desc->generations[1].index, std::uint32_t{1});
    QCOMPARE(desc->generations[1].recipe, packSummaryB.recipe);
    QCOMPARE(desc->generations[1].recipe_seed, packSummaryB.recipe_seed);
    QCOMPARE(desc->files, std::uint64_t{4});
    QCOMPARE(desc->empty_directories, std::uint64_t{1});

    // 6. Extract spliced archive and verify byte-for-byte union of A and B + empty_a preserved
    const QString extractDir = temp.filePath(QStringLiteral("spliced_extracted"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(makeExtractReq(splicedArchive, extractDir)));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.extractSummary.has_value());
        QCOMPARE(waiter.extractSummary->files, std::uint64_t{4});
    }

    const auto extractedSnap = snapshotTree(toFsPath(extractDir));
    QVERIFY(extractedSnap.has_value());
    QCOMPARE(extractedSnap->files, expectedUnion.files);
    QCOMPARE(extractedSnap->directories, expectedUnion.directories);
    QCOMPARE(extractedSnap->mtimesNs, expectedUnion.mtimesNs);
    QVERIFY(extractedSnap->directories.contains(QStringLiteral("empty_a")));
}

void GuiControllerTests::splitNoRecompressionByteIdentical() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;

    // Build archive A (fastest, with empty dir) and archive B (faster, with Chinese files)
    const QString srcADir = temp.filePath(QStringLiteral("b2_src_a"));
    const fs::path srcAFs = toFsPath(srcADir);
    QVERIFY(writeUtf8Text(srcAFs / "a_root/doc_a.txt", "Archive A content for B2 test.\n"));
    QVERIFY(writeBytes(srcAFs / "a_root/bin_a.dat", makeDeterministicBytes(24 * 1024 + 13, 3001)));
    fs::create_directories(srcAFs / "empty_a", ec);
    QVERIFY(!ec);

    const QString srcBDir = temp.filePath(QStringLiteral("b2_src_b"));
    const fs::path srcBFs = toFsPath(srcBDir);
    QVERIFY(writeUtf8Text(srcBFs / toFsPath(QStringLiteral("中文分包/文档_b.txt")),
                          "Archive B 中文内容：拆包不重压逐字节校验。\n"));
    QVERIFY(writeBytes(srcBFs / toFsPath(QStringLiteral("中文分包/块数据_b.bin")),
                       makeDeterministicBytes(40 * 1024 + 51, 3002)));

    OperationRunner runner;
    const QString archiveA = temp.filePath(QStringLiteral("b2_a.sarc"));
    const QString archiveB = temp.filePath(QStringLiteral("b2_b.sarc"));
    const QString splicedArchive = temp.filePath(QStringLiteral("b2_spliced.sarc"));

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(srcADir, archiveA, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.packSummary.has_value());
    }
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(srcBDir, archiveB, QStringLiteral("faster"))));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.packSummary.has_value());
    }
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(QStringList{archiveA, archiveB}, splicedArchive)));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.spliceSummary.has_value());
    }

    const auto origBytesB = readBytes(toFsPath(archiveB));
    const auto splicedBytes = readBytes(toFsPath(splicedArchive));
    QVERIFY(origBytesB.has_value() && !origBytesB->empty());
    QVERIFY(splicedBytes.has_value() && !splicedBytes->empty());

    // 1. Split generation {1} -> must be byte-for-byte identical to original archive B
    const QString splitBOutDir = temp.filePath(QStringLiteral("b2_split_b_dir"));
    fs::create_directories(toFsPath(splitBOutDir), ec);
    QVERIFY(!ec);
    const QString splitBPath = splitBOutDir + QStringLiteral("/split_gen1.sarc");
    const QList<std::uint32_t> onlyGen1{1u};

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startCheckSplit(makeSplitCheckReq(splicedArchive, onlyGen1, splitBPath)));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::CheckSplit);
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.splitCheck.has_value());
        QCOMPARE(waiter.checkedSplitArchive.value_or(QString{}), splicedArchive);
        QCOMPARE(waiter.checkedSplitGenerations.value_or(QList<std::uint32_t>{}), onlyGen1);
        QCOMPARE(waiter.checkedSplitOutput.value_or(QString{}), splitBPath);
        QVERIFY(waiter.splitCheck->ok());
        QCOMPARE(waiter.splitCheck->generations.size(), std::size_t{1});
        QCOMPARE(waiter.splitCheck->generations[0].input, std::uint32_t{0});
        QCOMPARE(waiter.splitCheck->generations[0].generation, std::uint32_t{1});
        QVERIFY(waiter.splitCheck->bytes_before_trailer > 0);
        QVERIFY(isDirEmpty(toFsPath(splitBOutDir)));
    }
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startSplit(makeSplitReq(splicedArchive, onlyGen1, splitBPath)));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::Split);
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.splitSummary.has_value());
        QCOMPARE(waiter.splitSummary->generations.size(), std::size_t{1});
        QCOMPARE(waiter.splitSummary->generations[0].input, std::uint32_t{0});
        QCOMPARE(waiter.splitSummary->generations[0].generation, std::uint32_t{1});
        verifyMonotonicProgress(waiter.progressEvents,
                                {ProgressPhase::decoding, ProgressPhase::checking});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(splitBOutDir)));
    }

    const auto splitGen1Bytes = readBytes(toFsPath(splitBPath));
    QVERIFY(splitGen1Bytes.has_value());
    QCOMPARE(*splitGen1Bytes, *origBytesB);

    // 2. Split ALL generations {0, 1} -> must be byte-for-byte identical to spliced archive
    const QString splitAllOutDir = temp.filePath(QStringLiteral("b2_split_all_dir"));
    fs::create_directories(toFsPath(splitAllOutDir), ec);
    QVERIFY(!ec);
    const QString splitAllPath = splitAllOutDir + QStringLiteral("/split_all.sarc");
    const QList<std::uint32_t> allGens{0u, 1u};

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startCheckSplit(makeSplitCheckReq(splicedArchive, allGens, splitAllPath)));
        QVERIFY(waiter.wait());
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.splitCheck.has_value());
        QVERIFY(waiter.splitCheck->ok());
        QCOMPARE(waiter.splitCheck->generations.size(), std::size_t{2});
        QVERIFY(isDirEmpty(toFsPath(splitAllOutDir)));
    }
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startSplit(makeSplitReq(splicedArchive, allGens, splitAllPath)));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.splitSummary.has_value());
        QCOMPARE(waiter.splitSummary->generations.size(), std::size_t{2});
        QCOMPARE(waiter.splitSummary->generations[0].generation, std::uint32_t{0});
        QCOMPARE(waiter.splitSummary->generations[1].generation, std::uint32_t{1});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(splitAllOutDir)));
    }

    const auto splitAllBytes = readBytes(toFsPath(splitAllPath));
    QVERIFY(splitAllBytes.has_value());
    QCOMPARE(*splitAllBytes, *splicedBytes);
    QCOMPARE(readBytes(toFsPath(splicedArchive)), splicedBytes);
}

void GuiControllerTests::spliceConflictPreflight() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;
    OperationRunner runner;

    // Pair 1: exact duplicate paths (2 colliding paths)
    const QString src1A = temp.filePath(QStringLiteral("conf_exact_a"));
    const QString src1B = temp.filePath(QStringLiteral("conf_exact_b"));
    QVERIFY(writeUtf8Text(toFsPath(src1A) / "docs/hello.txt", "Exact A hello\n"));
    QVERIFY(writeUtf8Text(toFsPath(src1A) / "shared/common.txt", "Exact A common\n"));
    QVERIFY(writeUtf8Text(toFsPath(src1A) / "only_a.txt", "Only A\n"));
    QVERIFY(writeUtf8Text(toFsPath(src1B) / "docs/hello.txt", "Exact B hello\n"));
    QVERIFY(writeUtf8Text(toFsPath(src1B) / "shared/common.txt", "Exact B common\n"));
    QVERIFY(writeUtf8Text(toFsPath(src1B) / "only_b.txt", "Only B\n"));

    const QString arc1A = temp.filePath(QStringLiteral("conf_exact_a.sarc"));
    const QString arc1B = temp.filePath(QStringLiteral("conf_exact_b.sarc"));
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(src1A, arc1A)));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(src1B, arc1B)));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }

    const QString outDir1 = temp.filePath(QStringLiteral("conf_exact_out"));
    fs::create_directories(toFsPath(outDir1), ec);
    QVERIFY(!ec);
    const QString outExact = outDir1 + QStringLiteral("/should_not_exist_exact.sarc");

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startCheckSplice(makeSpliceCheckReq(QStringList{arc1A, arc1B}, outExact)));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.spliceCheck.has_value());
        const auto &check = *waiter.spliceCheck;
        QVERIFY(!check.ok());
        QCOMPARE(check.path_conflicts, std::uint64_t{2});
        QCOMPARE(check.issues.size(), std::size_t{2});
        QVERIFY(std::ranges::all_of(check.issues, [](const PlanIssue &issue) {
            return issue.code == ErrorCode::output_conflict;
        }));
        const bool namesHello = std::ranges::any_of(check.issues, [](const PlanIssue &issue) {
            return issue.message.find("docs/hello.txt") != std::string::npos;
        });
        const bool namesCommon = std::ranges::any_of(check.issues, [](const PlanIssue &issue) {
            return issue.message.find("shared/common.txt") != std::string::npos;
        });
        QVERIFY2(namesHello, "Preflight exact-conflict issues must mention docs/hello.txt");
        QVERIFY2(namesCommon, "Preflight exact-conflict issues must mention shared/common.txt");
        QVERIFY(!fs::exists(toFsPath(outExact)));
        QVERIFY(isDirEmpty(toFsPath(outDir1)));
    }
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(QStringList{arc1A, arc1B}, outExact)));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Splice);
        QCOMPARE(waiter.failure->code, ErrorCode::output_conflict);
        QVERIFY(!fs::exists(toFsPath(outExact)));
        QVERIFY(isDirEmpty(toFsPath(outDir1)));
    }

    // Pair 2: case-only colliding path ("Notes.TXT" vs "notes.txt")
    const QString src2A = temp.filePath(QStringLiteral("conf_case_a"));
    const QString src2B = temp.filePath(QStringLiteral("conf_case_b"));
    QVERIFY(writeUtf8Text(toFsPath(src2A) / "Notes.TXT", "Upper case notes\n"));
    QVERIFY(writeUtf8Text(toFsPath(src2B) / "notes.txt", "Lower case notes\n"));

    const QString arc2A = temp.filePath(QStringLiteral("conf_case_a.sarc"));
    const QString arc2B = temp.filePath(QStringLiteral("conf_case_b.sarc"));
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(src2A, arc2A)));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(src2B, arc2B)));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }

    const QString outDir2 = temp.filePath(QStringLiteral("conf_case_out"));
    fs::create_directories(toFsPath(outDir2), ec);
    QVERIFY(!ec);
    const QString outCase = outDir2 + QStringLiteral("/should_not_exist_case.sarc");

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startCheckSplice(makeSpliceCheckReq(QStringList{arc2A, arc2B}, outCase)));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.spliceCheck.has_value());
        const auto &check = *waiter.spliceCheck;
        QVERIFY(!check.ok());
        QVERIFY(hasIssueCode(check, ErrorCode::output_conflict));
        QVERIFY(!fs::exists(toFsPath(outCase)));
        QVERIFY(isDirEmpty(toFsPath(outDir2)));
    }
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(QStringList{arc2A, arc2B}, outCase)));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Splice);
        QCOMPARE(waiter.failure->code, ErrorCode::output_conflict);
        QVERIFY(!fs::exists(toFsPath(outCase)));
        QVERIFY(isDirEmpty(toFsPath(outDir2)));
    }
}

void GuiControllerTests::splitSelectionAndValidation() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;
    OperationRunner runner;

    // 1. Build a 3-generation archive (gen 0, gen 1, gen 2 with distinct files)
    const QString g0Dir = temp.filePath(QStringLiteral("b4_g0"));
    const QString g1Dir = temp.filePath(QStringLiteral("b4_g1"));
    const QString g2Dir = temp.filePath(QStringLiteral("b4_g2"));

    QVERIFY(writeUtf8Text(toFsPath(g0Dir) / "g0/alpha.txt", "Generation 0 alpha text.\n"));
    QVERIFY(writeBytes(toFsPath(g0Dir) / "g0/bin0.dat", makeDeterministicBytes(16 * 1024 + 5, 40)));
    QVERIFY(writeUtf8Text(toFsPath(g1Dir) / "g1/beta.txt", "Generation 1 beta text.\n"));
    QVERIFY(writeBytes(toFsPath(g1Dir) / "g1/bin1.dat", makeDeterministicBytes(12 * 1024 + 7, 41)));
    QVERIFY(writeUtf8Text(toFsPath(g2Dir) / toFsPath(QStringLiteral("g2/中文/gamma.txt")),
                          "Generation 2 gamma 中文文本。\n"));
    QVERIFY(writeBytes(toFsPath(g2Dir) / "g2/bin2.dat", makeDeterministicBytes(20 * 1024 + 9, 42)));

    const auto snapG0 = snapshotTree(toFsPath(g0Dir));
    const auto snapG1 = snapshotTree(toFsPath(g1Dir));
    const auto snapG2 = snapshotTree(toFsPath(g2Dir));
    QVERIFY(snapG0.has_value() && snapG1.has_value() && snapG2.has_value());

    const QString g0Arc = temp.filePath(QStringLiteral("b4_g0.sarc"));
    const QString g01Arc = temp.filePath(QStringLiteral("b4_g01.sarc"));
    const QString threeGenArc = temp.filePath(QStringLiteral("b4_three_gen.sarc"));

    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(g0Dir, g0Arc, QStringLiteral("fastest"))));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startAppend(
            makeAppendReq(g0Arc, QStringList{g1Dir}, g01Arc, false, QStringLiteral("faster"))));
        QVERIFY(w.wait() && w.appendSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startAppend(makeAppendReq(g01Arc, QStringList{g2Dir}, threeGenArc, false,
                                                 QStringLiteral("fastest"))));
        QVERIFY(w.wait() && w.appendSummary.has_value());
    }

    const auto origDesc = describe_archive(toFsPath(threeGenArc));
    QVERIFY(origDesc.has_value());
    QCOMPARE(origDesc->generations.size(), std::size_t{3});

    // 2. Split {2, 0} (deliberately unsorted -> must renumber in original order: gen 0 then gen 2)
    const QString split02Dir = temp.filePath(QStringLiteral("b4_split_02_dir"));
    fs::create_directories(toFsPath(split02Dir), ec);
    QVERIFY(!ec);
    const QString split02Arc = split02Dir + QStringLiteral("/split_2_0.sarc");
    const QList<std::uint32_t> unsortedSelection{2u, 0u};

    {
        OperationWaiter waiter(runner);
        QVERIFY(
            runner.startCheckSplit(makeSplitCheckReq(threeGenArc, unsortedSelection, split02Arc)));
        QVERIFY(waiter.wait());
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.splitCheck.has_value());
        const auto &check = *waiter.splitCheck;
        QVERIFY(check.ok());
        QCOMPARE(check.generations.size(), std::size_t{2});
        QCOMPARE(check.generations[0].input, std::uint32_t{0});
        QCOMPARE(check.generations[0].generation, std::uint32_t{0});
        QCOMPARE(check.generations[1].input, std::uint32_t{0});
        QCOMPARE(check.generations[1].generation, std::uint32_t{2});
        QVERIFY(isDirEmpty(toFsPath(split02Dir)));
    }
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startSplit(makeSplitReq(threeGenArc, unsortedSelection, split02Arc)));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.splitSummary.has_value());
        QCOMPARE(waiter.splitSummary->generations.size(), std::size_t{2});
        QCOMPARE(waiter.splitSummary->generations[0].generation, std::uint32_t{0});
        QCOMPARE(waiter.splitSummary->generations[1].generation, std::uint32_t{2});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(split02Dir)));
    }

    const auto splitDesc = describe_archive(toFsPath(split02Arc));
    QVERIFY(splitDesc.has_value());
    QCOMPARE(splitDesc->generations.size(), std::size_t{2});
    QCOMPARE(splitDesc->generations[0].index, std::uint32_t{0});
    QCOMPARE(splitDesc->generations[0].recipe, origDesc->generations[0].recipe);
    QCOMPARE(splitDesc->generations[1].index, std::uint32_t{1});
    QCOMPARE(splitDesc->generations[1].recipe, origDesc->generations[2].recipe);

    const QString extract02Dir = temp.filePath(QStringLiteral("b4_extract_02"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(makeExtractReq(split02Arc, extract02Dir)));
        QVERIFY(waiter.wait());
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.extractSummary.has_value());
    }

    std::map<QString, std::vector<std::uint8_t>> expected02Files = snapG0->files;
    for (const auto &[path, bytes] : snapG2->files) {
        expected02Files.emplace(path, bytes);
    }

    const auto extracted02Snap = snapshotTree(toFsPath(extract02Dir));
    QVERIFY(extracted02Snap.has_value());
    QCOMPARE(extracted02Snap->files, expected02Files);
    for (const auto &[path, bytes] : snapG1->files) {
        (void)bytes;
        QVERIFY(!extracted02Snap->files.contains(path));
    }

    // 3. Invalid selections via both startCheckSplit and startSplit: {}, {5}, {1, 1}
    auto verifyInvalidSelection = [&](const QList<std::uint32_t> &gens, const QString &tag) {
        const QString outDir = temp.filePath(QStringLiteral("b4_invalid_") + tag);
        std::error_code localEc;
        fs::create_directories(toFsPath(outDir), localEc);
        QVERIFY(!localEc);
        const QString outArc = outDir + QStringLiteral("/invalid.sarc");

        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startCheckSplit(makeSplitCheckReq(threeGenArc, gens, outArc)));
            QVERIFY(waiter.wait());
            QCOMPARE(waiter.terminalCount, 1);
            QVERIFY(!waiter.failure.has_value());
            QVERIFY(waiter.splitCheck.has_value());
            QVERIFY(!waiter.splitCheck->ok());
            QVERIFY(hasIssueCode(*waiter.splitCheck, ErrorCode::invalid_argument));
            QVERIFY(!fs::exists(toFsPath(outArc)));
            QVERIFY(isDirEmpty(toFsPath(outDir)));
        }
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startSplit(makeSplitReq(threeGenArc, gens, outArc)));
            QVERIFY(waiter.wait());
            QCOMPARE(waiter.terminalCount, 1);
            QVERIFY(waiter.failure.has_value());
            QCOMPARE(waiter.failure->kind, OperationKind::Split);
            QCOMPARE(waiter.failure->code, ErrorCode::invalid_argument);
            QVERIFY(!waiter.failure->message.isEmpty());
            QVERIFY(!fs::exists(toFsPath(outArc)));
            QVERIFY(isDirEmpty(toFsPath(outDir)));
        }
    };

    verifyInvalidSelection(QList<std::uint32_t>{}, QStringLiteral("empty"));
    verifyInvalidSelection(QList<std::uint32_t>{5u}, QStringLiteral("oob"));
    verifyInvalidSelection(QList<std::uint32_t>{1u, 1u}, QStringLiteral("dup"));
}

void GuiControllerTests::spliceCorruptedFrameAndTruncatedInput() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;
    OperationRunner runner;

    // 1. Pack valid archive A and archive B (distinct files, sizeable frame payload)
    const QString srcADir = temp.filePath(QStringLiteral("b5_src_a"));
    const QString srcBDir = temp.filePath(QStringLiteral("b5_src_b"));
    QVERIFY(writeUtf8Text(toFsPath(srcADir) / "a/info.txt", "Archive A valid content.\n"));
    QVERIFY(writeBytes(toFsPath(srcADir) / "a/blob.bin", makeDeterministicBytes(32 * 1024, 5001)));
    QVERIFY(writeUtf8Text(toFsPath(srcBDir) / "b/info.txt", "Archive B valid content.\n"));
    QVERIFY(writeBytes(toFsPath(srcBDir) / "b/blob.bin", makeDeterministicBytes(64 * 1024, 5002)));

    const QString arcA = temp.filePath(QStringLiteral("b5_a.sarc"));
    const QString arcB = temp.filePath(QStringLiteral("b5_b.sarc"));
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(srcADir, arcA, QStringLiteral("fastest"))));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(srcBDir, arcB, QStringLiteral("fastest"))));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }

    const auto bytesB = readBytes(toFsPath(arcB));
    QVERIFY(bytesB.has_value());
    QVERIFY(bytesB->size() > 64);
    // Container v1 layout: header (32) | GEN0 ("SARCGEN1" + u32 len + body + u32 crc) | frames |
    // trailer | footer (24, starts with u64 trailer_offset)
    QCOMPARE(std::memcmp(bytesB->data() + 32, "SARCGEN1", 8), 0);
    const std::uint32_t genBodyLen = readLe32(*bytesB, 40);
    const std::size_t frameStart = std::size_t{32} + 16 + static_cast<std::size_t>(genBodyLen);
    const std::uint64_t trailerOffset = readLe64(*bytesB, bytesB->size() - 24);
    QVERIFY(trailerOffset > frameStart);
    QVERIFY(trailerOffset < bytesB->size() - 24);

    // 2. Flip a byte inside B's frame payload: index stays intact, frame decode fails
    std::vector<std::uint8_t> corruptBytesB = *bytesB;
    const std::size_t flipPos =
        frameStart + static_cast<std::size_t>((trailerOffset - frameStart) / 2);
    corruptBytesB[flipPos] ^= std::uint8_t{0xFFu};

    const QString arcBCorrupt = temp.filePath(QStringLiteral("b5_b_corrupt.sarc"));
    QVERIFY(writeBytes(toFsPath(arcBCorrupt), corruptBytesB));
    QVERIFY(describe_archive(toFsPath(arcBCorrupt)).has_value());
    QVERIFY(!verify_archive(toFsPath(arcBCorrupt)).has_value());

    const QString corruptOutDir = temp.filePath(QStringLiteral("b5_corrupt_out"));
    fs::create_directories(toFsPath(corruptOutDir), ec);
    QVERIFY(!ec);
    const QString corruptOutArc = corruptOutDir + QStringLiteral("/corrupt_splice.sarc");

    // Preflight does NOT decode frames -> check.ok() == true
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startCheckSplice(
            makeSpliceCheckReq(QStringList{arcA, arcBCorrupt}, corruptOutArc)));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.spliceCheck.has_value());
        QVERIFY(waiter.spliceCheck->ok());
        QVERIFY(!fs::exists(toFsPath(corruptOutArc)));
        QVERIFY(isDirEmpty(toFsPath(corruptOutDir)));
    }
    // Formal splice decodes frames -> fails with integrity_error / malformed_archive, zero
    // leftovers
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(QStringList{arcA, arcBCorrupt}, corruptOutArc)));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Splice);
        QVERIFY(waiter.failure->code == ErrorCode::integrity_error ||
                waiter.failure->code == ErrorCode::malformed_archive);
        QVERIFY(!waiter.failure->message.isEmpty());
        QVERIFY(!fs::exists(toFsPath(corruptOutArc)));
        QVERIFY(isDirEmpty(toFsPath(corruptOutDir)));
    }

    // 3. Truncated second input (half of archive B) -> preflight reports !ok() with input == 1
    std::vector<std::uint8_t> truncBytesB(
        bytesB->begin(), bytesB->begin() + static_cast<std::ptrdiff_t>(bytesB->size() / 2));
    const QString arcBTrunc = temp.filePath(QStringLiteral("b5_b_trunc.sarc"));
    QVERIFY(writeBytes(toFsPath(arcBTrunc), truncBytesB));

    const QString truncOutDir = temp.filePath(QStringLiteral("b5_trunc_out"));
    fs::create_directories(toFsPath(truncOutDir), ec);
    QVERIFY(!ec);
    const QString truncOutArc = truncOutDir + QStringLiteral("/trunc_splice.sarc");

    {
        OperationWaiter waiter(runner);
        QVERIFY(
            runner.startCheckSplice(makeSpliceCheckReq(QStringList{arcA, arcBTrunc}, truncOutArc)));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.spliceCheck.has_value());
        const auto &check = *waiter.spliceCheck;
        QVERIFY(!check.ok());
        const bool pointsToSecondInput =
            std::ranges::any_of(check.issues, [](const PlanIssue &issue) {
                return issue.code == ErrorCode::malformed_archive && issue.input.has_value() &&
                       *issue.input == std::uint32_t{1} && !issue.message.empty();
            });
        QVERIFY2(pointsToSecondInput,
                 "Preflight must flag malformed_archive on input index 1 for truncated archive B");
        QVERIFY(!fs::exists(toFsPath(truncOutArc)));
        QVERIFY(isDirEmpty(toFsPath(truncOutDir)));
    }
}

void GuiControllerTests::cancelSpliceAndSplitCleanup() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;
    OperationRunner runner;

    // Build two multi-frame, 36 MiB archives (72 MiB total; 3 frames each at the 16 MiB frame
    // limit) so single-threaded frame decoding & copying takes measurable time for reliable
    // mid-operation cancellation.
    const QString srcADir = temp.filePath(QStringLiteral("b6_src_a"));
    const QString srcBDir = temp.filePath(QStringLiteral("b6_src_b"));
    const fs::path srcAFs = toFsPath(srcADir);
    const fs::path srcBFs = toFsPath(srcBDir);

    for (int i = 0; i < 9; ++i) {
        QVERIFY(writeBytes(
            srcAFs / toFsPath(QStringLiteral("a_chunk_%1.bin").arg(i, 2, 10, QLatin1Char('0'))),
            makeDeterministicBytes(4 * 1024 * 1024, 61000ULL + static_cast<std::uint64_t>(i))));
        QVERIFY(writeBytes(
            srcBFs / toFsPath(QStringLiteral("b_chunk_%1.bin").arg(i, 2, 10, QLatin1Char('0'))),
            makeDeterministicBytes(4 * 1024 * 1024, 62000ULL + static_cast<std::uint64_t>(i))));
    }

    const QString arcA = temp.filePath(QStringLiteral("b6_a.sarc"));
    const QString arcB = temp.filePath(QStringLiteral("b6_b.sarc"));
    {
        PackRequest reqA = makePackReq(srcADir, arcA, QStringLiteral("fastest"));
        reqA.compression.maxExtractBytes = std::uint64_t{16} * 1024 * 1024;
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(reqA));
        QVERIFY(w.wait(120000));
        QVERIFY2(!w.failure.has_value(), w.failure ? qPrintable(w.failure->message) : "");
        QVERIFY(w.packSummary.has_value());
        QVERIFY(w.packSummary->frames >= 3);
    }
    {
        PackRequest reqB = makePackReq(srcBDir, arcB, QStringLiteral("fastest"));
        reqB.compression.maxExtractBytes = std::uint64_t{16} * 1024 * 1024;
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(reqB));
        QVERIFY(w.wait(120000));
        QVERIFY2(!w.failure.has_value(), w.failure ? qPrintable(w.failure->message) : "");
        QVERIFY(w.packSummary.has_value());
        QVERIFY(w.packSummary->frames >= 3);
    }

    // (a) Cancel Splice inside progressChanged -> OperationKind::Splice + zero leftovers
    {
        const QString outDir = temp.filePath(QStringLiteral("b6_splice_cancel_out"));
        fs::create_directories(toFsPath(outDir), ec);
        QVERIFY(!ec);
        const QString outArc = outDir + QStringLiteral("/aborted_splice.sarc");

        OperationWaiter waiter(runner);
        bool cancelRequested = false;
        QElapsedTimer elapsed;
        waiter.onProgress = [&](ProgressPhase phase, quint64 done, quint64 /*total*/) {
            if (!cancelRequested && phase == ProgressPhase::decoding && done > 0) {
                cancelRequested = true;
                runner.cancel();
            }
        };

        SpliceRequest req = makeSpliceReq(QStringList{arcA, arcB}, outArc);
        req.runtime.extractJobs = std::size_t{1};
        elapsed.start();
        QVERIFY(runner.startSplice(req));
        QVERIFY(waiter.wait(120000));

        qInfo("Splice cancel: elapsed=%lld ms, progressEvents=%zu",
              static_cast<long long>(elapsed.elapsed()), waiter.progressEvents.size());

        QVERIFY(cancelRequested);
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Splice);
        QVERIFY(!fs::exists(toFsPath(outArc)));
        QVERIFY(isDirEmpty(toFsPath(outDir)));
    }

    // Build complete 2-gen 72 MiB archive for Split cancellation test
    const QString fullSpliced = temp.filePath(QStringLiteral("b6_full_spliced.sarc"));
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(QStringList{arcA, arcB}, fullSpliced)));
        QVERIFY(w.wait(120000));
        QVERIFY2(!w.failure.has_value(), w.failure ? qPrintable(w.failure->message) : "");
        QVERIFY(w.spliceSummary.has_value());
        QVERIFY(w.spliceSummary->frames >= 6);
    }

    // (b) Cancel Split inside progressChanged -> OperationKind::Split + zero leftovers
    {
        const QString outDir = temp.filePath(QStringLiteral("b6_split_cancel_out"));
        fs::create_directories(toFsPath(outDir), ec);
        QVERIFY(!ec);
        const QString outArc = outDir + QStringLiteral("/aborted_split.sarc");

        OperationWaiter waiter(runner);
        bool cancelRequested = false;
        QElapsedTimer elapsed;
        waiter.onProgress = [&](ProgressPhase phase, quint64 done, quint64 /*total*/) {
            if (!cancelRequested && phase == ProgressPhase::decoding && done > 0) {
                cancelRequested = true;
                runner.cancel();
            }
        };

        SplitRequest req = makeSplitReq(fullSpliced, QList<std::uint32_t>{0u, 1u}, outArc);
        req.runtime.extractJobs = std::size_t{1};
        elapsed.start();
        QVERIFY(runner.startSplit(req));
        QVERIFY(waiter.wait(120000));

        qInfo("Split cancel: elapsed=%lld ms, progressEvents=%zu",
              static_cast<long long>(elapsed.elapsed()), waiter.progressEvents.size());

        QVERIFY(cancelRequested);
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Split);
        QVERIFY(!fs::exists(toFsPath(outArc)));
        QVERIFY(isDirEmpty(toFsPath(outDir)));
    }
}

void GuiControllerTests::spliceAndSplitOutputConflict() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    OperationRunner runner;

    const QString srcA = temp.filePath(QStringLiteral("b7_src_a"));
    const QString srcB = temp.filePath(QStringLiteral("b7_src_b"));
    QVERIFY(writeUtf8Text(toFsPath(srcA) / "a.txt", "Output conflict test A.\n"));
    QVERIFY(writeUtf8Text(toFsPath(srcB) / "b.txt", "Output conflict test B.\n"));

    const QString arcA = temp.filePath(QStringLiteral("b7_a.sarc"));
    const QString arcB = temp.filePath(QStringLiteral("b7_b.sarc"));
    const QString twoGen = temp.filePath(QStringLiteral("b7_two_gen.sarc"));

    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(srcA, arcA)));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(srcB, arcB)));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(QStringList{arcA, arcB}, twoGen)));
        QVERIFY(w.wait() && w.spliceSummary.has_value());
    }

    const auto origA = readBytes(toFsPath(arcA));
    const auto origB = readBytes(toFsPath(arcB));
    const auto origTwoGen = readBytes(toFsPath(twoGen));
    QVERIFY(origA.has_value() && origB.has_value() && origTwoGen.has_value());

    // 1. Existing output file -> preflight & op report output_conflict, sentinel untouched
    const QString existingOut = temp.filePath(QStringLiteral("b7_existing_out.sarc"));
    QVERIFY(writeUtf8Text(toFsPath(existingOut), "SENTINEL_STAGE_B_EXISTING_OUTPUT_DO_NOT_TOUCH"));
    const auto sentinelBytes = readBytes(toFsPath(existingOut));
    QVERIFY(sentinelBytes.has_value());

    {
        OperationWaiter w(runner);
        QVERIFY(runner.startCheckSplice(makeSpliceCheckReq(QStringList{arcA, arcB}, existingOut)));
        QVERIFY(w.wait());
        QVERIFY(w.spliceCheck.has_value());
        QVERIFY(!w.spliceCheck->ok());
        QVERIFY(hasIssueCode(*w.spliceCheck, ErrorCode::output_conflict));
        QCOMPARE(readBytes(toFsPath(existingOut)), sentinelBytes);
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(QStringList{arcA, arcB}, existingOut)));
        QVERIFY(w.wait());
        QVERIFY(w.failure.has_value());
        QCOMPARE(w.failure->kind, OperationKind::Splice);
        QCOMPARE(w.failure->code, ErrorCode::output_conflict);
        QCOMPARE(readBytes(toFsPath(existingOut)), sentinelBytes);
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startCheckSplit(
            makeSplitCheckReq(twoGen, QList<std::uint32_t>{0u}, existingOut)));
        QVERIFY(w.wait());
        QVERIFY(w.splitCheck.has_value());
        QVERIFY(!w.splitCheck->ok());
        QVERIFY(hasIssueCode(*w.splitCheck, ErrorCode::output_conflict));
        QCOMPARE(readBytes(toFsPath(existingOut)), sentinelBytes);
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startSplit(makeSplitReq(twoGen, QList<std::uint32_t>{0u}, existingOut)));
        QVERIFY(w.wait());
        QVERIFY(w.failure.has_value());
        QCOMPARE(w.failure->kind, OperationKind::Split);
        QCOMPARE(w.failure->code, ErrorCode::output_conflict);
        QCOMPARE(readBytes(toFsPath(existingOut)), sentinelBytes);
    }

    // 2. Output path == one of the input archives -> output_conflict, inputs untouched
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startCheckSplice(makeSpliceCheckReq(QStringList{arcA, arcB}, arcA)));
        QVERIFY(w.wait());
        QVERIFY(w.spliceCheck.has_value());
        QVERIFY(!w.spliceCheck->ok());
        QVERIFY(hasIssueCode(*w.spliceCheck, ErrorCode::output_conflict));
        QCOMPARE(readBytes(toFsPath(arcA)), origA);
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startCheckSplice(makeSpliceCheckReq(QStringList{arcA, arcB}, arcB)));
        QVERIFY(w.wait());
        QVERIFY(w.spliceCheck.has_value());
        QVERIFY(!w.spliceCheck->ok());
        QVERIFY(hasIssueCode(*w.spliceCheck, ErrorCode::output_conflict));
        QCOMPARE(readBytes(toFsPath(arcB)), origB);
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(QStringList{arcA, arcB}, arcA)));
        QVERIFY(w.wait());
        QVERIFY(w.failure.has_value());
        QCOMPARE(w.failure->kind, OperationKind::Splice);
        QCOMPARE(w.failure->code, ErrorCode::output_conflict);
        QCOMPARE(readBytes(toFsPath(arcA)), origA);
    }
    {
        OperationWaiter w(runner);
        QVERIFY(
            runner.startCheckSplit(makeSplitCheckReq(twoGen, QList<std::uint32_t>{0u}, twoGen)));
        QVERIFY(w.wait());
        QVERIFY(w.splitCheck.has_value());
        QVERIFY(!w.splitCheck->ok());
        QVERIFY(hasIssueCode(*w.splitCheck, ErrorCode::output_conflict));
        QCOMPARE(readBytes(toFsPath(twoGen)), origTwoGen);
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startSplit(makeSplitReq(twoGen, QList<std::uint32_t>{0u}, twoGen)));
        QVERIFY(w.wait());
        QVERIFY(w.failure.has_value());
        QCOMPARE(w.failure->kind, OperationKind::Split);
        QCOMPARE(w.failure->code, ErrorCode::output_conflict);
        QCOMPARE(readBytes(toFsPath(twoGen)), origTwoGen);
    }
}

void GuiControllerTests::preflightCheckCancellationWins() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    std::error_code ec;
    OperationRunner runner;

    const QString srcA = temp.filePath(QStringLiteral("c1_src_a"));
    const QString srcB = temp.filePath(QStringLiteral("c1_src_b"));
    QVERIFY(writeUtf8Text(toFsPath(srcA) / "a.txt", "Preflight cancel test A.\n"));
    QVERIFY(writeUtf8Text(toFsPath(srcB) / "b.txt", "Preflight cancel test B.\n"));

    const QString arcA = temp.filePath(QStringLiteral("c1_a.sarc"));
    const QString arcB = temp.filePath(QStringLiteral("c1_b.sarc"));
    const QString twoGen = temp.filePath(QStringLiteral("c1_two_gen.sarc"));
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(srcA, arcA)));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(srcB, arcB)));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startSplice(makeSpliceReq(QStringList{arcA, arcB}, twoGen)));
        QVERIFY(w.wait() && w.spliceSummary.has_value());
    }

    const QString outDir = temp.filePath(QStringLiteral("c1_cancel_out"));
    fs::create_directories(toFsPath(outDir), ec);
    QVERIFY(!ec);

    // 1. CheckSplice cancelled immediately on UI thread -> cancelWinsOnFinish guarantees
    //    operationCancelled(CheckSplice) with zero stray spliceCheckFinished signals.
    {
        const QString outArc = outDir + QStringLiteral("/cancelled_splice_check.sarc");
        OperationWaiter waiter(runner);
        QVERIFY(runner.startCheckSplice(makeSpliceCheckReq(QStringList{arcA, arcB}, outArc)));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::CheckSplice);
        runner.cancel();
        QVERIFY(waiter.wait(30000));

        QCOMPARE(waiter.terminalCount, 1);
        QCOMPARE(waiter.runningHistory, (std::vector<bool>{true, false}));
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::CheckSplice);
        QVERIFY(!waiter.spliceCheck.has_value());
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(!runner.isRunning());
        QVERIFY(isDirEmpty(toFsPath(outDir)));
    }

    // 2. CheckSplit cancelled immediately on UI thread -> cancelWinsOnFinish guarantees
    //    operationCancelled(CheckSplit) with zero stray splitCheckFinished signals.
    {
        const QString outArc = outDir + QStringLiteral("/cancelled_split_check.sarc");
        OperationWaiter waiter(runner);
        QVERIFY(runner.startCheckSplit(
            makeSplitCheckReq(twoGen, QList<std::uint32_t>{0u, 1u}, outArc)));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::CheckSplit);
        runner.cancel();
        QVERIFY(waiter.wait(30000));

        QCOMPARE(waiter.terminalCount, 1);
        QCOMPARE(waiter.runningHistory, (std::vector<bool>{true, false}));
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::CheckSplit);
        QVERIFY(!waiter.splitCheck.has_value());
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(!runner.isRunning());
        QVERIFY(isDirEmpty(toFsPath(outDir)));
    }
}

void GuiControllerTests::removeCheckAndExecutionRoundTrip() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    OperationRunner runner;

    const QString src0 = temp.filePath(QStringLiteral("rm_src0"));
    const QString src1 = temp.filePath(QStringLiteral("rm_src1"));
    QVERIFY(writeUtf8Text(toFsPath(src0) / "g0" / "keep0.txt", "Gen 0 kept content.\n"));
    QVERIFY(writeUtf8Text(toFsPath(src1) / "sub" / "drop1.txt", "Gen 1 dropped content.\n"));
    QVERIFY(writeUtf8Text(toFsPath(src1) / "g1" / "keep1.txt", "Gen 1 kept content.\n"));

    const QString arc0 = temp.filePath(QStringLiteral("rm_g0.sarc"));
    const QString arc2 = temp.filePath(QStringLiteral("rm_g2.sarc"));
    {
        OperationWaiter w(runner);
        QVERIFY(runner.startPack(makePackReq(src0, arc0)));
        QVERIFY(w.wait() && w.packSummary.has_value());
    }
    {
        OperationWaiter w(runner);
        AppendRequest req;
        req.archivePath = arc0;
        req.inputPaths = QStringList{src1};
        req.outputArchive = arc2;
        req.inheritLastRecipe = true;
        QVERIFY(runner.startAppend(req));
        QVERIFY(w.wait() && w.appendSummary.has_value());
    }

    const QString outArc = temp.filePath(QStringLiteral("rm_out.sarc"));

    // 1. Read-only check_remove: copies gen 0, rebuilds gen 1, D2 adds empty dir "sub", writes
    // nothing.
    {
        OperationWaiter w(runner);
        RemoveCheckRequest req;
        req.archivePath = arc2;
        req.archivePaths = QStringList{QStringLiteral("sub/drop1.txt")};
        req.outputArchive = outArc;
        QVERIFY(runner.startCheckRemove(req));
        QVERIFY(w.wait() && w.removePlan.has_value());
        QVERIFY(w.removePlan->ok());
        QCOMPARE(w.removePlan->removed_files, std::uint64_t{1});
        QCOMPARE(w.removePlan->kept_files, std::uint64_t{2});
        QCOMPARE(w.removePlan->added_empty_directories, std::uint64_t{1});
        QCOMPARE(w.removePlan->generations.size(), std::size_t{2});
        QCOMPARE(w.removePlan->generations[0].action, seedarc::experimental::RemoveAction::copy);
        QCOMPARE(w.removePlan->generations[1].action, seedarc::experimental::RemoveAction::rebuild);
        QVERIFY(!fs::exists(toFsPath(outArc)));
    }

    // 2. Execute remove_from_archive and verify result + extract with recheckContents = false.
    {
        OperationWaiter w(runner);
        RemoveRequest req;
        req.archivePath = arc2;
        req.archivePaths = QStringList{QStringLiteral("sub/drop1.txt")};
        req.outputArchive = outArc;
        QVERIFY(runner.startRemove(req));
        QVERIFY(w.wait() && w.removeSummary.has_value());
        QCOMPARE(w.removeSummary->removed_files, std::uint64_t{1});
        QCOMPARE(w.removeSummary->files, std::uint64_t{2});
        QCOMPARE(w.removeSummary->added_empty_directories, std::uint64_t{1});
        QVERIFY(verify_archive(toFsPath(outArc)).has_value());

        const auto listed = seedarc::experimental::list_archive(toFsPath(outArc));
        QVERIFY(listed.has_value());
        QCOMPARE(listed->files.size(), std::size_t{2});
        QCOMPARE(listed->empty_directories.size(), std::size_t{1});
        QCOMPARE(fromArchivePath(listed->empty_directories[0]), QStringLiteral("sub"));
    }

    // Extract with recheckContents = false works cleanly.
    {
        const QString extDir = temp.filePath(QStringLiteral("rm_ext_norecheck"));
        OperationWaiter w(runner);
        ExtractRequest req;
        req.archivePath = outArc;
        req.targetDir = extDir;
        req.runtime.recheckContents = false;
        QVERIFY(runner.startExtract(req));
        QVERIFY(w.wait() && w.extractSummary.has_value());
        QCOMPARE(w.extractSummary->files, std::uint64_t{2});
        QVERIFY(fs::is_directory(toFsPath(extDir) / "sub"));
    }

    // 3. Refusal: unknown path & existing output reported in check_remove.
    {
        OperationWaiter w(runner);
        RemoveCheckRequest req;
        req.archivePath = arc2;
        req.archivePaths = QStringList{QStringLiteral("missing/file.txt")};
        req.outputArchive = outArc; // already exists
        QVERIFY(runner.startCheckRemove(req));
        QVERIFY(w.wait() && w.removePlan.has_value());
        QVERIFY(!w.removePlan->ok());
        QVERIFY(w.removePlan->issues.size() >= 2);
    }

    // 4. Immediate cancellation of CheckRemove -> cancelWinsOnFinish.
    {
        const QString outCancel = temp.filePath(QStringLiteral("rm_cancel.sarc"));
        OperationWaiter w(runner);
        RemoveCheckRequest req;
        req.archivePath = arc2;
        req.archivePaths = QStringList{QStringLiteral("sub/drop1.txt")};
        req.outputArchive = outCancel;
        QVERIFY(runner.startCheckRemove(req));
        runner.cancel();
        QVERIFY(w.wait(30000));
        QVERIFY(w.cancelledKind.has_value());
        QCOMPARE(*w.cancelledKind, OperationKind::CheckRemove);
        QVERIFY(!w.removePlan.has_value());
    }
}

// ADR-0023 / ADR-0024: archives of other programs open through the same inspect call (detected
// from their bytes) and are extracted whole; the fixtures are those of tests/foreign.
namespace {
QString foreignFixture(const char *name) {
    return fromFsPath(toFsPath(QString::fromUtf8(SEEDARC_FOREIGN_FIXTURES_DIR)) / name);
}

ExtractRequest foreignExtractReq(const QString &archivePath, const QString &targetDir,
                                 std::optional<QString> password = std::nullopt) {
    ExtractRequest req = makeExtractReq(archivePath, targetDir);
    req.foreign = true;
    req.password = std::move(password);
    return req;
}

QString passwordMessage(std::string_view message) {
    return QString::fromUtf8(message.data(), static_cast<qsizetype>(message.size()));
}
} // namespace

void GuiControllerTests::foreignArchivesBrowseAndExtract() {
    ScopedTempDir work;
    QVERIFY(work.isValid());
    OperationRunner runner;

    struct Case {
        const char *fixture;
        seedarc::experimental::ForeignFormat outer;
    };
    const Case cases[] = {
        {"tree.zip", seedarc::experimental::ForeignFormat::zip},
        {"tree.7z", seedarc::experimental::ForeignFormat::seven_zip},
        {"tree.tar.gz", seedarc::experimental::ForeignFormat::gzip},
        {"tree.rar", seedarc::experimental::ForeignFormat::rar},
    };
    int n = 0;
    for (const Case &c : cases) {
        const QString archive = foreignFixture(c.fixture);
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startInspect(archive));
            QVERIFY(waiter.wait());
            QVERIFY2(!waiter.failure.has_value(), c.fixture);
            QVERIFY2(waiter.foreignListing.has_value(), c.fixture);
            QVERIFY(!waiter.description.has_value());
            QVERIFY(waiter.foreignListing->layers.outer == c.outer);
            QCOMPARE(*waiter.foreignArchiveBytes,
                     static_cast<quint64>(fs::file_size(toFsPath(archive))));
            // A compressed stream is decoded whole to be listed and reports it; the others list
            // from their headers.
            if (c.outer == seedarc::experimental::ForeignFormat::gzip) {
                verifyMonotonicProgress(waiter.progressEvents, {ProgressPhase::decoding});
            } else {
                QVERIFY2(waiter.progressEvents.empty(), c.fixture);
            }
        }
        const QString target = work.filePath(QStringLiteral("out-%1").arg(++n));
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startExtract(foreignExtractReq(archive, target)));
            QVERIFY(waiter.wait());
            QVERIFY2(waiter.foreignExtractSummary.has_value(), c.fixture);
            QCOMPARE(waiter.foreignExtractSummary->files, std::uint64_t{3});
            verifyMonotonicProgress(waiter.progressEvents,
                                    {ProgressPhase::decoding, ProgressPhase::checking});
        }
        QVERIFY(readBytes(toFsPath(target) / "a.txt") ==
                std::vector<std::uint8_t>({'h', 'e', 'l', 'l', 'o', '\n'}));
    }
    QVERIFY(!hasSeedarcTempLeftovers(toFsPath(work.path())));
}

// FMT-001: a zip's legacy names, guessed on inspect, then read and extracted as chosen.
void GuiControllerTests::foreignLegacyNames() {
    using seedarc::experimental::ForeignNameEncoding;
    ScopedTempDir work;
    QVERIFY(work.isValid());
    OperationRunner runner;
    const QString archive = foreignFixture("gbk.zip");
    for (const auto encoding : {ForeignNameEncoding::automatic, ForeignNameEncoding::shift_jis}) {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startInspect(archive, std::nullopt, encoding));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.foreignListing.has_value());
        QVERIFY(waiter.foreignListing->legacy_names ==
                (encoding == ForeignNameEncoding::automatic ? ForeignNameEncoding::gbk : encoding));
    }
    const QString target = work.filePath(QStringLiteral("out"));
    {
        ExtractRequest req = foreignExtractReq(archive, target);
        req.nameEncoding = ForeignNameEncoding::gbk;
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(req));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.foreignExtractSummary.has_value());
        QVERIFY(waiter.foreignExtractSummary->legacy_names == ForeignNameEncoding::gbk);
    }
    QVERIFY(fs::exists(toFsPath(target) / fs::path{u8"报告.txt"}));
    {
        ExtractRequest req = foreignExtractReq(archive, work.filePath(QStringLiteral("bad")));
        req.nameEncoding = ForeignNameEncoding::shift_jis;
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(req));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, ErrorCode::unsafe_path);
    }
    QVERIFY(!fs::exists(toFsPath(work.filePath(QStringLiteral("bad")))));
    QVERIFY(!hasSeedarcTempLeftovers(toFsPath(work.path())));
}

void GuiControllerTests::foreignPasswordsAndRefusals() {
    ScopedTempDir work;
    QVERIFY(work.isValid());
    OperationRunner runner;
    const QString needed = passwordMessage(seedarc::experimental::foreign_password_needed);
    const QString wrong = passwordMessage(seedarc::experimental::foreign_wrong_password);

    // An encrypted listing: the inspect itself asks for the password.
    for (const char *fixture : {"enc-headers.rar", "enc-headers.7z"}) {
        const QString archive = foreignFixture(fixture);
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startInspect(archive));
            QVERIFY(waiter.wait());
            QVERIFY2(waiter.failure.has_value(), fixture);
            QCOMPARE(waiter.failure->code, ErrorCode::invalid_argument);
            QCOMPARE(waiter.failure->message, needed);
        }
        OperationWaiter waiter(runner);
        QVERIFY(runner.startInspect(archive, QStringLiteral("pw")));
        QVERIFY(waiter.wait());
        QVERIFY2(waiter.foreignListing.has_value(), fixture);
        QCOMPARE(waiter.foreignListing->entries.size(), std::size_t{1});
    }

    // Encrypted contents: listed without a password, extracted only with the right one.
    const QString enc = foreignFixture("enc.rar");
    int n = 0;
    const auto extract = [&](std::optional<QString> password) {
        const QString target = work.filePath(QStringLiteral("enc-%1").arg(++n));
        auto waiter = std::make_unique<OperationWaiter>(runner);
        if (!runner.startExtract(foreignExtractReq(enc, target, std::move(password))) ||
            !waiter->wait()) {
            return std::pair{std::unique_ptr<OperationWaiter>{}, target};
        }
        return std::pair{std::move(waiter), target};
    };
    {
        auto [waiter, target] = extract(std::nullopt);
        QVERIFY(waiter && waiter->failure.has_value());
        QCOMPARE(waiter->failure->message, needed);
        QVERIFY(!fs::exists(toFsPath(target)));
    }
    {
        auto [waiter, target] = extract(QStringLiteral("nope"));
        QVERIFY(waiter && waiter->failure.has_value());
        QCOMPARE(waiter->failure->message, wrong);
        QVERIFY(!fs::exists(toFsPath(target)));
    }
    {
        auto [waiter, target] = extract(QStringLiteral("pw"));
        QVERIFY(waiter && waiter->foreignExtractSummary.has_value());
        QVERIFY(readBytes(toFsPath(target) / "a.txt") ==
                std::vector<std::uint8_t>({'h', 'e', 'l', 'l', 'o', '\n'}));
    }

    // A path that leaves the target: listed (names are checked at extraction), then refused
    // with nothing left behind; and a SeedArc archive is never taken for a foreign one.
    const QString dotdot = foreignFixture("dotdot.tar");
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startInspect(dotdot));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.foreignListing.has_value());
    }
    const QString target = work.filePath(QStringLiteral("dotdot"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(foreignExtractReq(dotdot, target)));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, ErrorCode::unsafe_path);
    }
    QVERIFY(!fs::exists(toFsPath(target)));
    QVERIFY(!hasSeedarcTempLeftovers(toFsPath(work.path())));
}

// ADR-0023 phase 4: a pack request with a foreign format writes that format; it reads back the
// same, and a custom recipe or a directory in a single stream is refused with nothing written.
void GuiControllerTests::foreignPackRoundTrips() {
    using seedarc::experimental::ForeignFormat;
    using seedarc::experimental::ForeignLayers;
    ScopedTempDir work;
    QVERIFY(work.isValid());
    const fs::path src = toFsPath(work.filePath(QStringLiteral("src")));
    const std::vector<std::uint8_t> text(5000, std::uint8_t{'x'});
    QVERIFY(writeBytes(src / "a.txt", {'h', 'e', 'l', 'l', 'o', '\n'}));
    QVERIFY(writeBytes(src / "dir" / "b.txt", text));
    fs::create_directories(src / "empty");
    OperationRunner runner;

    const ForeignLayers formats[] = {{ForeignFormat::zip, {}},
                                     {ForeignFormat::seven_zip, {}},
                                     {ForeignFormat::gzip, ForeignFormat::tar},
                                     {ForeignFormat::zstd, ForeignFormat::tar}};
    int n = 0;
    for (const auto &format : formats) {
        const QString label =
            QString::fromStdString(seedarc::experimental::foreign_format_label(format));
        const QString archive = work.filePath(QStringLiteral("w.") + label);
        PackRequest req = makePackReq(fromFsPath(src), archive, QStringLiteral("faster"));
        req.foreignFormat = format;
        req.runtime.packJobs = 2;
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startPack(req));
            QVERIFY(waiter.wait());
            QVERIFY2(!waiter.failure.has_value(), qPrintable(label));
            QVERIFY2(waiter.foreignPackSummary.has_value(), qPrintable(label));
            QVERIFY(!waiter.packSummary.has_value());
            QCOMPARE(waiter.foreignPackSummary->files, std::uint64_t{2});
            QCOMPARE(waiter.foreignPackSummary->directories, std::uint64_t{2});
            QCOMPARE(waiter.foreignPackSummary->level, format.outer == ForeignFormat::zstd ? 6 : 3);
            QCOMPARE(waiter.foreignPackSummary->archive_bytes,
                     static_cast<std::uint64_t>(fs::file_size(toFsPath(archive))));
            verifyMonotonicProgress(waiter.progressEvents,
                                    {ProgressPhase::preparing, ProgressPhase::encoding});
        }
        const QString target = work.filePath(QStringLiteral("out-%1").arg(++n));
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startExtract(foreignExtractReq(archive, target)));
            QVERIFY(waiter.wait());
            QVERIFY2(waiter.foreignExtractSummary.has_value(), qPrintable(label));
            QCOMPARE(waiter.foreignExtractSummary->files, std::uint64_t{2});
        }
        QVERIFY(readBytes(toFsPath(target) / "dir" / "b.txt") == text);
        QVERIFY(fs::is_directory(toFsPath(target) / "empty"));
    }

    // A custom recipe has no level for another format; a directory does not fit one .gz stream.
    {
        PackRequest req =
            makePackReq(fromFsPath(src), work.filePath(QStringLiteral("r1.zip")), QString());
        req.compression.customRecipeOrSeed = QStringLiteral("0x1");
        req.foreignFormat = ForeignLayers{ForeignFormat::zip, {}};
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(req));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, seedarc::ErrorCode::invalid_argument);
    }
    {
        PackRequest req = makePackReq(fromFsPath(src), work.filePath(QStringLiteral("r2.gz")));
        req.foreignFormat = ForeignLayers{ForeignFormat::gzip, {}};
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(req));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, seedarc::ErrorCode::invalid_argument);
    }
    QVERIFY(!fs::exists(toFsPath(work.filePath(QStringLiteral("r1.zip")))));
    QVERIFY(!fs::exists(toFsPath(work.filePath(QStringLiteral("r2.gz")))));

    // FMT-002: zip and 7z encrypted with the password the pack page asked for; extracting needs
    // it, and a 7z with encrypted names cannot even be listed without it.
    const QString password = QStringLiteral("Secret pw!");
    for (const bool names : {false, true}) {
        const ForeignLayers format{names ? ForeignFormat::seven_zip : ForeignFormat::zip, {}};
        const QString archive =
            work.filePath(names ? QStringLiteral("e.7z") : QStringLiteral("e.zip"));
        PackRequest req = makePackReq(fromFsPath(src), archive, QStringLiteral("faster"));
        req.foreignFormat = format;
        req.password = password;
        req.encryptNames = names;
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startPack(req));
            QVERIFY(waiter.wait());
            QVERIFY2(waiter.foreignPackSummary.has_value(), qPrintable(archive));
            QVERIFY(waiter.foreignPackSummary->encrypted);
            QCOMPARE(waiter.foreignPackSummary->names_encrypted, names);
        }
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startExtract(
                foreignExtractReq(archive, work.filePath(QStringLiteral("e-none-%1").arg(++n)))));
            QVERIFY(waiter.wait());
            QVERIFY(waiter.failure.has_value());
            QCOMPARE(waiter.failure->message,
                     passwordMessage(seedarc::experimental::foreign_password_needed));
        }
        const QString target = work.filePath(QStringLiteral("e-out-%1").arg(++n));
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startExtract(foreignExtractReq(archive, target, password)));
            QVERIFY(waiter.wait());
            QVERIFY2(waiter.foreignExtractSummary.has_value(), qPrintable(archive));
        }
        QVERIFY(readBytes(toFsPath(target) / "dir" / "b.txt") == text);
    }
    QVERIFY(!hasSeedarcTempLeftovers(toFsPath(work.path())));
}

// Something takes the output's name while it is written: the finished output gets the next name and
// the work is not done again.
void GuiControllerTests::takenNameKeepsTheFinishedOutput() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString source = temp.filePath(QStringLiteral("源.bin"));
    QVERIFY(writeBytes(toFsPath(source), makeDeterministicBytes(24U << 20U, 5)));
    const seedarc::experimental::ForeignLayers zip{seedarc::experimental::ForeignFormat::zip,
                                                   std::nullopt};
    OperationRunner runner;
    int n = 0;
    // Runs `start` until the name was taken in time: the test may be too late on a busy machine.
    const auto race = [&](bool directory, const auto &start) -> QString {
        for (int attempt = 0; attempt < 10; ++attempt) {
            const QString first = temp.filePath(QStringLiteral("出%1").arg(++n));
            const QString second = first + QStringLiteral(" (2)");
            QStringList renamed;
            const auto connection =
                QObject::connect(&runner, &OperationRunner::outputRenamed, &runner,
                                 [&](const QString &path) { renamed += path; });
            OperationWaiter waiter(runner);
            bool taken = false;
            waiter.onProgress = [&](ProgressPhase phase, quint64, quint64) {
                if (taken || phase == ProgressPhase::preparing || fs::exists(toFsPath(first))) {
                    return;
                }
                taken = directory ? fs::create_directory(toFsPath(first))
                                  : writeUtf8Text(toFsPath(first), "theirs");
            };
            const bool ended = start(first, [second]() { return second; }) && waiter.wait();
            QObject::disconnect(connection);
            if (!ended || waiter.failure || waiter.terminalCount != 1 ||
                waiter.runningHistory != std::vector<bool>{true, false}) {
                return {};
            }
            if (renamed.isEmpty()) {
                continue;
            }
            const bool theirs =
                directory ? fs::is_empty(toFsPath(first)) : fs::file_size(toFsPath(first)) == 6;
            return theirs && renamed == QStringList{second} ? second : QString();
        }
        return {};
    };
    for (const bool foreign : {false, true}) {
        const QString archive = race(false, [&](const QString &out, std::function<QString()> next) {
            PackRequest request = makePackReq(source, out, QStringLiteral("fastest"));
            request.nextOutput = std::move(next);
            if (foreign) {
                request.foreignFormat = zip;
            }
            return runner.startPack(request);
        });
        QVERIFY2(!archive.isEmpty(), foreign ? "zip" : "pack");
        const QString folder = race(true, [&](const QString &out, std::function<QString()> next) {
            ExtractRequest request = makeExtractReq(archive, out);
            request.nextOutput = std::move(next);
            request.foreign = foreign;
            return runner.startExtract(request);
        });
        QVERIFY2(!folder.isEmpty(), foreign ? "unzip" : "extract");
        QVERIFY(readBytes(toFsPath(folder) / toFsPath(QStringLiteral("源.bin"))) ==
                readBytes(toFsPath(source)));
    }
    QVERIFY(!hasSeedarcTempLeftovers(toFsPath(temp.path())));
}

QTEST_GUILESS_MAIN(GuiControllerTests)

#include "gui_controller_tests.moc"
