// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "operation_runner.hpp"
#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"

#include <QEventLoop>
#include <QList>
#include <QObject>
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
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace seedarc::gui::test_support {

namespace fs = std::filesystem;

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
    seedarc::experimental::ProgressPhase phase = seedarc::experimental::ProgressPhase::preparing;
    quint64 done = 0;
    quint64 total = 0;
};

struct ExpansionPromptEvent {
    quint64 promptId = 0;
    quint64 outputBytes = 0;
    quint64 archiveBytes = 0;
};

struct FailureEvent {
    OperationKind kind = OperationKind::None;
    seedarc::ErrorCode code = seedarc::ErrorCode::io_error;
    QString title;
    QString message;
};

class OperationWaiter {
  public:
    explicit OperationWaiter(OperationRunner &runner, bool connectExpansionPrompt = true) {
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::runningChanged,
                             [this](bool running) { runningHistory.push_back(running); }));
        conns_.push_back(QObject::connect(
            &runner, &OperationRunner::progressChanged,
            [this](seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total) {
                progressEvents.push_back(ProgressEvent{phase, done, total});
                if (onProgress) {
                    onProgress(phase, done, total);
                }
            }));
        if (connectExpansionPrompt) {
            conns_.push_back(QObject::connect(
                &runner, &OperationRunner::expansionConfirmationRequired,
                [this](quint64 promptId, quint64 outputBytes, quint64 archiveBytes) {
                    expansionPrompts.push_back(
                        ExpansionPromptEvent{promptId, outputBytes, archiveBytes});
                    if (onExpansionPrompt) {
                        onExpansionPrompt(promptId, outputBytes, archiveBytes);
                    }
                }));
        }
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::packFinished,
                             [this](const seedarc::experimental::PackSummary &summary) {
                                 packSummary = summary;
                                 markDone();
                             }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::extractFinished,
                             [this](const seedarc::experimental::ExtractSummary &summary) {
                                 extractSummary = summary;
                                 markDone();
                             }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::verifyFinished,
                             [this](const seedarc::experimental::VerifySummary &summary) {
                                 verifySummary = summary;
                                 markDone();
                             }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::inspectFinished,
                             [this](const seedarc::experimental::ArchiveDescription &desc,
                                    const seedarc::experimental::ArchiveListing &list) {
                                 description = desc;
                                 listing = list;
                                 markDone();
                             }));
        conns_.push_back(QObject::connect(
            &runner, &OperationRunner::foreignInspectFinished,
            [this](const seedarc::experimental::ForeignListing &list, quint64 bytes) {
                foreignListing = list;
                foreignArchiveBytes = bytes;
                markDone();
            }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::foreignExtractFinished,
                             [this](const seedarc::experimental::ForeignExtractSummary &summary) {
                                 foreignExtractSummary = summary;
                                 markDone();
                             }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::foreignPackFinished,
                             [this](const seedarc::experimental::ForeignCreateSummary &summary) {
                                 foreignPackSummary = summary;
                                 markDone();
                             }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::describeFinished,
                             [this](const QString &archivePath,
                                    const seedarc::experimental::ArchiveDescription &desc) {
                                 describedArchivePath = archivePath;
                                 description = desc;
                                 markDone();
                             }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::appendFinished,
                             [this](const seedarc::experimental::AppendSummary &summary) {
                                 appendSummary = summary;
                                 markDone();
                             }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::consolidateFinished,
                             [this](const seedarc::experimental::ConsolidateSummary &summary) {
                                 consolidateSummary = summary;
                                 markDone();
                             }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::spliceCheckFinished,
                             [this](const QStringList &archivePaths, const QString &outputArchive,
                                    const seedarc::experimental::GenerationsCheck &check) {
                                 checkedSpliceArchives = archivePaths;
                                 checkedSpliceOutput = outputArchive;
                                 spliceCheck = check;
                                 markDone();
                             }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::spliceFinished,
                             [this](const seedarc::experimental::SpliceSummary &summary) {
                                 spliceSummary = summary;
                                 markDone();
                             }));
        conns_.push_back(QObject::connect(
            &runner, &OperationRunner::splitCheckFinished,
            [this](const QString &archivePath, const QList<std::uint32_t> &generations,
                   const QString &outputArchive,
                   const seedarc::experimental::GenerationsCheck &check) {
                checkedSplitArchive = archivePath;
                checkedSplitGenerations = generations;
                checkedSplitOutput = outputArchive;
                splitCheck = check;
                markDone();
            }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::splitFinished,
                             [this](const seedarc::experimental::SplitSummary &summary) {
                                 splitSummary = summary;
                                 markDone();
                             }));
        conns_.push_back(QObject::connect(
            &runner, &OperationRunner::removeCheckFinished,
            [this](const QString &archivePath, const QStringList &archivePaths,
                   const QString &outputArchive, const seedarc::experimental::RemovePlan &plan) {
                checkedRemoveArchive = archivePath;
                checkedRemovePaths = archivePaths;
                checkedRemoveOutput = outputArchive;
                removePlan = plan;
                markDone();
            }));
        conns_.push_back(
            QObject::connect(&runner, &OperationRunner::removeFinished,
                             [this](const seedarc::experimental::RemoveSummary &summary) {
                                 removeSummary = summary;
                                 markDone();
                             }));
        conns_.push_back(QObject::connect(&runner, &OperationRunner::operationCancelled,
                                          [this](OperationKind kind) {
                                              cancelledKind = kind;
                                              markDone();
                                          }));
        conns_.push_back(QObject::connect(&runner, &OperationRunner::operationFailed,
                                          [this](OperationKind kind, seedarc::ErrorCode code,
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

    std::function<void(seedarc::experimental::ProgressPhase, quint64, quint64)> onProgress;
    std::function<void(quint64, quint64, quint64)> onExpansionPrompt;

    bool done = false;
    int terminalCount = 0;
    std::vector<bool> runningHistory;
    std::vector<ProgressEvent> progressEvents;
    std::vector<ExpansionPromptEvent> expansionPrompts;
    std::optional<seedarc::experimental::PackSummary> packSummary;
    std::optional<seedarc::experimental::ExtractSummary> extractSummary;
    std::optional<seedarc::experimental::VerifySummary> verifySummary;
    std::optional<seedarc::experimental::ArchiveDescription> description;
    std::optional<seedarc::experimental::ArchiveListing> listing;
    std::optional<seedarc::experimental::ForeignListing> foreignListing;
    std::optional<quint64> foreignArchiveBytes;
    std::optional<seedarc::experimental::ForeignExtractSummary> foreignExtractSummary;
    std::optional<seedarc::experimental::ForeignCreateSummary> foreignPackSummary;
    std::optional<QString> describedArchivePath;
    std::optional<seedarc::experimental::AppendSummary> appendSummary;
    std::optional<seedarc::experimental::ConsolidateSummary> consolidateSummary;
    std::optional<QStringList> checkedSpliceArchives;
    std::optional<QString> checkedSpliceOutput;
    std::optional<seedarc::experimental::GenerationsCheck> spliceCheck;
    std::optional<seedarc::experimental::SpliceSummary> spliceSummary;
    std::optional<QString> checkedSplitArchive;
    std::optional<QList<std::uint32_t>> checkedSplitGenerations;
    std::optional<QString> checkedSplitOutput;
    std::optional<seedarc::experimental::GenerationsCheck> splitCheck;
    std::optional<seedarc::experimental::SplitSummary> splitSummary;
    std::optional<QString> checkedRemoveArchive;
    std::optional<QStringList> checkedRemovePaths;
    std::optional<QString> checkedRemoveOutput;
    std::optional<seedarc::experimental::RemovePlan> removePlan;
    std::optional<seedarc::experimental::RemoveSummary> removeSummary;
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

[[nodiscard]] inline PackRequest makePackReq(const QString &inputPath, const QString &outputArchive,
                                             const QString &tierName = QStringLiteral("fastest")) {
    PackRequest req;
    if (!inputPath.isEmpty()) {
        req.inputPaths = QStringList{inputPath};
    }
    req.outputArchive = outputArchive;
    req.compression.tierName = tierName;
    return req;
}

[[nodiscard]] inline ExtractRequest makeExtractReq(const QString &archivePath,
                                                   const QString &targetDir,
                                                   const QStringList &selected = {}) {
    ExtractRequest req;
    req.archivePath = archivePath;
    req.targetDir = targetDir;
    req.selectedArchivePaths = selected;
    return req;
}

[[nodiscard]] inline VerifyRequest makeVerifyReq(const QString &archivePath) {
    VerifyRequest req;
    req.archivePath = archivePath;
    return req;
}

[[nodiscard]] inline AppendRequest
makeAppendReq(const QString &archivePath, const QStringList &inputPaths,
              const QString &outputArchive, bool inheritLastRecipe = true,
              const QString &tierName = QStringLiteral("fastest")) {
    AppendRequest req;
    req.archivePath = archivePath;
    req.inputPaths = inputPaths;
    req.outputArchive = outputArchive;
    req.inheritLastRecipe = inheritLastRecipe;
    req.compression.tierName = tierName;
    return req;
}

[[nodiscard]] inline ConsolidateRequest
makeConsolidateReq(const QString &archivePath, const QString &outputArchive,
                   bool inheritLastRecipe = true,
                   const QString &tierName = QStringLiteral("fastest")) {
    ConsolidateRequest req;
    req.archivePath = archivePath;
    req.outputArchive = outputArchive;
    req.inheritLastRecipe = inheritLastRecipe;
    req.compression.tierName = tierName;
    return req;
}

[[nodiscard]] inline SpliceCheckRequest makeSpliceCheckReq(const QStringList &archivePaths,
                                                           const QString &outputArchive) {
    SpliceCheckRequest req;
    req.archivePaths = archivePaths;
    req.outputArchive = outputArchive;
    return req;
}

[[nodiscard]] inline SpliceRequest makeSpliceReq(const QStringList &archivePaths,
                                                 const QString &outputArchive) {
    SpliceRequest req;
    req.archivePaths = archivePaths;
    req.outputArchive = outputArchive;
    return req;
}

[[nodiscard]] inline SplitCheckRequest makeSplitCheckReq(const QString &archivePath,
                                                         const QList<std::uint32_t> &generations,
                                                         const QString &outputArchive) {
    SplitCheckRequest req;
    req.archivePath = archivePath;
    req.generations = generations;
    req.outputArchive = outputArchive;
    return req;
}

[[nodiscard]] inline SplitRequest makeSplitReq(const QString &archivePath,
                                               const QList<std::uint32_t> &generations,
                                               const QString &outputArchive) {
    SplitRequest req;
    req.archivePath = archivePath;
    req.generations = generations;
    req.outputArchive = outputArchive;
    return req;
}

[[nodiscard]] inline bool isDirEmpty(const fs::path &dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec) || ec) {
        return false;
    }
    const auto it = fs::directory_iterator(dir, ec);
    if (ec) {
        return false;
    }
    return it == fs::directory_iterator{};
}

[[nodiscard]] inline std::int64_t floorTo100Ns(std::int64_t ns) noexcept {
    constexpr std::int64_t kStep = 100;
    std::int64_t rem = ns % kStep;
    if (rem < 0) {
        rem += kStep;
    }
    return ns - rem;
}

inline void setMtimeNs(const fs::path &path, std::int64_t nsSinceEpoch) {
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

[[nodiscard]] inline std::int64_t readMtimeNs(const fs::path &path) {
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

[[nodiscard]] inline bool writeBytes(const fs::path &path, const std::vector<std::uint8_t> &bytes) {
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

[[nodiscard]] inline bool writeUtf8Text(const fs::path &path, std::string_view text) {
    std::vector<std::uint8_t> bytes(text.size());
    std::transform(text.begin(), text.end(), bytes.begin(),
                   [](char ch) { return static_cast<std::uint8_t>(ch); });
    return writeBytes(path, bytes);
}

[[nodiscard]] inline std::optional<std::vector<std::uint8_t>> readBytes(const fs::path &path) {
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

[[nodiscard]] inline std::vector<std::uint8_t> makeDeterministicBytes(std::size_t size,
                                                                      std::uint64_t seed) {
    std::vector<std::uint8_t> out(size);
    std::uint64_t state = seed;
    for (std::size_t i = 0; i < size; ++i) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        if ((i & 0xFFu) < 48u) {
            out[i] = static_cast<std::uint8_t>((i ^ seed) & 0x3Fu);
        } else {
            out[i] = static_cast<std::uint8_t>(state >> 56);
        }
    }
    return out;
}

[[nodiscard]] inline bool hasSeedarcTempLeftovers(const fs::path &dir) {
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

[[nodiscard]] inline std::optional<TreeSnapshot> snapshotTree(const fs::path &root) {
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

[[nodiscard]] inline std::optional<seedarc::ErrorCode> parseErrorCode(std::string_view name) {
    using seedarc::ErrorCode;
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

inline void
verifyMonotonicProgress(const std::vector<ProgressEvent> &events,
                        const std::vector<seedarc::experimental::ProgressPhase> &expectedOrder) {
    QVERIFY(!events.empty());

    std::vector<seedarc::experimental::ProgressPhase> observedPhases;
    std::size_t idx = 0;
    while (idx < events.size()) {
        const auto phase = events[idx].phase;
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

} // namespace seedarc::gui::test_support
