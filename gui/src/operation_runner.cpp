// SPDX-License-Identifier: GPL-3.0-or-later
#include "operation_runner.hpp"

#include <QMetaObject>

#include <exception>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace seedarc::gui {

namespace {

OperationRunner::ExpansionPredicate defaultExpansionPredicate() {
    return [](std::uint64_t outputBytes, std::uint64_t archiveBytes) {
        return seedarc::experimental::expansion_is_suspicious(outputBytes, archiveBytes);
    };
}

seedarc::Error errorFromException(const std::exception &ex) {
    if (dynamic_cast<const std::bad_alloc *>(&ex) != nullptr) {
        return seedarc::Error{seedarc::ErrorCode::resource_limit,
                              std::string{"out of memory: "} + ex.what()};
    }
    return seedarc::Error{seedarc::ErrorCode::io_error, ex.what()};
}

} // namespace

OperationRunner::OperationRunner(QObject *parent)
    : QObject(parent), expansionPredicate_(defaultExpansionPredicate()) {
    registerMetaTypes();
}

OperationRunner::~OperationRunner() {
    cancel();
    joinWorker();
}

void OperationRunner::registerMetaTypes() {
    static const bool kRegistered = []() {
        qRegisterMetaType<seedarc::ErrorCode>("seedarc::ErrorCode");
        qRegisterMetaType<seedarc::experimental::ProgressPhase>(
            "seedarc::experimental::ProgressPhase");
        qRegisterMetaType<seedarc::gui::OperationKind>("seedarc::gui::OperationKind");
        qRegisterMetaType<seedarc::experimental::PackSummary>("seedarc::experimental::PackSummary");
        qRegisterMetaType<seedarc::experimental::ExtractSummary>(
            "seedarc::experimental::ExtractSummary");
        qRegisterMetaType<seedarc::experimental::VerifySummary>(
            "seedarc::experimental::VerifySummary");
        qRegisterMetaType<seedarc::experimental::ArchiveDescription>(
            "seedarc::experimental::ArchiveDescription");
        qRegisterMetaType<seedarc::experimental::ArchiveListing>(
            "seedarc::experimental::ArchiveListing");
        return true;
    }();
    (void)kRegistered;
}

bool OperationRunner::isRunning() const noexcept { return running_; }

OperationKind OperationRunner::currentOperation() const noexcept { return currentOp_; }

void OperationRunner::setExpansionPredicate(ExpansionPredicate predicate) {
    expansionPredicate_ = predicate ? std::move(predicate) : defaultExpansionPredicate();
}

void OperationRunner::joinWorker() noexcept {
    if (worker_.joinable()) {
        worker_.join();
    }
}

template <typename WorkerFn>
bool OperationRunner::launchOperation(OperationKind kind, WorkerFn &&workerFn) {
    if (running_) {
        return false;
    }
    joinWorker();

    {
        std::lock_guard<std::mutex> lock(promptMutex_);
        promptPending_ = false;
        promptResolved_ = false;
        promptAllowed_ = false;
    }

    const std::uint64_t opId = ++opId_;
    stopSource_ = std::stop_source{};
    std::stop_source opStopSource = stopSource_;
    running_ = true;
    currentOp_ = kind;

    try {
        worker_ = std::thread(std::forward<WorkerFn>(workerFn), opId, std::move(opStopSource));
    } catch (...) {
        running_ = false;
        currentOp_ = OperationKind::None;
        throw;
    }

    emit runningChanged(true);
    return true;
}

seedarc::experimental::ProgressCallback OperationRunner::makeProgressCallback(std::uint64_t opId) {
    return [this, opId](const seedarc::experimental::Progress &progress) {
        QMetaObject::invokeMethod(
            this,
            [this, opId, phase = progress.phase, done = static_cast<quint64>(progress.done),
             total = static_cast<quint64>(progress.total)]() {
                if (opId != opId_ || !running_ || stopSource_.stop_requested()) {
                    return;
                }
                emit progressChanged(phase, done, total);
            },
            Qt::QueuedConnection);
    };
}

template <typename EmitFn>
void OperationRunner::finishOnUiThread(std::uint64_t opId, EmitFn &&emitOutcome) {
    QMetaObject::invokeMethod(
        this,
        [this, opId, emitFn = std::forward<EmitFn>(emitOutcome)]() mutable {
            if (opId != opId_) {
                return;
            }
            joinWorker();
            const OperationKind finishedKind = currentOp_;
            running_ = false;
            currentOp_ = OperationKind::None;
            emit runningChanged(false);
            emitFn(finishedKind);
        },
        Qt::QueuedConnection);
}

void OperationRunner::emitErrorOrCancel(OperationKind kind, const seedarc::Error &error) {
    if (error.code == seedarc::ErrorCode::cancelled) {
        emit operationCancelled(kind);
    } else {
        emit operationFailed(
            kind, error.code, errorTitle(error.code),
            QString::fromUtf8(error.message.data(), static_cast<qsizetype>(error.message.size())));
    }
}

bool OperationRunner::startPack(const QString &inputDir, const QString &outputArchive,
                                const QString &tierName) {
    if (running_) {
        return false;
    }

    auto inputPath = toFsPath(inputDir);
    auto outputPath = toFsPath(outputArchive);
    auto tierUtf8 = tierName.toUtf8().toStdString();

    return launchOperation(
        OperationKind::Pack, [this, inputPath = std::move(inputPath),
                              outputPath = std::move(outputPath), tierUtf8 = std::move(tierUtf8)](
                                 std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::PackSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                const auto tier = seedarc::experimental::find_tier(tierUtf8);
                if (!tier) {
                    result = std::unexpected(tier.error());
                } else {
                    seedarc::experimental::PackOptions options;
                    options.recipe = std::string{tier->recipe};
                    options.memory_budget_percent = tier->memory_budget_percent;
                    options.on_progress = makeProgressCallback(opId);
                    result = seedarc::experimental::pack_tree(inputPath, outputPath, options,
                                                              opStopSource.get_token());
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit packFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startExtract(const QString &archivePath, const QString &targetDir,
                                   const QStringList &selectedArchivePaths) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(archivePath);
    auto targetFs = toFsPath(targetDir);
    std::vector<std::string> selectedPaths;
    selectedPaths.reserve(static_cast<std::size_t>(selectedArchivePaths.size()));
    for (const QString &entry : selectedArchivePaths) {
        selectedPaths.push_back(entry.toUtf8().toStdString());
    }
    ExpansionPredicate predicate = expansionPredicate_;

    return launchOperation(OperationKind::Extract, [this, archiveFs = std::move(archiveFs),
                                                    targetFs = std::move(targetFs),
                                                    selectedPaths = std::move(selectedPaths),
                                                    predicate = std::move(predicate)](
                                                       std::uint64_t opId,
                                                       std::stop_source opStopSource) mutable {
        std::expected<seedarc::experimental::ExtractSummary, seedarc::Error> result =
            std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
        try {
            const std::size_t jobs = defaultParallelJobs();
            seedarc::experimental::ExtractOptions options;
            options.decode_jobs = jobs;
            options.write_jobs = jobs;
            options.on_progress = makeProgressCallback(opId);
            options.on_plan = [this, opId, planStopSource = opStopSource,
                               checkExpansion = std::move(predicate)](
                                  std::uint64_t outputBytes, std::uint64_t archiveBytes) mutable {
                if (!checkExpansion || !checkExpansion(outputBytes, archiveBytes)) {
                    return;
                }
                const std::stop_token token = planStopSource.get_token();
                if (token.stop_requested()) {
                    return;
                }
                {
                    std::lock_guard<std::mutex> lock(promptMutex_);
                    promptPending_ = true;
                    promptResolved_ = false;
                    promptAllowed_ = false;
                }
                QMetaObject::invokeMethod(
                    this,
                    [this, opId, output = static_cast<quint64>(outputBytes),
                     archive = static_cast<quint64>(archiveBytes)]() {
                        if (opId != opId_ || !running_ || stopSource_.stop_requested()) {
                            return;
                        }
                        {
                            std::lock_guard<std::mutex> lock(promptMutex_);
                            if (!promptPending_ || promptResolved_) {
                                return;
                            }
                        }
                        emit expansionConfirmationRequired(output, archive);
                    },
                    Qt::QueuedConnection);

                std::unique_lock<std::mutex> lock(promptMutex_);
                promptCv_.wait(
                    lock, [this, &token]() { return promptResolved_ || token.stop_requested(); });
                const bool allowed = promptResolved_ && promptAllowed_ && !token.stop_requested();
                promptPending_ = false;
                lock.unlock();

                if (!allowed) {
                    planStopSource.request_stop();
                }
            };

            result = seedarc::experimental::extract_archive(archiveFs, targetFs, selectedPaths,
                                                            options, opStopSource.get_token());
        } catch (const std::exception &ex) {
            result = std::unexpected(errorFromException(ex));
        } catch (...) {
            result = std::unexpected(
                seedarc::Error{seedarc::ErrorCode::io_error, "unexpected non-standard exception"});
        }

        finishOnUiThread(opId, [this, result = std::move(result)](OperationKind kind) {
            if (result) {
                emit extractFinished(*result);
            } else {
                emitErrorOrCancel(kind, result.error());
            }
        });
    });
}

bool OperationRunner::startVerify(const QString &archivePath) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(archivePath);

    return launchOperation(OperationKind::Verify, [this, archiveFs = std::move(archiveFs)](
                                                      std::uint64_t opId,
                                                      std::stop_source opStopSource) mutable {
        std::expected<seedarc::experimental::VerifySummary, seedarc::Error> result =
            std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
        try {
            seedarc::experimental::VerifyOptions options;
            options.jobs = defaultParallelJobs();
            options.on_progress = makeProgressCallback(opId);
            result =
                seedarc::experimental::verify_archive(archiveFs, options, opStopSource.get_token());
        } catch (const std::exception &ex) {
            result = std::unexpected(errorFromException(ex));
        } catch (...) {
            result = std::unexpected(
                seedarc::Error{seedarc::ErrorCode::io_error, "unexpected non-standard exception"});
        }

        finishOnUiThread(opId, [this, result = std::move(result)](OperationKind kind) {
            if (result) {
                emit verifyFinished(*result);
            } else {
                emitErrorOrCancel(kind, result.error());
            }
        });
    });
}

bool OperationRunner::startInspect(const QString &archivePath) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(archivePath);

    return launchOperation(OperationKind::Inspect, [this, archiveFs = std::move(archiveFs)](
                                                       std::uint64_t opId,
                                                       std::stop_source opStopSource) mutable {
        struct InspectResult {
            seedarc::experimental::ArchiveDescription description;
            seedarc::experimental::ArchiveListing listing;
        };

        std::expected<InspectResult, seedarc::Error> result =
            std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
        try {
            const std::stop_token token = opStopSource.get_token();
            if (token.stop_requested()) {
                result =
                    std::unexpected(seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
            } else {
                auto description = seedarc::experimental::describe_archive(archiveFs);
                if (!description) {
                    result = std::unexpected(description.error());
                } else if (token.stop_requested()) {
                    result =
                        std::unexpected(seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                } else {
                    auto listing = seedarc::experimental::list_archive(archiveFs);
                    if (!listing) {
                        result = std::unexpected(listing.error());
                    } else if (token.stop_requested()) {
                        result = std::unexpected(
                            seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                    } else {
                        result = InspectResult{std::move(*description), std::move(*listing)};
                    }
                }
            }
        } catch (const std::exception &ex) {
            result = std::unexpected(errorFromException(ex));
        } catch (...) {
            result = std::unexpected(
                seedarc::Error{seedarc::ErrorCode::io_error, "unexpected non-standard exception"});
        }

        finishOnUiThread(opId, [this, result = std::move(result)](OperationKind kind) {
            if (result) {
                emit inspectFinished(result->description, result->listing);
            } else {
                emitErrorOrCancel(kind, result.error());
            }
        });
    });
}

void OperationRunner::respondToExpansionPrompt(bool allow) {
    {
        std::lock_guard<std::mutex> lock(promptMutex_);
        if (!promptPending_) {
            return;
        }
        promptAllowed_ = allow;
        promptResolved_ = true;
    }
    promptCv_.notify_all();
}

void OperationRunner::cancel() {
    if (!running_) {
        return;
    }
    stopSource_.request_stop();
    {
        std::lock_guard<std::mutex> lock(promptMutex_);
        if (promptPending_) {
            promptAllowed_ = false;
            promptResolved_ = true;
        }
    }
    promptCv_.notify_all();
}

} // namespace seedarc::gui
