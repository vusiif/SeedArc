// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "archive_change.hpp"
#include "path_utils.hpp"
#include "seedarc/error.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"

#include <QList>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace seedarc::gui {

// seedarc::experimental::Progress, for the details of a progress bar.
struct WorkingFile {
    QString path;
    quint64 done = 0;
    quint64 size = 0; // 0: empty or not known
};
struct OperationProgress {
    seedarc::experimental::ProgressPhase phase = seedarc::experimental::ProgressPhase::preparing;
    quint64 done = 0;
    quint64 total = 0;
    quint64 filesDone = 0;
    quint64 filesTotal = 0;
    QList<WorkingFile> files;
};

struct PackRequest {
    QStringList inputPaths;
    QString outputArchive;
    // Another free path in the same folder, for when outputArchive is taken by the time the
    // archive is finished; empty: none. Unset: that is a failure. Runs on the worker's thread.
    std::function<QString()> nextOutput;
    CompressionConfig compression;
    RuntimeConfig runtime;
    // ADR-0023 phase 4: write an archive of another program (zip, 7z, tar.*, gz ...) instead of a
    // SeedArc archive. Only the tier (it picks the level), the pack threads and the file limit
    // apply; a custom recipe or Seed is refused.
    std::optional<seedarc::experimental::ForeignLayers> foreignFormat;
    // zip and 7z: encrypt with AES-256 under this password (typed by the user for this pack only,
    // never stored); 7z with encryptNames also encrypts its listing.
    std::optional<QString> password;
    bool encryptNames = false;
};

struct ExtractRequest {
    QString archivePath;
    QString targetDir;
    std::function<QString()> nextOutput; // as PackRequest::nextOutput, for targetDir
    QStringList selectedArchivePaths;
    RuntimeConfig runtime;
    // ADR-0023 / ADR-0024: an archive of another program (zip, 7z, tar, RAR...). No jobs or
    // memory budget apply to it; the password is the user's, held only in
    // memory for the open archive.
    bool foreign = false;
    std::optional<QString> password;
    // How to read zip names the archive does not mark as Unicode (FMT-001).
    seedarc::experimental::ForeignNameEncoding nameEncoding =
        seedarc::experimental::ForeignNameEncoding::automatic;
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

struct SpliceCheckRequest {
    QStringList archivePaths;
    QString outputArchive;
};

struct SpliceRequest {
    QStringList archivePaths;
    QString outputArchive;
    RuntimeConfig runtime;
};

struct SplitCheckRequest {
    QString archivePath;
    QList<std::uint32_t> generations;
    QString outputArchive;
};

struct SplitRequest {
    QString archivePath;
    QList<std::uint32_t> generations;
    QString outputArchive;
    RuntimeConfig runtime;
};

struct RemoveCheckRequest {
    QString archivePath;
    QStringList archivePaths;
    QString outputArchive;
};

struct RemoveRequest {
    QString archivePath;
    QStringList archivePaths;
    QString outputArchive;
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
    void setChangeSystem(ChangeSystem system) { changeSystem_ = std::move(system); } // for tests
    [[nodiscard]] const ChangeSystem &changeSystem() const { return changeSystem_; }

  public slots:
    bool startPack(const PackRequest &request);
    bool startExtract(const ExtractRequest &request);
    bool startVerify(const VerifyRequest &request);
    // A foreign archive (detected from its first bytes) is listed instead and reported through
    // foreignInspectFinished; `password` is used only for such an archive with an encrypted
    // listing, and `nameEncoding` for zip names the archive does not mark as Unicode.
    bool startInspect(const QString &archivePath, const std::optional<QString> &password = {},
                      seedarc::experimental::ForeignNameEncoding nameEncoding =
                          seedarc::experimental::ForeignNameEncoding::automatic);
    bool startDescribe(const QString &archivePath);
    // Whether the file is an archive of another program (detect_foreign_archive, which may search
    // the first 1 GiB); reported through detectFinished. Anything else counts as SeedArc's: the
    // core refuses it when it is not.
    bool startDetect(const QString &archivePath);
    bool startAppend(const AppendRequest &request);
    // Changes an archive in place (as Append, Remove or Consolidate), or goes back (as Append); see
    // archive_change.hpp.
    bool startChange(const ChangeRequest &request);
    bool startUndoChange(const ChangeUndo &undo);
    bool startConsolidate(const ConsolidateRequest &request);
    bool startCheckSplice(const SpliceCheckRequest &request);
    bool startSplice(const SpliceRequest &request);
    bool startCheckSplit(const SplitCheckRequest &request);
    bool startSplit(const SplitRequest &request);
    bool startCheckRemove(const RemoveCheckRequest &request);
    bool startRemove(const RemoveRequest &request);

    void respondToExpansionPrompt(quint64 promptId, bool allow);
    void cancel();

  signals:
    void runningChanged(bool running);
    void progressChanged(seedarc::experimental::ProgressPhase phase, quint64 done, quint64 total);
    // The same report in full, right after progressChanged.
    void progressDetailed(const seedarc::gui::OperationProgress &progress);
    void expansionConfirmationRequired(quint64 promptId, quint64 outputBytes, quint64 archiveBytes);

    // The output's name was taken meanwhile and nextOutput gave this path. Before the signal that
    // ends the operation; the last one is where the output is.
    void outputRenamed(const QString &path);
    void packFinished(const seedarc::experimental::PackSummary &summary);
    void extractFinished(const seedarc::experimental::ExtractSummary &summary);
    void verifyFinished(const seedarc::experimental::VerifySummary &summary);
    void inspectFinished(const seedarc::experimental::ArchiveDescription &description,
                         const seedarc::experimental::ArchiveListing &listing);
    void foreignInspectFinished(const seedarc::experimental::ForeignListing &listing,
                                quint64 archiveBytes);
    void foreignExtractFinished(const seedarc::experimental::ForeignExtractSummary &summary);
    void foreignPackFinished(const seedarc::experimental::ForeignCreateSummary &summary);
    void describeFinished(const QString &archivePath,
                          const seedarc::experimental::ArchiveDescription &description);
    void detectFinished(const QString &archivePath, bool foreign);
    void appendFinished(const seedarc::experimental::AppendSummary &summary);
    void changeFinished(const seedarc::gui::ChangeOutcome &outcome);
    void changeUndone(const seedarc::gui::ChangeOutcome &outcome);
    void consolidateFinished(const seedarc::experimental::ConsolidateSummary &summary);
    void spliceCheckFinished(const QStringList &archivePaths, const QString &outputArchive,
                             const seedarc::experimental::GenerationsCheck &check);
    void spliceFinished(const seedarc::experimental::SpliceSummary &summary);
    void splitCheckFinished(const QString &archivePath, const QList<std::uint32_t> &generations,
                            const QString &outputArchive,
                            const seedarc::experimental::GenerationsCheck &check);
    void splitFinished(const seedarc::experimental::SplitSummary &summary);
    void removeCheckFinished(const QString &archivePath, const QStringList &archivePaths,
                             const QString &outputArchive,
                             const seedarc::experimental::RemovePlan &plan);
    void removeFinished(const seedarc::experimental::RemoveSummary &summary);

    void operationCancelled(seedarc::gui::OperationKind kind);
    void operationFailed(seedarc::gui::OperationKind kind, seedarc::ErrorCode code,
                         const QString &title, const QString &message);

  private:
    static void registerMetaTypes();
    bool startForeignExtract(const ExtractRequest &request);
    bool startForeignPack(const PackRequest &request);

    template <typename WorkerFn> bool launchOperation(OperationKind kind, WorkerFn &&workerFn);
    void joinWorker() noexcept;

    [[nodiscard]] seedarc::experimental::ProgressCallback makeProgressCallback(std::uint64_t opId);
    [[nodiscard]] seedarc::experimental::NextName makeNextName(std::uint64_t opId,
                                                               std::function<QString()> next);

    template <typename EmitFn>
    void finishOnUiThread(std::uint64_t opId, bool cancelWinsOnFinish, EmitFn &&emitOutcome);

    void emitErrorOrCancel(OperationKind kind, const seedarc::Error &error);

    bool running_ = false;
    OperationKind currentOp_ = OperationKind::None;
    std::uint64_t opId_ = 0;

    std::stop_source stopSource_;
    std::thread worker_;
    ExpansionPredicate expansionPredicate_;
    ChangeSystem changeSystem_ = windowsChangeSystem();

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
Q_DECLARE_METATYPE(seedarc::experimental::ForeignListing)
Q_DECLARE_METATYPE(seedarc::experimental::ForeignExtractSummary)
Q_DECLARE_METATYPE(seedarc::experimental::ForeignCreateSummary)
Q_DECLARE_METATYPE(seedarc::experimental::AppendSummary)
Q_DECLARE_METATYPE(seedarc::experimental::ConsolidateSummary)
Q_DECLARE_METATYPE(seedarc::experimental::GenerationsCheck)
Q_DECLARE_METATYPE(seedarc::experimental::GenerationsSummary)
Q_DECLARE_METATYPE(seedarc::experimental::RemovePlan)
Q_DECLARE_METATYPE(seedarc::experimental::RemoveSummary)
Q_DECLARE_METATYPE(QList<std::uint32_t>)
Q_DECLARE_METATYPE(seedarc::gui::PackRequest)
Q_DECLARE_METATYPE(seedarc::gui::ExtractRequest)
Q_DECLARE_METATYPE(seedarc::gui::VerifyRequest)
Q_DECLARE_METATYPE(seedarc::gui::AppendRequest)
Q_DECLARE_METATYPE(seedarc::gui::ConsolidateRequest)
Q_DECLARE_METATYPE(seedarc::gui::SpliceCheckRequest)
Q_DECLARE_METATYPE(seedarc::gui::SpliceRequest)
Q_DECLARE_METATYPE(seedarc::gui::SplitCheckRequest)
Q_DECLARE_METATYPE(seedarc::gui::SplitRequest)
Q_DECLARE_METATYPE(seedarc::gui::RemoveCheckRequest)
Q_DECLARE_METATYPE(seedarc::gui::RemoveRequest)
