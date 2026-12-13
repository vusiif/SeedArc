// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>

namespace seedarc::gui {

struct PackRequest {
    QStringList inputPaths;
    QString outputArchive;
    CompressionConfig compression;
    RuntimeConfig runtime;
};

struct ExtractRequest {
    QString archivePath;
    QString targetDir;
    QStringList selectedArchivePaths;
    RuntimeConfig runtime;
};

struct VerifyRequest {
    QString archivePath;
    RuntimeConfig runtime;
};

struct AppendRequest {
    QString archivePath;
    QStringList inputPaths;
    QString outputArchive;
    bool inheritLastRecipe = true;
    CompressionConfig compression;
    RuntimeConfig runtime;
};

struct ConsolidateRequest {
    QString archivePath;
    QString outputArchive;
    bool inheritLastRecipe = true;
    CompressionConfig compression;
    RuntimeConfig runtime;
};

class OperationRunner : public QObject {
    Q_OBJECT

  public:
    using ExpansionPredicate =
        std::function<bool(std::uint64_t outputBytes, std::uint64_t archiveBytes)>;

    explicit OperationRunner(QObject *parent = nullptr);
    ~OperationRunner() override;

    OperationRunner(const OperationRunner &) = delete;
    OperationRunner &operator=(const OperationRunner &) = delete;

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] OperationKind currentOperation() const noexcept;

    void setExpansionPredicate(ExpansionPredicate predicate);

  public slots:
    bool startPack(const PackRequest &request);
    bool startExtract(const ExtractRequest &request);
    bool startVerify(const VerifyRequest &request);
    bool startInspect(const QString &archivePath);
    bool startDescribe(const QString &archivePath);
    bool startAppend(const AppendRequest &request);
    bool startConsolidate(const ConsolidateRequest &request);

    void respondToExpansionPrompt(quint64 promptId, bool allow);
    void cancel();

  signals:
    void runningChanged(bool running);
    void progressChanged(seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total);
    void expansionConfirmationRequired(quint64 promptId, quint64 outputBytes, quint64 archiveBytes);

    void packFinished(const seedarc::experimental::PackSummary &summary);
    void extractFinished(const seedarc::experimental::ExtractSummary &summary);
    void verifyFinished(const seedarc::experimental::VerifySummary &summary);
    void inspectFinished(const seedarc::experimental::ArchiveDescription &description,
                         const seedarc::experimental::ArchiveListing &listing);
    void describeFinished(const QString &archivePath,
                          const seedarc::experimental::ArchiveDescription &description);
    void appendFinished(const seedarc::experimental::AppendSummary &summary);
    void consolidateFinished(const seedarc::experimental::ConsolidateSummary &summary);

    void operationCancelled(seedarc::gui::OperationKind kind);
    void operationFailed(seedarc::gui::OperationKind kind, seedarc::ErrorCode code,
                         const QString &title, const QString &message);

  private:
    static void registerMetaTypes();

    template <typename WorkerFn> bool launchOperation(OperationKind kind, WorkerFn &&workerFn);
    void joinWorker() noexcept;

    [[nodiscard]] seedarc::experimental::ProgressCallback makeProgressCallback(std::uint64_t opId);

    template <typename EmitFn> void finishOnUiThread(std::uint64_t opId, EmitFn &&emitOutcome);

    void emitErrorOrCancel(OperationKind kind, const seedarc::Error &error);

    bool running_ = false;
    OperationKind currentOp_ = OperationKind::None;
    std::uint64_t opId_ = 0;

    std::stop_source stopSource_;
    std::thread worker_;
    ExpansionPredicate expansionPredicate_;

    std::mutex promptMutex_;
    std::condition_variable promptCv_;
    std::uint64_t promptId_ = 0;
    bool promptPending_ = false;
    bool promptResolved_ = false;
    bool promptAllowed_ = false;
};

} // namespace seedarc::gui

Q_DECLARE_METATYPE(seedarc::experimental::PackSummary)
Q_DECLARE_METATYPE(seedarc::experimental::ExtractSummary)
Q_DECLARE_METATYPE(seedarc::experimental::VerifySummary)
Q_DECLARE_METATYPE(seedarc::experimental::ArchiveDescription)
Q_DECLARE_METATYPE(seedarc::experimental::ArchiveListing)
Q_DECLARE_METATYPE(seedarc::experimental::AppendSummary)
Q_DECLARE_METATYPE(seedarc::experimental::ConsolidateSummary)
Q_DECLARE_METATYPE(seedarc::gui::PackRequest)
Q_DECLARE_METATYPE(seedarc::gui::ExtractRequest)
Q_DECLARE_METATYPE(seedarc::gui::VerifyRequest)
Q_DECLARE_METATYPE(seedarc::gui::AppendRequest)
Q_DECLARE_METATYPE(seedarc::gui::ConsolidateRequest)
