// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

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
    bool startPack(const QString &inputDir, const QString &outputArchive, const QString &tierName);
    bool startExtract(const QString &archivePath, const QString &targetDir,
                      const QStringList &selectedArchivePaths = {});
    bool startVerify(const QString &archivePath);
    bool startInspect(const QString &archivePath);

    void respondToExpansionPrompt(bool allow);
    void cancel();

  signals:
    void runningChanged(bool running);
    void progressChanged(seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total);
    void expansionConfirmationRequired(quint64 outputBytes, quint64 archiveBytes);

    void packFinished(const seedarc::experimental::PackSummary &summary);
    void extractFinished(const seedarc::experimental::ExtractSummary &summary);
    void verifyFinished(const seedarc::experimental::VerifySummary &summary);
    void inspectFinished(const seedarc::experimental::ArchiveDescription &description,
                         const seedarc::experimental::ArchiveListing &listing);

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
