// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive_table_model.hpp"
#include "operation_runner.hpp"
#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QObject>
#include <QSortFilterProxyModel>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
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
using seedarc::experimental::expansion_is_suspicious;
using seedarc::experimental::expansion_warn_min_bytes;
using seedarc::experimental::expansion_warn_ratio;
using seedarc::experimental::ExtractSummary;
using seedarc::experimental::ListedFile;
using seedarc::experimental::PackSummary;
using seedarc::experimental::ProgressPhase;
using seedarc::experimental::VerifySummary;
using seedarc::gui::ArchiveTableModel;
using seedarc::gui::defaultParallelJobs;
using seedarc::gui::errorTitle;
using seedarc::gui::formatBytes;
using seedarc::gui::formatBytesDetailed;
using seedarc::gui::formatSeedHex;
using seedarc::gui::formatTimestampNs;
using seedarc::gui::fromArchivePath;
using seedarc::gui::fromFsPath;
using seedarc::gui::OperationKind;
using seedarc::gui::OperationRunner;
using seedarc::gui::progressPhaseText;
using seedarc::gui::tierDisplayName;
using seedarc::gui::toFsPath;

// Isolated temporary directory that always removes all contents on scope exit,
// even if a test fails early via QVERIFY/QCOMPARE.
class ScopedTempDir {
  public:
    ScopedTempDir() { dir_.setAutoRemove(true); }

    ~ScopedTempDir() {
        const QString p = dir_.path();
        if (!p.isEmpty()) {
            std::error_code ec;
            fs::remove_all(toFsPath(p), ec);
        }
    }

    ScopedTempDir(const ScopedTempDir &) = delete;
    ScopedTempDir &operator=(const ScopedTempDir &) = delete;

    [[nodiscard]] bool isValid() const { return dir_.isValid(); }
    [[nodiscard]] QString path() const { return dir_.path(); }
    [[nodiscard]] fs::path fsPath() const { return toFsPath(dir_.path()); }

    [[nodiscard]] QString filePath(const QString &rel) const { return dir_.filePath(rel); }
    [[nodiscard]] fs::path fsChild(const QString &rel) const {
        return toFsPath(dir_.filePath(rel));
    }

  private:
    QTemporaryDir dir_;
};

struct ProgressEvent {
    ProgressPhase phase = ProgressPhase::preparing;
    quint64 done = 0;
    quint64 total = 0;
};

struct ExpansionPromptEvent {
    quint64 outputBytes = 0;
    quint64 archiveBytes = 0;
};

struct FailureEvent {
    OperationKind kind = OperationKind::None;
    ErrorCode code = ErrorCode::io_error;
    QString title;
    QString message;
};

// Connects to every signal on OperationRunner before an operation starts and waits
// deterministically for the terminal signal without busy polling.
class OperationWaiter {
  public:
    explicit OperationWaiter(OperationRunner &runner) {
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::runningChanged,
                             [this](bool running) { runningHistory.push_back(running); }));
        conns_.push_back(QObject::connect(&runner, &OperationRunner::progressChanged,
                                          [this](ProgressPhase phase, quint64 done, quint64 total) {
                                              progressEvents.push_back(
                                                  ProgressEvent{phase, done, total});
                                              if (onProgress) {
                                                  onProgress(phase, done, total);
                                              }
                                          }));
        conns_.push_back(QObject::connect(&runner, &OperationRunner::expansionConfirmationRequired,
                                          [this](quint64 outputBytes, quint64 archiveBytes) {
                                              expansionPrompts.push_back(
                                                  ExpansionPromptEvent{outputBytes, archiveBytes});
                                              if (onExpansionPrompt) {
                                                  onExpansionPrompt(outputBytes, archiveBytes);
                                              }
                                          }));
        conns_.push_back(QObject::connect(&runner, &OperationRunner::packFinished,
                                          [this](const PackSummary &summary) {
                                              packSummary = summary;
                                              markDone();
                                          }));
        conns_.push_back(QObject::connect(&runner, &OperationRunner::extractFinished,
                                          [this](const ExtractSummary &summary) {
                                              extractSummary = summary;
                                              markDone();
                                          }));
        conns_.push_back(QObject::connect(&runner, &OperationRunner::verifyFinished,
                                          [this](const VerifySummary &summary) {
                                              verifySummary = summary;
                                              markDone();
                                          }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::inspectFinished,
                             [this](const ArchiveDescription &desc, const ArchiveListing &list) {
                                 description = desc;
                                 listing = list;
                                 markDone();
                             }));
        conns_.push_back(QObject::connect(&runner, &OperationRunner::operationCancelled,
                                          [this](OperationKind kind) {
                                              cancelledKind = kind;
                                              markDone();
                                          }));
        conns_.push_back(QObject::connect(&runner, &OperationRunner::operationFailed,
                                          [this](OperationKind kind, ErrorCode code,
                                                 const QString &title, const QString &message) {
                                              failure = FailureEvent{kind, code, title, message};
                                              markDone();
                                          }));
    }

    ~OperationWaiter() {
        for (const auto &conn : conns_) {
            QObject::disconnect(conn);
        }
    }

    OperationWaiter(const OperationWaiter &) = delete;
    OperationWaiter &operator=(const OperationWaiter &) = delete;

    [[nodiscard]] bool wait(int timeoutMs = 120000) {
        if (done) {
            return true;
        }
        QEventLoop loop;
        activeLoop_ = &loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        timer.start(timeoutMs);
        loop.exec();
        activeLoop_ = nullptr;
        return done;
    }

    std::function<void(ProgressPhase, quint64, quint64)> onProgress;
    std::function<void(quint64, quint64)> onExpansionPrompt;

    bool done = false;
    int terminalCount = 0;
    std::vector<bool> runningHistory;
    std::vector<ProgressEvent> progressEvents;
    std::vector<ExpansionPromptEvent> expansionPrompts;
    std::optional<PackSummary> packSummary;
    std::optional<ExtractSummary> extractSummary;
    std::optional<VerifySummary> verifySummary;
    std::optional<ArchiveDescription> description;
    std::optional<ArchiveListing> listing;
    std::optional<OperationKind> cancelledKind;
    std::optional<FailureEvent> failure;

  private:
    void markDone() {
        ++terminalCount;
        done = true;
        if (activeLoop_ != nullptr) {
            activeLoop_->quit();
        }
    }

    std::vector<QMetaObject::Connection> conns_;
    QEventLoop *activeLoop_ = nullptr;
};

[[nodiscard]] std::int64_t floorTo100Ns(std::int64_t ns) noexcept {
    constexpr std::int64_t kStep = 100;
    std::int64_t rem = ns % kStep;
    if (rem < 0) {
        rem += kStep;
    }
    return ns - rem;
}

void setMtimeNs(const fs::path &path, std::int64_t nsSinceEpoch) {
    const std::int64_t rounded = floorTo100Ns(nsSinceEpoch);
#if defined(_WIN32)
    constexpr std::int64_t kTicks1601To1970 = 116444736000000000LL;
    const fs::file_time_type t{fs::file_time_type::duration{rounded / 100 + kTicks1601To1970}};
#else
    const std::chrono::sys_time<std::chrono::nanoseconds> sys{std::chrono::nanoseconds{rounded}};
    const auto t =
        std::chrono::time_point_cast<fs::file_time_type::duration>(fs::file_clock::from_sys(sys));
#endif
    fs::last_write_time(path, t);
}

[[nodiscard]] std::int64_t readMtimeNs(const fs::path &path) {
    const auto t = fs::last_write_time(path);
#if defined(_WIN32)
    constexpr std::int64_t kTicks1601To1970 = 116444736000000000LL;
    const auto ticks = static_cast<std::int64_t>(t.time_since_epoch().count());
    return (ticks - kTicks1601To1970) * 100LL;
#else
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
    return std::chrono::duration_cast<std::chrono::nanoseconds>(sys.time_since_epoch()).count();
#endif
}

[[nodiscard]] bool writeBytes(const fs::path &path, const std::vector<std::uint8_t> &bytes) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) {
        return false;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    if (!bytes.empty()) {
        out.write(reinterpret_cast<const char *>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    return static_cast<bool>(out);
}

[[nodiscard]] bool writeUtf8Text(const fs::path &path, std::string_view text) {
    std::vector<std::uint8_t> bytes(text.size());
    std::transform(text.begin(), text.end(), bytes.begin(),
                   [](char ch) { return static_cast<std::uint8_t>(ch); });
    return writeBytes(path, bytes);
}

[[nodiscard]] std::optional<std::vector<std::uint8_t>> readBytes(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0) {
        return std::nullopt;
    }
    in.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(size));
    if (size > 0) {
        in.read(reinterpret_cast<char *>(out.data()), size);
        if (!in) {
            return std::nullopt;
        }
    }
    return out;
}

[[nodiscard]] std::vector<std::uint8_t> makeDeterministicBytes(std::size_t size,
                                                               std::uint64_t seed) {
    std::vector<std::uint8_t> out(size);
    std::uint64_t state = seed;
    for (std::size_t i = 0; i < size; ++i) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        // Mix semi-compressible runs with high-entropy bytes so both Zstd and LZMA2 work hard.
        if ((i & 0xFFu) < 48u) {
            out[i] = static_cast<std::uint8_t>((i ^ seed) & 0x3Fu);
        } else {
            out[i] = static_cast<std::uint8_t>(state >> 56);
        }
    }
    return out;
}

[[nodiscard]] bool hasSeedarcTempLeftovers(const fs::path &dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) {
        return false;
    }
    for (const auto &entry : fs::directory_iterator(dir, ec)) {
        if (ec) {
            return true;
        }
        const QString name = fromFsPath(entry.path().filename());
        if (name.startsWith(QStringLiteral(".seedarc-"))) {
            return true;
        }
    }
    return false;
}

struct TreeSnapshot {
    std::map<QString, std::vector<std::uint8_t>> files;
    std::map<QString, std::int64_t> mtimesNs;
    std::set<QString> directories;
};

[[nodiscard]] std::optional<TreeSnapshot> snapshotTree(const fs::path &root) {
    TreeSnapshot snap;
    std::error_code ec;
    for (const auto &entry : fs::recursive_directory_iterator(root, ec)) {
        if (ec) {
            return std::nullopt;
        }
        const fs::path rel = fs::relative(entry.path(), root, ec);
        if (ec) {
            return std::nullopt;
        }
        QString key = fromFsPath(rel);
        key.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (entry.is_directory(ec)) {
            snap.directories.insert(key);
        } else if (entry.is_regular_file(ec)) {
            auto bytes = readBytes(entry.path());
            if (!bytes) {
                return std::nullopt;
            }
            snap.files.emplace(key, std::move(*bytes));
            snap.mtimesNs.emplace(key, floorTo100Ns(readMtimeNs(entry.path())));
        }
    }
    return snap;
}

[[nodiscard]] std::optional<ErrorCode> parseErrorCode(std::string_view name) {
    if (name == "invalid_argument") {
        return ErrorCode::invalid_argument;
    }
    if (name == "arithmetic_overflow") {
        return ErrorCode::arithmetic_overflow;
    }
    if (name == "not_implemented") {
        return ErrorCode::not_implemented;
    }
    if (name == "malformed_archive") {
        return ErrorCode::malformed_archive;
    }
    if (name == "unsupported_feature") {
        return ErrorCode::unsupported_feature;
    }
    if (name == "resource_limit") {
        return ErrorCode::resource_limit;
    }
    if (name == "unsafe_path") {
        return ErrorCode::unsafe_path;
    }
    if (name == "io_error") {
        return ErrorCode::io_error;
    }
    if (name == "output_conflict") {
        return ErrorCode::output_conflict;
    }
    if (name == "integrity_error") {
        return ErrorCode::integrity_error;
    }
    if (name == "cancelled") {
        return ErrorCode::cancelled;
    }
    return std::nullopt;
}

void verifyMonotonicProgress(const std::vector<ProgressEvent> &events,
                             const std::vector<ProgressPhase> &expectedOrder) {
    QVERIFY(!events.empty());

    std::vector<ProgressPhase> observedPhases;
    std::size_t idx = 0;
    while (idx < events.size()) {
        const ProgressPhase phase = events[idx].phase;
        observedPhases.push_back(phase);
        QCOMPARE(events[idx].done, quint64{0});
        quint64 prevDone = 0;
        const quint64 phaseTotal = events[idx].total;
        while (idx < events.size() && events[idx].phase == phase) {
            QVERIFY(events[idx].done >= prevDone);
            if (phaseTotal > 0) {
                QCOMPARE(events[idx].total, phaseTotal);
                QVERIFY(events[idx].done <= phaseTotal);
            } else {
                QCOMPARE(events[idx].total, quint64{0});
            }
            prevDone = events[idx].done;
            ++idx;
        }
        if (phaseTotal > 0) {
            QCOMPARE(prevDone, phaseTotal);
        }
    }
    QCOMPARE(observedPhases, expectedOrder);
}

} // namespace

class GuiControllerTests : public QObject {
    Q_OBJECT

  private slots:
    void roundTripChineseTreeAndSelectiveExtract();
    void outputConflictLeavesExistingUntouched();
    void badArchivesRejectedWithoutCrashOrLeftovers();
    void cancellationCleanupAndEventLoopResponsiveness();
    void suspiciousExpansionConfirmation();
    void pathUtilsAndFormatters();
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

    // Distinct modification times (including 100 ns ticks and pre-1970 UTC).
    constexpr std::int64_t kBaseTimeNs = 1577934245000000000LL; // 2020-01-02 03:04:05 UTC
    setMtimeNs(fileHello, kBaseTimeNs + 300);
    setMtimeNs(fileAlias, kBaseTimeNs + 1'000'000'700LL);
    setMtimeNs(fileEmpty, kBaseTimeNs + 2'000'000'100LL);
    setMtimeNs(fileBinary, kBaseTimeNs + 86'400'000'000'500LL);
    setMtimeNs(fileAscii, 0LL);                                 // 1970-01-01 00:00:00 UTC
    setMtimeNs(filePre1970, -14'182'940'000'000'000LL + 400LL); // 1969-07-20 20:17:40.000000400 UTC

    const auto srcSnap = snapshotTree(srcFs);
    QVERIFY(srcSnap.has_value());
    QCOMPARE(srcSnap->files.size(), std::size_t{6});
    QVERIFY(srcSnap->directories.contains(QStringLiteral("中文数据/空目录")));
    QVERIFY(srcSnap->directories.contains(QStringLiteral("中文数据/嵌套/更深/空子目录")));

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

    // 1. Pack through OperationRunner::startPack
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(srcDir, archivePath, QStringLiteral("fastest")));
        QVERIFY(runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::Pack);
        // Reject concurrent second operation while one is running.
        QVERIFY(!runner.startVerify(archivePath));

        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!runner.isRunning());
        QCOMPARE(runner.currentOperation(), OperationKind::None);
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(!waiter.cancelledKind.has_value());
        QVERIFY(waiter.packSummary.has_value());

        QCOMPARE(waiter.packSummary->files, std::uint64_t{6});
        QCOMPARE(waiter.packSummary->empty_directories, std::uint64_t{2});
        QCOMPARE(waiter.packSummary->input_bytes, expectedInputBytes);
        QVERIFY(waiter.packSummary->archive_bytes > 0);
        QVERIFY(waiter.packSummary->frames >= 1);

        verifyMonotonicProgress(
            waiter.progressEvents,
            {ProgressPhase::preparing, ProgressPhase::encoding, ProgressPhase::checking});
        QCOMPARE(waiter.progressEvents.front().total, quint64{0});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(archiveParent)));
    }

    // 2. Inspect through OperationRunner::startInspect + ArchiveTableModel + QSortFilterProxyModel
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
        QCOMPARE(inspectedDesc.generations.size(), std::size_t{1});
        QCOMPARE(inspectedDesc.expanded_bytes, expectedInputBytes);

        QCOMPARE(inspectedList.files.size(), std::size_t{6});
        QCOMPARE(inspectedList.empty_directories.size(), std::size_t{2});

        ArchiveTableModel model;
        QCOMPARE(model.columnCount(), static_cast<int>(ArchiveTableModel::ColumnCount));
        for (int col = 0; col < ArchiveTableModel::ColumnCount; ++col) {
            QVERIFY(!model.headerData(col, Qt::Horizontal, Qt::DisplayRole).toString().isEmpty());
        }
        QCOMPARE(
            model.headerData(ArchiveTableModel::ColumnModified, Qt::Horizontal, Qt::DisplayRole)
                .toString(),
            QStringLiteral("修改时间 (UTC)"));
        QVERIFY(model.headerData(0, Qt::Vertical, Qt::DisplayRole).isNull());

        model.setFiles(inspectedList.files);
        QCOMPARE(model.rowCount(), 6);
        QCOMPARE(model.rowCount(model.index(0, 0)), 0);
        QCOMPARE(model.columnCount(model.index(0, 0)), 0);

        bool sawChineseHello = false;
        bool sawAliasYes = false;
        bool sawAliasNo = false;
        for (int row = 0; row < model.rowCount(); ++row) {
            const QString displayPath =
                model.data(model.index(row, ArchiveTableModel::ColumnPath), Qt::DisplayRole)
                    .toString();
            QCOMPARE(displayPath, model.archivePathAt(row));
            QVERIFY(model.fileAt(row) != nullptr);
            if (displayPath == QStringLiteral("测试目录/子目录/你好世界.txt")) {
                sawChineseHello = true;
            }
            const QString aliasText =
                model.data(model.index(row, ArchiveTableModel::ColumnAlias), Qt::DisplayRole)
                    .toString();
            if (aliasText == QStringLiteral("是")) {
                sawAliasYes = true;
            } else if (aliasText == QStringLiteral("否")) {
                sawAliasNo = true;
            }
            QVERIFY(!model.data(model.index(row, ArchiveTableModel::ColumnSize), Qt::ToolTipRole)
                         .toString()
                         .isEmpty());
        }
        QVERIFY(sawChineseHello);
        QVERIFY(sawAliasYes);
        QVERIFY(sawAliasNo);

        // Numeric sorting via QSortFilterProxyModel using Qt::UserRole.
        QSortFilterProxyModel proxy;
        proxy.setSourceModel(&model);
        proxy.setSortRole(Qt::UserRole);

        // Sort by size ascending and descending (must compare numerically, not "512 B" > "64.31
        // KiB").
        proxy.sort(ArchiveTableModel::ColumnSize, Qt::AscendingOrder);
        std::uint64_t prevSize = 0;
        for (int r = 0; r < proxy.rowCount(); ++r) {
            const int srcRow = proxy.mapToSource(proxy.index(r, 0)).row();
            const ListedFile *file = model.fileAt(srcRow);
            QVERIFY(file != nullptr);
            QVERIFY(file->size >= prevSize);
            prevSize = file->size;
        }
        QCOMPARE(model.fileAt(proxy.mapToSource(proxy.index(0, 0)).row())->size, std::uint64_t{0});
        QCOMPARE(model.fileAt(proxy.mapToSource(proxy.index(proxy.rowCount() - 1, 0)).row())->size,
                 static_cast<std::uint64_t>(binaryPayload.size()));

        proxy.sort(ArchiveTableModel::ColumnSize, Qt::DescendingOrder);
        prevSize = std::numeric_limits<std::uint64_t>::max();
        for (int r = 0; r < proxy.rowCount(); ++r) {
            const int srcRow = proxy.mapToSource(proxy.index(r, 0)).row();
            const ListedFile *file = model.fileAt(srcRow);
            QVERIFY(file != nullptr);
            QVERIFY(file->size <= prevSize);
            prevSize = file->size;
        }

        // Sort by modified timestamp ascending (pre-1970 negative timestamp must come first).
        proxy.sort(ArchiveTableModel::ColumnModified, Qt::AscendingOrder);
        std::int64_t prevModified = std::numeric_limits<std::int64_t>::min();
        for (int r = 0; r < proxy.rowCount(); ++r) {
            const int srcRow = proxy.mapToSource(proxy.index(r, 0)).row();
            const ListedFile *file = model.fileAt(srcRow);
            QVERIFY(file != nullptr);
            QVERIFY(file->modified >= prevModified);
            prevModified = file->modified;
        }
        QVERIFY(model.fileAt(proxy.mapToSource(proxy.index(0, 0)).row())->modified < 0);

        // Sort by frames and generation.
        proxy.sort(ArchiveTableModel::ColumnFrames, Qt::AscendingOrder);
        std::uint32_t prevFrames = 0;
        for (int r = 0; r < proxy.rowCount(); ++r) {
            const int srcRow = proxy.mapToSource(proxy.index(r, 0)).row();
            const ListedFile *file = model.fileAt(srcRow);
            QVERIFY(file != nullptr);
            QVERIFY(file->frames >= prevFrames);
            prevFrames = file->frames;
        }

        proxy.sort(ArchiveTableModel::ColumnGeneration, Qt::AscendingOrder);
        std::uint32_t prevGen = 0;
        for (int r = 0; r < proxy.rowCount(); ++r) {
            const int srcRow = proxy.mapToSource(proxy.index(r, 0)).row();
            const ListedFile *file = model.fileAt(srcRow);
            QVERIFY(file != nullptr);
            QVERIFY(file->generation >= prevGen);
            prevGen = file->generation;
        }

        QVERIFY(model.archivePathAt(-1).isEmpty());
        QCOMPARE(model.fileAt(999), nullptr);
        model.clear();
        QCOMPARE(model.rowCount(), 0);
    }

    // 3. Verify through OperationRunner::startVerify
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startVerify(archivePath));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(waiter.verifySummary.has_value());

        QCOMPARE(waiter.verifySummary->files, inspectedDesc.files);
        QCOMPARE(waiter.verifySummary->bytes, inspectedDesc.expanded_bytes);
        QCOMPARE(waiter.verifySummary->frames, inspectedDesc.frames);
        verifyMonotonicProgress(waiter.progressEvents, {ProgressPhase::decoding});
    }

    // 4. Full extract into a new (non-existent) Chinese-named directory
    const QString extractParent = temp.filePath(QStringLiteral("解压容器目录"));
    fs::create_directories(toFsPath(extractParent), ec);
    QVERIFY(!ec);
    const QString extractDir = extractParent + QStringLiteral("/完整解压目标");
    QVERIFY(!fs::exists(toFsPath(extractDir)));

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(archivePath, extractDir));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.extractSummary.has_value());
        QCOMPARE(waiter.extractSummary->files, std::uint64_t{6});
        QCOMPARE(waiter.extractSummary->bytes, expectedInputBytes);
        verifyMonotonicProgress(waiter.progressEvents,
                                {ProgressPhase::decoding, ProgressPhase::checking});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(extractParent)));
    }

    const auto dstSnap = snapshotTree(toFsPath(extractDir));
    QVERIFY(dstSnap.has_value());
    QCOMPARE(dstSnap->files, srcSnap->files);
    QCOMPARE(dstSnap->directories, srcSnap->directories);
    QCOMPARE(dstSnap->mtimesNs, srcSnap->mtimesNs);

    // Also verify extracted mtimes match the archive index's 100 ns values.
    for (const ListedFile &lf : inspectedList.files) {
        const QString key = fromArchivePath(lf.path);
        QVERIFY(dstSnap->mtimesNs.contains(key));
        QCOMPARE(dstSnap->mtimesNs.at(key), floorTo100Ns(lf.modified));
    }

    // 5. Selective extraction of a single Chinese file path
    const QString selectiveDir = extractParent + QStringLiteral("/部分解压目标");
    QVERIFY(!fs::exists(toFsPath(selectiveDir)));
    const QString selectedRel = QStringLiteral("测试目录/子目录/你好世界.txt");

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(archivePath, selectiveDir, QStringList{selectedRel}));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(!waiter.failure.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "");
        QVERIFY(waiter.extractSummary.has_value());
        QCOMPARE(waiter.extractSummary->files, std::uint64_t{1});
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(extractParent)));
    }

    const auto selSnap = snapshotTree(toFsPath(selectiveDir));
    QVERIFY(selSnap.has_value());
    QCOMPARE(selSnap->files.size(), std::size_t{1});
    QVERIFY(selSnap->files.contains(selectedRel));
    QCOMPARE(selSnap->files.at(selectedRel), srcSnap->files.at(selectedRel));
    QCOMPARE(selSnap->mtimesNs.at(selectedRel), srcSnap->mtimesNs.at(selectedRel));
    QVERIFY(!selSnap->directories.contains(QStringLiteral("中文数据/空目录")));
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

    // 1. Pack into an already-existing .sarc path
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(srcDir, existingArchive, QStringLiteral("fastest")));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.packSummary.has_value());
        QVERIFY(!waiter.cancelledKind.has_value());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Pack);
        QCOMPARE(waiter.failure->code, ErrorCode::output_conflict);
        QCOMPARE(waiter.failure->title, errorTitle(ErrorCode::output_conflict));
        QVERIFY(!waiter.failure->title.isEmpty());
        QVERIFY(!waiter.failure->message.isEmpty());
    }
    QCOMPARE(readBytes(toFsPath(existingArchive)), archiveSentinelBytes);
    QVERIFY(!hasSeedarcTempLeftovers(temp.fsPath()));

    // Create a valid archive first for the extract conflict test.
    const QString validArchive = temp.filePath(QStringLiteral("valid.sarc"));
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(srcDir, validArchive, QStringLiteral("fastest")));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.packSummary.has_value());
    }

    // 2. Extract into an already-existing directory
    const QString existingTargetDir = temp.filePath(QStringLiteral("existing_target_dir"));
    const fs::path sentinelFile = toFsPath(existingTargetDir) / "keep_untouched.txt";
    QVERIFY(writeUtf8Text(sentinelFile, "EXISTING_TARGET_DIR_SENTINEL"));
    const auto beforeTargetSnap = snapshotTree(toFsPath(existingTargetDir));
    QVERIFY(beforeTargetSnap.has_value());

    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(validArchive, existingTargetDir));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(!waiter.extractSummary.has_value());
        QVERIFY(!waiter.cancelledKind.has_value());
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->kind, OperationKind::Extract);
        QCOMPARE(waiter.failure->code, ErrorCode::output_conflict);
        QCOMPARE(waiter.failure->title, errorTitle(ErrorCode::output_conflict));
        QVERIFY(!waiter.failure->title.isEmpty());
        QVERIFY(!waiter.failure->message.isEmpty());
    }

    const auto afterTargetSnap = snapshotTree(toFsPath(existingTargetDir));
    QVERIFY(afterTargetSnap.has_value());
    QCOMPARE(afterTargetSnap->files, beforeTargetSnap->files);
    QCOMPARE(afterTargetSnap->directories, beforeTargetSnap->directories);
    QVERIFY(!hasSeedarcTempLeftovers(temp.fsPath()));

    // 3. Invalid tier name rejected cleanly without crashing
    {
        OperationWaiter waiter(runner);
        const QString unusedOut = temp.filePath(QStringLiteral("unused_bad_tier.sarc"));
        QVERIFY(runner.startPack(srcDir, unusedOut, QStringLiteral("nonexistent_tier")));
        QVERIFY(waiter.wait());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.failure.has_value());
        QCOMPARE(waiter.failure->code, ErrorCode::invalid_argument);
        QVERIFY(!waiter.failure->title.isEmpty());
        QVERIFY(!waiter.failure->message.isEmpty());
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
        QVERIFY(fields[1] == "open" || fields[1] == "data");

        const QString fileName =
            QString::fromUtf8(fields[0].data(), static_cast<qsizetype>(fields[0].size()));
        listedNames.insert(fileName);
        cases.push_back(BadCase{
            fileName,
            QString::fromUtf8(fields[1].data(), static_cast<qsizetype>(fields[1].size())),
            *code,
        });
    }

    // Verify directory is non-empty and every .sarc (other than base.sarc) is covered.
    std::size_t diskBadCount = 0;
    for (const auto &entry : fs::directory_iterator(badDir)) {
        const QString name = fromFsPath(entry.path().filename());
        if (name.endsWith(QStringLiteral(".sarc")) && name != QStringLiteral("base.sarc")) {
            ++diskBadCount;
            QVERIFY2(listedNames.contains(name),
                     qPrintable(QStringLiteral("Unlisted bad sample: ") + name));
        }
    }
    QVERIFY(diskBadCount > 0);
    QCOMPARE(diskBadCount, cases.size());

    ScopedTempDir work;
    QVERIFY(work.isValid());
    OperationRunner runner;

    // Sanity check: base.sarc is the valid baseline archive and must succeed inspect & verify.
    const fs::path baseArchive = badDir / "base.sarc";
    if (fs::exists(baseArchive)) {
        OperationWaiter inspectBase(runner);
        QVERIFY(runner.startInspect(fromFsPath(baseArchive)));
        QVERIFY(inspectBase.wait());
        QVERIFY(inspectBase.description.has_value());

        OperationWaiter verifyBase(runner);
        QVERIFY(runner.startVerify(fromFsPath(baseArchive)));
        QVERIFY(verifyBase.wait());
        QVERIFY(verifyBase.verifySummary.has_value());
    }

    int caseIndex = 0;
    for (const BadCase &tc : cases) {
        const QString archivePath = fromFsPath(badDir / toFsPath(tc.fileName));
        QVERIFY2(fs::exists(toFsPath(archivePath)), qPrintable(tc.fileName));

        // 1. Inspect
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startInspect(archivePath));
            QVERIFY(waiter.wait());
            QCOMPARE(waiter.terminalCount, 1);
            if (tc.stage == QStringLiteral("open")) {
                QVERIFY2(waiter.failure.has_value(),
                         qPrintable(QStringLiteral("Inspect should fail for ") + tc.fileName));
                QCOMPARE(waiter.failure->kind, OperationKind::Inspect);
                QCOMPARE(waiter.failure->code, tc.expectedCode);
                QCOMPARE(waiter.failure->title, errorTitle(tc.expectedCode));
                QVERIFY(!waiter.failure->title.isEmpty());
                QVERIFY(!waiter.failure->message.isEmpty());
            } else {
                // stage == "data" (e.g. frame-byte.sarc, split-crc.sarc): index is intact,
                // so inspect reads header+index cleanly without crashing.
                QVERIFY2(waiter.description.has_value() && waiter.listing.has_value(),
                         qPrintable(QStringLiteral("Inspect should read intact index for ") +
                                    tc.fileName));
            }
        }

        // 2. Verify (must ALWAYS fail for every bad archive)
        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startVerify(archivePath));
            QVERIFY(waiter.wait());
            QCOMPARE(waiter.terminalCount, 1);
            QVERIFY2(waiter.failure.has_value(),
                     qPrintable(QStringLiteral("Verify should fail for ") + tc.fileName));
            QCOMPARE(waiter.failure->kind, OperationKind::Verify);
            QCOMPARE(waiter.failure->code, tc.expectedCode);
            QCOMPARE(waiter.failure->title, errorTitle(tc.expectedCode));
            QVERIFY(!waiter.failure->title.isEmpty());
            QVERIFY(!waiter.failure->message.isEmpty());
        }

        // 3. Extract (must ALWAYS fail, never create target dir, never leave .seedarc-*.tmp)
        const QString parentDir = work.filePath(QStringLiteral("extract_case_%1").arg(caseIndex++));
        std::error_code ec;
        fs::create_directories(toFsPath(parentDir), ec);
        QVERIFY(!ec);
        const QString targetDir = parentDir + QStringLiteral("/out");

        {
            OperationWaiter waiter(runner);
            QVERIFY(runner.startExtract(archivePath, targetDir));
            QVERIFY(waiter.wait());
            QCOMPARE(waiter.terminalCount, 1);
            QVERIFY2(waiter.failure.has_value(),
                     qPrintable(QStringLiteral("Extract should fail for ") + tc.fileName));
            QCOMPARE(waiter.failure->kind, OperationKind::Extract);
            QCOMPARE(waiter.failure->code, tc.expectedCode);
            QCOMPARE(waiter.failure->title, errorTitle(tc.expectedCode));
            QVERIFY(!waiter.failure->title.isEmpty());
            QVERIFY(!waiter.failure->message.isEmpty());
        }

        QVERIFY2(!fs::exists(toFsPath(targetDir)),
                 qPrintable(QStringLiteral("Target dir created for bad archive ") + tc.fileName));
        QVERIFY2(!hasSeedarcTempLeftovers(toFsPath(parentDir)),
                 qPrintable(QStringLiteral("Staging leftover for bad archive ") + tc.fileName));
    }
}

void GuiControllerTests::cancellationCleanupAndEventLoopResponsiveness() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());

    // Build ~38 MiB synthetic dataset (multiple files > 32 MiB frame limit so both pack and
    // extract span multiple frames and numerous files).
    const QString largeSrcDir = temp.filePath(QStringLiteral("large_src"));
    const fs::path largeSrcFs = toFsPath(largeSrcDir);
    std::uint64_t totalBytes = 0;

    constexpr int kLargeFileCount = 9;
    constexpr std::size_t kLargeFileSize = 4 * 1024 * 1024; // 36 MiB total
    for (int i = 0; i < kLargeFileCount; ++i) {
        const fs::path p =
            largeSrcFs / toFsPath(QStringLiteral("chunk_%1.bin").arg(i, 2, 10, QLatin1Char('0')));
        const auto data =
            makeDeterministicBytes(kLargeFileSize, 1000ULL + static_cast<std::uint64_t>(i));
        QVERIFY(writeBytes(p, data));
        totalBytes += data.size();
    }
    constexpr int kSmallFileCount = 64;
    constexpr std::size_t kSmallFileSize = 32 * 1024; // +2 MiB = 38 MiB total
    for (int i = 0; i < kSmallFileCount; ++i) {
        const fs::path p =
            largeSrcFs /
            toFsPath(QStringLiteral("many/file_%1.dat").arg(i, 3, 10, QLatin1Char('0')));
        const auto data =
            makeDeterministicBytes(kSmallFileSize, 5000ULL + static_cast<std::uint64_t>(i));
        QVERIFY(writeBytes(p, data));
        totalBytes += data.size();
    }

    OperationRunner runner;

    // 1. Pack cancellation + UI thread event-loop responsiveness check using "faster" (zstd-15).
    const QString packOutParent = temp.filePath(QStringLiteral("pack_cancel_dir"));
    std::error_code ec;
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
        QElapsedTimer totalTimer;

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
            // Let the UI event loop tick cleanly during encoding before cancelling.
            if (heartbeatTicks >= 15 && !cancelRequested) {
                triggerCancel();
            }
        });

        waiter.onProgress = [&](ProgressPhase phase, quint64 /*done*/, quint64 /*total*/) {
            if (phase == ProgressPhase::encoding && heartbeatTicks >= 8 && !cancelRequested) {
                triggerCancel();
            }
        };

        totalTimer.start();
        gapTimer.start();
        heartbeat.start();
        QVERIFY(runner.startPack(largeSrcDir, cancelledArchive, QStringLiteral("faster")));
        QVERIFY(waiter.wait(120000));
        heartbeat.stop();
        const qint64 elapsedMs = totalTimer.elapsed();

        qInfo("Pack cancel + responsiveness: data=%llu MiB, elapsed=%lld ms, 20ms_ticks=%d, "
              "max_gap=%lld ms",
              static_cast<unsigned long long>(totalBytes / (1024ULL * 1024ULL)),
              static_cast<long long>(elapsedMs), heartbeatTicks,
              static_cast<long long>(maxTickGapMs));

        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(waiter.cancelledKind.has_value(),
                 waiter.failure
                     ? qPrintable(QStringLiteral("Unexpected failure: ") + waiter.failure->message)
                     : "Pack finished instead of cancelling");
        QCOMPARE(*waiter.cancelledKind, OperationKind::Pack);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(!waiter.packSummary.has_value());
        QVERIFY(!runner.isRunning());

        // Event loop must remain responsive throughout the worker thread run.
        QVERIFY2(heartbeatTicks >= 10,
                 qPrintable(
                     QStringLiteral("Expected >= 10 UI timer ticks, got %1").arg(heartbeatTicks)));
        QVERIFY2(!fs::exists(toFsPath(cancelledArchive)),
                 "Cancelled pack must not leave output archive");
        QVERIFY2(!hasSeedarcTempLeftovers(toFsPath(packOutParent)),
                 "Cancelled pack must not leave .seedarc-*.tmp files");
    }

    // 2. Complete pack with "fastest" (also verifies event-loop responsiveness over full pack)
    //    followed by Extract cancellation & cleanup verification.
    const QString fullArchiveParent = temp.filePath(QStringLiteral("extract_cancel_dir"));
    fs::create_directories(toFsPath(fullArchiveParent), ec);
    QVERIFY(!ec);
    const QString fullArchive = fullArchiveParent + QStringLiteral("/payload.sarc");

    {
        OperationWaiter waiter(runner);
        QTimer heartbeat;
        heartbeat.setInterval(20);
        int heartbeatTicks = 0;
        QElapsedTimer totalTimer;
        QObject::connect(&heartbeat, &QTimer::timeout, [&]() { ++heartbeatTicks; });

        totalTimer.start();
        heartbeat.start();
        QVERIFY(runner.startPack(largeSrcDir, fullArchive, QStringLiteral("fastest")));
        QVERIFY(waiter.wait(120000));
        heartbeat.stop();
        const qint64 elapsedMs = totalTimer.elapsed();

        qInfo("Full fastest pack responsiveness: data=%llu MiB, elapsed=%lld ms, 20ms_ticks=%d",
              static_cast<unsigned long long>(totalBytes / (1024ULL * 1024ULL)),
              static_cast<long long>(elapsedMs), heartbeatTicks);

        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(waiter.packSummary.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "Pack did not finish");
        QVERIFY(waiter.packSummary->frames >= 2);
        QVERIFY(heartbeatTicks >= 5);
    }

    const QString cancelledExtractDir = fullArchiveParent + QStringLiteral("/cancelled_extract");
    QVERIFY(!fs::exists(toFsPath(cancelledExtractDir)));

    {
        OperationWaiter waiter(runner);
        bool cancelRequested = false;
        waiter.onProgress = [&](ProgressPhase phase, quint64 /*done*/, quint64 /*total*/) {
            if (!cancelRequested && phase == ProgressPhase::decoding) {
                cancelRequested = true;
                runner.cancel();
            }
        };

        QVERIFY(runner.startExtract(fullArchive, cancelledExtractDir));
        QVERIFY(waiter.wait(120000));

        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(waiter.cancelledKind.has_value(),
                 waiter.failure
                     ? qPrintable(QStringLiteral("Unexpected failure: ") + waiter.failure->message)
                     : "Extract finished instead of cancelling");
        QCOMPARE(*waiter.cancelledKind, OperationKind::Extract);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(!waiter.extractSummary.has_value());
        QVERIFY(!runner.isRunning());

        QVERIFY2(!fs::exists(toFsPath(cancelledExtractDir)),
                 "Cancelled extract must not create target directory");
        QVERIFY2(!hasSeedarcTempLeftovers(toFsPath(fullArchiveParent)),
                 "Cancelled extract must not leave .seedarc-*.tmp staging directory");
    }
}

void GuiControllerTests::suspiciousExpansionConfirmation() {
    // 1. Direct unit assertions on core expansion_is_suspicious thresholds.
    constexpr std::uint64_t kMinBytes = expansion_warn_min_bytes; // 1 GiB
    constexpr std::uint64_t kRatio = expansion_warn_ratio;        // 1000

    QVERIFY(!expansion_is_suspicious(0, 0));
    QVERIFY(!expansion_is_suspicious(kMinBytes - 1, 0));
    QVERIFY(!expansion_is_suspicious(kMinBytes - 1, 1));
    QVERIFY(expansion_is_suspicious(kMinBytes, 0));

    // At >= 1 GiB: ratio <= 1000 is not suspicious; ratio > 1000 is suspicious.
    constexpr std::uint64_t kTwoMiB = std::uint64_t{2} << 20;
    constexpr std::uint64_t kExactRatioOutput = kTwoMiB * kRatio; // 2000 MiB (>= 1 GiB)
    QVERIFY(kExactRatioOutput >= kMinBytes);
    QVERIFY(!expansion_is_suspicious(kExactRatioOutput, kTwoMiB));
    QVERIFY(!expansion_is_suspicious(kExactRatioOutput + (kRatio - 1), kTwoMiB));
    QVERIFY(expansion_is_suspicious(kExactRatioOutput + kRatio, kTwoMiB));
    QVERIFY(!expansion_is_suspicious(kMinBytes, kMinBytes / kRatio));
    QVERIFY(expansion_is_suspicious(kMinBytes, (kMinBytes / kRatio) - 1));

    // 2. Exercise OperationRunner's on_plan / promptMutex_ / promptCv_ paths on a real archive.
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

    std::uint64_t expectedOutputBytes = 0;
    std::uint64_t expectedArchiveBytes = 0;
    {
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(srcDir, archivePath, QStringLiteral("fastest")));
        QVERIFY(waiter.wait());
        QVERIFY(waiter.packSummary.has_value());
        expectedOutputBytes = waiter.packSummary->input_bytes;
        expectedArchiveBytes = waiter.packSummary->archive_bytes;
        QVERIFY(expectedOutputBytes > 0);
        QVERIFY(expectedArchiveBytes > 0);
    }

    // Force suspicious expansion prompt without needing >1 GiB of disk I/O.
    runner.setExpansionPredicate([](std::uint64_t, std::uint64_t) { return true; });

    // (a) Decline: responds false -> operationCancelled(Extract), zero target/staging leftovers.
    {
        const QString declineParent = temp.filePath(QStringLiteral("decline_parent"));
        std::error_code ec;
        fs::create_directories(toFsPath(declineParent), ec);
        QVERIFY(!ec);
        const QString declineTarget = declineParent + QStringLiteral("/out");

        OperationWaiter waiter(runner);
        waiter.onExpansionPrompt = [&](quint64 /*outBytes*/, quint64 /*arcBytes*/) {
            runner.respondToExpansionPrompt(false);
        };

        QVERIFY(runner.startExtract(archivePath, declineTarget));
        QVERIFY(waiter.wait());

        QCOMPARE(waiter.expansionPrompts.size(), std::size_t{1});
        QCOMPARE(waiter.expansionPrompts.front().outputBytes,
                 static_cast<quint64>(expectedOutputBytes));
        QCOMPARE(waiter.expansionPrompts.front().archiveBytes,
                 static_cast<quint64>(expectedArchiveBytes));
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Extract);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(!waiter.extractSummary.has_value());
        QVERIFY(!runner.isRunning());
        QVERIFY(!fs::exists(toFsPath(declineTarget)));
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(declineParent)));
    }

    // (b) Allow: responds true -> extractFinished, byte-for-byte match.
    {
        const QString allowParent = temp.filePath(QStringLiteral("allow_parent"));
        std::error_code ec;
        fs::create_directories(toFsPath(allowParent), ec);
        QVERIFY(!ec);
        const QString allowTarget = allowParent + QStringLiteral("/out");

        OperationWaiter waiter(runner);
        waiter.onExpansionPrompt = [&](quint64 /*outBytes*/, quint64 /*arcBytes*/) {
            runner.respondToExpansionPrompt(true);
        };

        QVERIFY(runner.startExtract(archivePath, allowTarget));
        QVERIFY(waiter.wait());

        QCOMPARE(waiter.expansionPrompts.size(), std::size_t{1});
        QCOMPARE(waiter.expansionPrompts.front().outputBytes,
                 static_cast<quint64>(expectedOutputBytes));
        QCOMPARE(waiter.expansionPrompts.front().archiveBytes,
                 static_cast<quint64>(expectedArchiveBytes));
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(waiter.extractSummary.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "Allow extract failed");
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(!waiter.cancelledKind.has_value());
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(allowParent)));

        const auto dstSnap = snapshotTree(toFsPath(allowTarget));
        QVERIFY(dstSnap.has_value());
        QCOMPARE(dstSnap->files, srcSnap->files);
        QCOMPARE(dstSnap->directories, srcSnap->directories);
    }

    // (c) Cancel while prompt is pending: wakes worker cleanly, emits operationCancelled, no
    //     leftovers.
    {
        const QString cancelParent = temp.filePath(QStringLiteral("cancel_prompt_parent"));
        std::error_code ec;
        fs::create_directories(toFsPath(cancelParent), ec);
        QVERIFY(!ec);
        const QString cancelTarget = cancelParent + QStringLiteral("/out");

        OperationWaiter waiter(runner);
        waiter.onExpansionPrompt = [&](quint64 /*outBytes*/, quint64 /*arcBytes*/) {
            runner.cancel();
        };

        QVERIFY(runner.startExtract(archivePath, cancelTarget));
        QVERIFY(waiter.wait(30000));

        QCOMPARE(waiter.expansionPrompts.size(), std::size_t{1});
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY(waiter.cancelledKind.has_value());
        QCOMPARE(*waiter.cancelledKind, OperationKind::Extract);
        QVERIFY(!waiter.failure.has_value());
        QVERIFY(!waiter.extractSummary.has_value());
        QVERIFY(!runner.isRunning());
        QVERIFY(!fs::exists(toFsPath(cancelTarget)));
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(cancelParent)));
    }

    // (d) Reset predicate with empty std::function -> restores default expansion_is_suspicious
    //     (small normal archive extracts without prompting).
    runner.setExpansionPredicate({});
    {
        const QString defaultParent = temp.filePath(QStringLiteral("default_pred_parent"));
        std::error_code ec;
        fs::create_directories(toFsPath(defaultParent), ec);
        QVERIFY(!ec);
        const QString defaultTarget = defaultParent + QStringLiteral("/out");

        OperationWaiter waiter(runner);
        QVERIFY(runner.startExtract(archivePath, defaultTarget));
        QVERIFY(waiter.wait());

        QVERIFY(waiter.expansionPrompts.empty());
        QCOMPARE(waiter.terminalCount, 1);
        QVERIFY2(waiter.extractSummary.has_value(),
                 waiter.failure ? qPrintable(waiter.failure->message) : "Default extract failed");
        QVERIFY(!hasSeedarcTempLeftovers(toFsPath(defaultParent)));

        const auto dstSnap = snapshotTree(toFsPath(defaultTarget));
        QVERIFY(dstSnap.has_value());
        QCOMPARE(dstSnap->files, srcSnap->files);
    }
}

void GuiControllerTests::pathUtilsAndFormatters() {
    // formatTimestampNs (epoch, positive, sub-second, and pre-1970 negative timestamps)
    QCOMPARE(formatTimestampNs(0LL), QStringLiteral("1970-01-01 00:00:00"));
    QCOMPARE(formatTimestampNs(1577934245000000000LL), QStringLiteral("2020-01-02 03:04:05"));
    QCOMPARE(formatTimestampNs(1577934245999999900LL), QStringLiteral("2020-01-02 03:04:05"));
    QCOMPARE(formatTimestampNs(-100LL), QStringLiteral("1969-12-31 23:59:59"));
    QCOMPARE(formatTimestampNs(-1'000'000'000LL), QStringLiteral("1969-12-31 23:59:59"));
    QCOMPARE(formatTimestampNs(-1'000'000'100LL), QStringLiteral("1969-12-31 23:59:58"));
    QCOMPARE(formatTimestampNs(-631'152'000'000'000'000LL), QStringLiteral("1950-01-01 00:00:00"));
    QCOMPARE(formatTimestampNs(-631'152'000'000'000'100LL), QStringLiteral("1949-12-31 23:59:59"));

    // formatBytes & formatBytesDetailed
    QCOMPARE(formatBytes(0), QStringLiteral("0 B"));
    QCOMPARE(formatBytes(512), QStringLiteral("512 B"));
    QCOMPARE(formatBytes(1023), QStringLiteral("1023 B"));
    QCOMPARE(formatBytes(1024), QStringLiteral("1.00 KiB"));
    QCOMPARE(formatBytes(1536), QStringLiteral("1.50 KiB"));
    QCOMPARE(formatBytes(1024ULL * 1024ULL), QStringLiteral("1.00 MiB"));
    QCOMPARE(formatBytes(1024ULL * 1024ULL * 1024ULL), QStringLiteral("1.00 GiB"));
    QCOMPARE(formatBytes(1024ULL * 1024ULL * 1024ULL * 1024ULL), QStringLiteral("1.00 TiB"));
    QCOMPARE(formatBytesDetailed(512), QStringLiteral("512 B"));
    QCOMPARE(formatBytesDetailed(1024), QStringLiteral("1.00 KiB (1024 B)"));

    // formatSeedHex
    QCOMPARE(formatSeedHex(0x0u), QStringLiteral("0x00000000"));
    QCOMPARE(formatSeedHex(0x00000b54u), QStringLiteral("0x00000b54"));
    QCOMPARE(formatSeedHex(0xdeadbeefu), QStringLiteral("0xdeadbeef"));
    QCOMPARE(formatSeedHex(0xffffffffu), QStringLiteral("0xffffffff"));

    // errorTitle: every single ErrorCode must produce a distinct, non-empty human-readable title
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

    // progressPhaseText
    QCOMPARE(progressPhaseText(ProgressPhase::preparing, OperationKind::Pack),
             QStringLiteral("准备中…"));
    QCOMPARE(progressPhaseText(ProgressPhase::encoding, OperationKind::Pack),
             QStringLiteral("压缩中…"));
    QCOMPARE(progressPhaseText(ProgressPhase::decoding, OperationKind::Extract),
             QStringLiteral("解压中…"));
    QCOMPARE(progressPhaseText(ProgressPhase::decoding, OperationKind::Verify),
             QStringLiteral("校验中…"));
    QCOMPARE(progressPhaseText(ProgressPhase::checking, OperationKind::Pack),
             QStringLiteral("检查中…"));
    QCOMPARE(progressPhaseText(ProgressPhase::checking, OperationKind::Extract),
             QStringLiteral("检查中…"));

    // tierDisplayName for all real core tiers + fallback
    for (const auto &tier : seedarc::experimental::tiers()) {
        const QString display = tierDisplayName(tier.name);
        QVERIFY(!display.isEmpty());
        QVERIFY(display.contains(fromArchivePath(tier.name)));
    }
    QCOMPARE(tierDisplayName("custom-recipe"), QStringLiteral("custom-recipe"));

    // toFsPath / fromFsPath / fromArchivePath round-trip with Chinese and non-ASCII characters
    const QString chinesePath = QStringLiteral("C:/测试目录/子文件夹/你好世界_Grüße_種.sarc");
    QCOMPARE(fromFsPath(toFsPath(chinesePath)), chinesePath);
    QCOMPARE(fromArchivePath("测试目录/子目录/你好世界.txt"),
             QStringLiteral("测试目录/子目录/你好世界.txt"));
    QCOMPARE(fromArchivePath(""), QString());

    // defaultParallelJobs
    const std::size_t jobs = defaultParallelJobs();
    QVERIFY(jobs >= 1 && jobs <= 8);
}

QTEST_GUILESS_MAIN(GuiControllerTests)

#include "gui_controller_tests.moc"
