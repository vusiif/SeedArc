// SPDX-License-Identifier: GPL-3.0-or-later
#include "operation_runner.hpp"

#include "compression_axis.hpp"

#include <QDir>
#include <QFileInfo>
#include <QMetaMethod>
#include <QMetaObject>

#include <algorithm>
#include <exception>
#include <filesystem>
#include <new>
#include <optional>
#include <span>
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

std::expected<seedarc::experimental::PackOptions, seedarc::Error>
buildPackOptions(bool inheritLastRecipe, const CompressionConfig &compression,
                 const RuntimeConfig &runtime, bool useExactTimes,
                 seedarc::experimental::ProgressCallback onProgress) {
    seedarc::experimental::PackOptions options;
    options.jobs = runtime.packJobs;
    options.memory_budget = runtime.memoryBudgetBytes;
    options.max_files = runtime.maxFiles;
    options.time_resolution_ns = (useExactTimes && compression.exactTimes)
                                     ? seedarc::experimental::exact_time_resolution_ns
                                     : seedarc::experimental::default_time_resolution_ns;
    options.on_progress = std::move(onProgress);

    if (!inheritLastRecipe) {
        const CompressionResolution resolved = resolveCompressionConfig(compression);
        if (!resolved.valid) {
            return std::unexpected(seedarc::Error{seedarc::ErrorCode::invalid_argument,
                                                  resolved.errorMessage.toUtf8().toStdString()});
        }
        options.recipe = resolved.effectiveRecipe.toUtf8().toStdString();
        if (!options.memory_budget.has_value() && !resolved.isCustomRecipe &&
            compression.maxPackMemory.has_value()) {
            options.memory_budget = compression.maxPackMemory;
        }
        options.memory_budget_percent = resolved.memoryBudgetPercent;
    }

    return options;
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
        qRegisterMetaType<seedarc::experimental::ForeignListing>(
            "seedarc::experimental::ForeignListing");
        qRegisterMetaType<seedarc::experimental::ForeignExtractSummary>(
            "seedarc::experimental::ForeignExtractSummary");
        qRegisterMetaType<seedarc::experimental::ForeignCreateSummary>(
            "seedarc::experimental::ForeignCreateSummary");
        qRegisterMetaType<seedarc::experimental::AppendSummary>(
            "seedarc::experimental::AppendSummary");
        qRegisterMetaType<seedarc::experimental::ConsolidateSummary>(
            "seedarc::experimental::ConsolidateSummary");
        qRegisterMetaType<seedarc::experimental::GenerationsCheck>(
            "seedarc::experimental::GenerationsCheck");
        qRegisterMetaType<seedarc::experimental::GenerationsSummary>(
            "seedarc::experimental::GenerationsSummary");
        qRegisterMetaType<seedarc::experimental::SpliceSummary>(
            "seedarc::experimental::SpliceSummary");
        qRegisterMetaType<seedarc::experimental::SplitSummary>(
            "seedarc::experimental::SplitSummary");
        qRegisterMetaType<seedarc::experimental::RemovePlan>("seedarc::experimental::RemovePlan");
        qRegisterMetaType<seedarc::experimental::RemoveSummary>(
            "seedarc::experimental::RemoveSummary");
        qRegisterMetaType<QList<std::uint32_t>>("QList<std::uint32_t>");
        qRegisterMetaType<seedarc::gui::PackRequest>("seedarc::gui::PackRequest");
        qRegisterMetaType<seedarc::gui::ExtractRequest>("seedarc::gui::ExtractRequest");
        qRegisterMetaType<seedarc::gui::VerifyRequest>("seedarc::gui::VerifyRequest");
        qRegisterMetaType<seedarc::gui::AppendRequest>("seedarc::gui::AppendRequest");
        qRegisterMetaType<seedarc::gui::ConsolidateRequest>("seedarc::gui::ConsolidateRequest");
        qRegisterMetaType<seedarc::gui::SpliceCheckRequest>("seedarc::gui::SpliceCheckRequest");
        qRegisterMetaType<seedarc::gui::SpliceRequest>("seedarc::gui::SpliceRequest");
        qRegisterMetaType<seedarc::gui::SplitCheckRequest>("seedarc::gui::SplitCheckRequest");
        qRegisterMetaType<seedarc::gui::SplitRequest>("seedarc::gui::SplitRequest");
        qRegisterMetaType<seedarc::gui::RemoveCheckRequest>("seedarc::gui::RemoveCheckRequest");
        qRegisterMetaType<seedarc::gui::RemoveRequest>("seedarc::gui::RemoveRequest");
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
    } catch (const std::exception &ex) {
        running_ = false;
        currentOp_ = OperationKind::None;
        const seedarc::Error err = errorFromException(ex);
        emit operationFailed(
            kind, err.code, errorTitle(err.code),
            QString::fromUtf8(err.message.data(), static_cast<qsizetype>(err.message.size())));
        return false;
    } catch (...) {
        running_ = false;
        currentOp_ = OperationKind::None;
        emit operationFailed(kind, seedarc::ErrorCode::resource_limit,
                             errorTitle(seedarc::ErrorCode::resource_limit),
                             QStringLiteral("无法启动后台工作线程"));
        return false;
    }

    emit runningChanged(true);
    return true;
}

seedarc::experimental::ProgressCallback OperationRunner::makeProgressCallback(std::uint64_t opId) {
    return [this, opId](const seedarc::experimental::Progress &progress) {
        OperationProgress full{progress.phase,      progress.done,        progress.total,
                               progress.files_done, progress.files_total, {}};
        for (const auto &file : progress.files) { // valid only during this call
            full.files.append({fromArchivePath(file.path), file.done, file.size});
        }
        QMetaObject::invokeMethod(
            this,
            [this, opId, full = std::move(full)]() {
                if (opId != opId_ || !running_ || stopSource_.stop_requested()) {
                    return;
                }
                emit progressChanged(full.phase, full.done, full.total);
                emit progressDetailed(full);
            },
            Qt::QueuedConnection);
    };
}

seedarc::experimental::NextName OperationRunner::makeNextName(std::uint64_t opId,
                                                              std::function<QString()> next) {
    if (!next) {
        return {};
    }
    return [this, opId, next = std::move(next)]() -> std::optional<std::string> {
        const QString path = next();
        if (path.isEmpty()) {
            return std::nullopt;
        }
        QMetaObject::invokeMethod(
            this,
            [this, opId, path]() {
                if (opId == opId_ && running_) {
                    emit outputRenamed(path);
                }
            },
            Qt::QueuedConnection);
        return QFileInfo(QDir::fromNativeSeparators(path)).fileName().toStdString();
    };
}

template <typename EmitFn>
void OperationRunner::finishOnUiThread(std::uint64_t opId, bool cancelWinsOnFinish,
                                       EmitFn &&emitOutcome) {
    QMetaObject::invokeMethod(
        this,
        [this, opId, cancelWinsOnFinish, emitFn = std::forward<EmitFn>(emitOutcome)]() mutable {
            if (opId != opId_) {
                return;
            }
            const bool cancelledOnUi = cancelWinsOnFinish && stopSource_.stop_requested();
            joinWorker();
            const OperationKind finishedKind = currentOp_;
            running_ = false;
            currentOp_ = OperationKind::None;
            emit runningChanged(false);
            if (cancelledOnUi) {
                emit operationCancelled(finishedKind);
                return;
            }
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

bool OperationRunner::startPack(const PackRequest &request) {
    if (running_) {
        return false;
    }
    if (request.foreignFormat) {
        return startForeignPack(request);
    }

    std::vector<std::filesystem::path> fsInputs;
    fsInputs.reserve(static_cast<std::size_t>(request.inputPaths.size()));
    for (const QString &input : request.inputPaths) {
        if (!input.isEmpty()) {
            fsInputs.push_back(toFsPath(input));
        }
    }
    auto outputPath = toFsPath(request.outputArchive);
    CompressionConfig compression = request.compression;
    RuntimeConfig runtime = request.runtime;

    return launchOperation(
        OperationKind::Pack,
        [this, fsInputs = std::move(fsInputs), outputPath = std::move(outputPath),
         nextOutput = request.nextOutput, compression = std::move(compression),
         runtime = std::move(runtime)](std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::PackSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                if (fsInputs.empty()) {
                    result = std::unexpected(seedarc::Error{seedarc::ErrorCode::invalid_argument,
                                                            "未选择待压缩的文件或目录"});
                } else {
                    auto options = buildPackOptions(false, compression, runtime, true,
                                                    makeProgressCallback(opId));
                    if (!options) {
                        result = std::unexpected(std::move(options.error()));
                    } else {
                        options->next_name = makeNextName(opId, std::move(nextOutput));
                        result = seedarc::experimental::pack_tree(
                            std::span<const std::filesystem::path>{fsInputs}, outputPath, *options,
                            opStopSource.get_token());
                    }
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit packFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startExtract(const ExtractRequest &request) {
    if (running_) {
        return false;
    }
    if (request.foreign) {
        return startForeignExtract(request);
    }

    auto archiveFs = toFsPath(request.archivePath);
    auto targetFs = toFsPath(request.targetDir);
    std::vector<std::string> selectedPaths;
    selectedPaths.reserve(static_cast<std::size_t>(request.selectedArchivePaths.size()));
    for (const QString &entry : request.selectedArchivePaths) {
        selectedPaths.push_back(entry.toUtf8().toStdString());
    }
    RuntimeConfig runtime = request.runtime;
    ExpansionPredicate predicate = expansionPredicate_;

    return launchOperation(
        OperationKind::Extract,
        [this, archiveFs = std::move(archiveFs), targetFs = std::move(targetFs),
         nextOutput = request.nextOutput, selectedPaths = std::move(selectedPaths),
         runtime = std::move(runtime), predicate = std::move(predicate)](
            std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::ExtractSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                const std::size_t jobs = runtime.extractJobs.value_or(defaultParallelJobs());
                seedarc::experimental::ExtractOptions options;
                options.decode_jobs = jobs;
                options.write_jobs = jobs;
                options.memory_budget = runtime.memoryBudgetBytes;
                options.max_output_bytes = runtime.maxOutputBytes;
                options.recheck_contents = runtime.recheckContents;
                options.next_name = makeNextName(opId, std::move(nextOutput));
                options.on_progress = makeProgressCallback(opId);
                options.on_plan =
                    [this, opId, maxOut = runtime.maxOutputBytes, planStopSource = opStopSource,
                     checkExpansion = std::move(predicate)](std::uint64_t outputBytes,
                                                            std::uint64_t archiveBytes) mutable {
                        // If the declared output already exceeds max_output_bytes, let core refuse
                        // with resource_limit directly without showing a pointless confirmation
                        // dialog.
                        if (maxOut.has_value() && outputBytes > *maxOut) {
                            return;
                        }
                        if (!checkExpansion || !checkExpansion(outputBytes, archiveBytes)) {
                            return;
                        }
                        const std::stop_token token = planStopSource.get_token();
                        if (token.stop_requested()) {
                            return;
                        }
                        std::uint64_t activePromptId = 0;
                        {
                            std::lock_guard<std::mutex> lock(promptMutex_);
                            activePromptId = ++promptId_;
                            promptPending_ = true;
                            promptResolved_ = false;
                            promptAllowed_ = false;
                        }
                        const bool posted = QMetaObject::invokeMethod(
                            this,
                            [this, opId, activePromptId, output = static_cast<quint64>(outputBytes),
                             archive = static_cast<quint64>(archiveBytes)]() {
                                const bool connected = isSignalConnected(QMetaMethod::fromSignal(
                                    &OperationRunner::expansionConfirmationRequired));
                                if (!connected || opId != opId_ || !running_ ||
                                    stopSource_.stop_requested()) {
                                    respondToExpansionPrompt(activePromptId, false);
                                    return;
                                }
                                {
                                    std::lock_guard<std::mutex> lock(promptMutex_);
                                    if (!promptPending_ || promptResolved_ ||
                                        promptId_ != activePromptId) {
                                        return;
                                    }
                                }
                                emit expansionConfirmationRequired(
                                    static_cast<quint64>(activePromptId), output, archive);
                            },
                            Qt::QueuedConnection);
                        if (!posted) {
                            respondToExpansionPrompt(activePromptId, false);
                        }

                        std::unique_lock<std::mutex> lock(promptMutex_);
                        promptCv_.wait(lock, [this, &token, activePromptId]() {
                            return (promptId_ == activePromptId && promptResolved_) ||
                                   token.stop_requested();
                        });
                        const bool allowed = (promptId_ == activePromptId) && promptResolved_ &&
                                             promptAllowed_ && !token.stop_requested();
                        if (promptId_ == activePromptId) {
                            promptPending_ = false;
                        }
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
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit extractFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

// ADR-0023 phase 4: an archive of another program; progress as for a SeedArc pack (preparing,
// then encoding by input bytes read).
bool OperationRunner::startForeignPack(const PackRequest &request) {
    std::vector<std::filesystem::path> fsInputs;
    fsInputs.reserve(static_cast<std::size_t>(request.inputPaths.size()));
    for (const QString &input : request.inputPaths) {
        if (!input.isEmpty()) {
            fsInputs.push_back(toFsPath(input));
        }
    }
    auto outputPath = toFsPath(request.outputArchive);
    seedarc::experimental::ForeignCreateOptions options;
    options.format = *request.foreignFormat;
    options.tier = nearestTier(request.compression.tierName).toStdString();
    options.threads = request.runtime.packJobs;
    options.max_files = request.runtime.maxFiles;
    if (request.password) {
        options.password = request.password->toUtf8().toStdString();
        options.encrypt_names = request.encryptNames;
    }
    // A custom recipe or Seed describes a SeedArc archive; it has no level for another format.
    const bool customRecipe = !request.compression.customRecipeOrSeed.trimmed().isEmpty();

    return launchOperation(
        OperationKind::Pack,
        [this, fsInputs = std::move(fsInputs), outputPath = std::move(outputPath),
         nextOutput = request.nextOutput, options = std::move(options),
         customRecipe](std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::ForeignCreateSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                if (fsInputs.empty()) {
                    result = std::unexpected(seedarc::Error{seedarc::ErrorCode::invalid_argument,
                                                            "未选择待压缩的文件或目录"});
                } else if (customRecipe) {
                    result = std::unexpected(seedarc::Error{
                        seedarc::ErrorCode::invalid_argument,
                        "自定义配方或 Seed 只用于 SeedArc 归档；其他格式请选择一个档位"});
                } else {
                    options.on_progress = makeProgressCallback(opId);
                    options.next_name = makeNextName(opId, std::move(nextOutput));
                    result = seedarc::experimental::create_foreign_archive(
                        std::span<const std::filesystem::path>{fsInputs}, outputPath, options,
                        opStopSource.get_token());
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }
            if (options.password) {
                std::fill(options.password->begin(), options.password->end(), '\0');
            }

            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit foreignPackFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

// ADR-0023 / ADR-0024: an archive of another program or some paths of it, with the runtime's output
// limit and recheck setting, and the name encoding the browse page shows; progress: decoding, then
// checking.
bool OperationRunner::startForeignExtract(const ExtractRequest &request) {
    auto archiveFs = toFsPath(request.archivePath);
    auto targetFs = toFsPath(request.targetDir);
    seedarc::experimental::ForeignExtractOptions options;
    options.limits.max_output_bytes = request.runtime.maxOutputBytes;
    options.recheck_contents = request.runtime.recheckContents;
    options.name_encoding = request.nameEncoding;
    for (const QString &path : request.selectedArchivePaths) {
        options.paths.push_back(path.toUtf8().toStdString());
    }
    if (request.password) {
        options.password = request.password->toUtf8().toStdString();
    }

    return launchOperation(
        OperationKind::Extract,
        [this, archiveFs = std::move(archiveFs), targetFs = std::move(targetFs),
         nextOutput = request.nextOutput,
         options = std::move(options)](std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::ForeignExtractSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                options.on_progress = makeProgressCallback(opId);
                options.next_name = makeNextName(opId, std::move(nextOutput));
                result = seedarc::experimental::extract_foreign_archive(
                    archiveFs, targetFs, options, opStopSource.get_token());
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }
            if (options.password) {
                std::fill(options.password->begin(), options.password->end(), '\0');
            }

            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit foreignExtractFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startVerify(const VerifyRequest &request) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(request.archivePath);
    RuntimeConfig runtime = request.runtime;

    return launchOperation(
        OperationKind::Verify,
        [this, archiveFs = std::move(archiveFs),
         runtime = std::move(runtime)](std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::VerifySummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                seedarc::experimental::VerifyOptions options;
                options.jobs = runtime.extractJobs.value_or(defaultParallelJobs());
                options.memory_budget = runtime.memoryBudgetBytes;
                options.on_progress = makeProgressCallback(opId);
                result = seedarc::experimental::verify_archive(archiveFs, options,
                                                               opStopSource.get_token());
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, true, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit verifyFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startInspect(const QString &archivePath,
                                   const std::optional<QString> &password,
                                   seedarc::experimental::ForeignNameEncoding nameEncoding) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(archivePath);
    std::optional<std::string> utf8Password;
    if (password) {
        utf8Password = password->toUtf8().toStdString();
    }

    return launchOperation(OperationKind::Inspect, [this, archiveFs = std::move(archiveFs),
                                                    utf8Password = std::move(utf8Password),
                                                    nameEncoding](
                                                       std::uint64_t opId,
                                                       std::stop_source opStopSource) mutable {
        struct InspectResult {
            seedarc::experimental::ArchiveDescription description;
            seedarc::experimental::ArchiveListing listing;
        };
        struct ForeignResult {
            seedarc::experimental::ForeignListing listing;
            std::uint64_t archiveBytes = 0;
        };

        std::expected<InspectResult, seedarc::Error> result =
            std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
        std::optional<std::expected<ForeignResult, seedarc::Error>> foreign;
        try {
            const std::stop_token token = opStopSource.get_token();
            auto detected = token.stop_requested()
                                ? std::expected<std::optional<seedarc::experimental::ForeignLayers>,
                                                seedarc::Error>{std::nullopt}
                                : seedarc::experimental::detect_foreign_archive(archiveFs, token);
            if (detected && *detected) {
                seedarc::experimental::ForeignListOptions listOptions;
                listOptions.password = utf8Password;
                listOptions.name_encoding = nameEncoding;
                listOptions.on_progress = makeProgressCallback(opId);
                auto listing =
                    seedarc::experimental::list_foreign_archive(archiveFs, listOptions, token);
                if (listOptions.password) {
                    std::fill(listOptions.password->begin(), listOptions.password->end(), '\0');
                }
                if (listing) {
                    std::error_code ec;
                    const auto size = std::filesystem::file_size(archiveFs, ec);
                    // Bytes in front of the archive (an image) are not part of it.
                    const auto offset = listing->archive_offset;
                    foreign =
                        ForeignResult{std::move(*listing), ec || size < offset ? 0 : size - offset};
                } else {
                    foreign = std::unexpected(listing.error());
                }
            }
            if (foreign) {
                // reported below
            } else if (token.stop_requested()) {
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

        if (utf8Password) {
            std::fill(utf8Password->begin(), utf8Password->end(), '\0');
        }
        finishOnUiThread(
            opId, true,
            [this, result = std::move(result), foreign = std::move(foreign)](OperationKind kind) {
                if (foreign) {
                    if (*foreign) {
                        emit foreignInspectFinished((*foreign)->listing,
                                                    static_cast<quint64>((*foreign)->archiveBytes));
                    } else {
                        emitErrorOrCancel(kind, foreign->error());
                    }
                } else if (result) {
                    emit inspectFinished(result->description, result->listing);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
    });
}

bool OperationRunner::startDescribe(const QString &archivePath) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(archivePath);

    return launchOperation(
        OperationKind::Describe, [this, archivePath, archiveFs = std::move(archiveFs)](
                                     std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::ArchiveDescription, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                const std::stop_token token = opStopSource.get_token();
                if (token.stop_requested()) {
                    result =
                        std::unexpected(seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                } else if (archiveFs.empty()) {
                    result = std::unexpected(
                        seedarc::Error{seedarc::ErrorCode::invalid_argument, "未选择源归档文件"});
                } else {
                    auto description = seedarc::experimental::describe_archive(archiveFs);
                    if (!description) {
                        result = std::unexpected(description.error());
                    } else if (token.stop_requested()) {
                        result = std::unexpected(
                            seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                    } else {
                        result = std::move(*description);
                    }
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, true,
                             [this, archivePath = std::move(archivePath),
                              result = std::move(result)](OperationKind kind) {
                                 if (result) {
                                     emit describeFinished(archivePath, *result);
                                 } else {
                                     emitErrorOrCancel(kind, result.error());
                                 }
                             });
        });
}

bool OperationRunner::startDetect(const QString &archivePath) {
    if (running_) {
        return false;
    }

    return launchOperation(
        OperationKind::Detect, [this, archivePath, archiveFs = toFsPath(archivePath)](
                                   std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<bool, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                const auto detected = seedarc::experimental::detect_foreign_archive(
                    archiveFs, opStopSource.get_token());
                if (detected) {
                    result = detected->has_value();
                } else {
                    result = std::unexpected(detected.error());
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, true,
                             [this, archivePath = std::move(archivePath),
                              result = std::move(result)](OperationKind kind) {
                                 if (result) {
                                     emit detectFinished(archivePath, *result);
                                 } else {
                                     emitErrorOrCancel(kind, result.error());
                                 }
                             });
        });
}

bool OperationRunner::startAppend(const AppendRequest &request) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(request.archivePath);
    std::vector<std::filesystem::path> fsInputs;
    fsInputs.reserve(static_cast<std::size_t>(request.inputPaths.size()));
    for (const QString &input : request.inputPaths) {
        if (!input.isEmpty()) {
            fsInputs.push_back(toFsPath(input));
        }
    }
    auto outputPath = toFsPath(request.outputArchive);
    const bool inheritLastRecipe = request.inheritLastRecipe;
    CompressionConfig compression = request.compression;
    RuntimeConfig runtime = request.runtime;

    return launchOperation(
        OperationKind::Append,
        [this, archiveFs = std::move(archiveFs), fsInputs = std::move(fsInputs),
         outputPath = std::move(outputPath), inheritLastRecipe,
         compression = std::move(compression),
         runtime = std::move(runtime)](std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::AppendSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                if (archiveFs.empty()) {
                    result = std::unexpected(
                        seedarc::Error{seedarc::ErrorCode::invalid_argument, "未选择源归档文件"});
                } else if (fsInputs.empty()) {
                    result = std::unexpected(seedarc::Error{seedarc::ErrorCode::invalid_argument,
                                                            "未选择待追加的文件或目录"});
                } else {
                    auto options = buildPackOptions(inheritLastRecipe, compression, runtime, true,
                                                    makeProgressCallback(opId));
                    if (!options) {
                        result = std::unexpected(std::move(options.error()));
                    } else {
                        result = seedarc::experimental::append_tree(
                            archiveFs, std::span<const std::filesystem::path>{fsInputs}, outputPath,
                            *options, opStopSource.get_token());
                    }
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit appendFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startChange(const ChangeRequest &request) {
    return launchOperation(
        request.recompress         ? OperationKind::Consolidate
        : request.remove.isEmpty() ? OperationKind::Append
                                   : OperationKind::Remove,
        [this, request, system = changeSystem_](std::uint64_t opId,
                                                std::stop_source opStopSource) mutable {
            std::expected<ChangeOutcome, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                const auto stop = opStopSource.get_token();
                if (const auto &how = request.recompress) {
                    const auto options =
                        buildPackOptions(how->keepRecipe, how->compression, request.runtime, false,
                                         makeProgressCallback(opId));
                    result = options ? recompressArchive(request, *options, stop, system)
                                     : std::unexpected(options.error());
                } else {
                    const auto change = request.remove.isEmpty() ? addToArchive : removeFromArchive;
                    result = change(request, makeProgressCallback(opId), stop, system);
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            }
            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit changeFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startUndoChange(const ChangeUndo &undo) {
    return launchOperation(
        OperationKind::Append,
        [this, undo, system = changeSystem_](std::uint64_t opId, std::stop_source) mutable {
            std::expected<ChangeOutcome, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                result = undoChange(undo, system);
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            }
            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit changeUndone(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startConsolidate(const ConsolidateRequest &request) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(request.archivePath);
    auto outputPath = toFsPath(request.outputArchive);
    const bool inheritLastRecipe = request.inheritLastRecipe;
    CompressionConfig compression = request.compression;
    RuntimeConfig runtime = request.runtime;

    return launchOperation(
        OperationKind::Consolidate,
        [this, archiveFs = std::move(archiveFs), outputPath = std::move(outputPath),
         inheritLastRecipe, compression = std::move(compression),
         runtime = std::move(runtime)](std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::ConsolidateSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                if (archiveFs.empty()) {
                    result = std::unexpected(
                        seedarc::Error{seedarc::ErrorCode::invalid_argument, "未选择源归档文件"});
                } else {
                    auto options = buildPackOptions(inheritLastRecipe, compression, runtime, false,
                                                    makeProgressCallback(opId));
                    if (!options) {
                        result = std::unexpected(std::move(options.error()));
                    } else {
                        result = seedarc::experimental::consolidate_archive(
                            archiveFs, outputPath, *options, opStopSource.get_token());
                    }
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit consolidateFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startCheckSplice(const SpliceCheckRequest &request) {
    if (running_) {
        return false;
    }

    QStringList archivePaths = request.archivePaths;
    QString outputArchive = request.outputArchive;
    std::vector<std::filesystem::path> fsArchives;
    fsArchives.reserve(static_cast<std::size_t>(archivePaths.size()));
    for (const QString &archive : archivePaths) {
        fsArchives.push_back(toFsPath(archive));
    }
    auto outputPath = toFsPath(outputArchive);

    return launchOperation(
        OperationKind::CheckSplice,
        [this, archivePaths = std::move(archivePaths), outputArchive = std::move(outputArchive),
         fsArchives = std::move(fsArchives), outputPath = std::move(outputPath)](
            std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::GenerationsCheck, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                const std::stop_token token = opStopSource.get_token();
                if (token.stop_requested()) {
                    result =
                        std::unexpected(seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                } else {
                    auto check = seedarc::experimental::check_splice(
                        std::span<const std::filesystem::path>{fsArchives}, outputPath, token);
                    const bool issueCancelled = std::ranges::any_of(
                        check.issues, [](const seedarc::experimental::PlanIssue &issue) {
                            return issue.code == seedarc::ErrorCode::cancelled;
                        });
                    if (token.stop_requested() || issueCancelled) {
                        result = std::unexpected(
                            seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                    } else {
                        result = std::move(check);
                    }
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, true,
                             [this, archivePaths = std::move(archivePaths),
                              outputArchive = std::move(outputArchive),
                              result = std::move(result)](OperationKind kind) {
                                 if (result) {
                                     emit spliceCheckFinished(archivePaths, outputArchive, *result);
                                 } else {
                                     emitErrorOrCancel(kind, result.error());
                                 }
                             });
        });
}

bool OperationRunner::startSplice(const SpliceRequest &request) {
    if (running_) {
        return false;
    }

    std::vector<std::filesystem::path> fsArchives;
    fsArchives.reserve(static_cast<std::size_t>(request.archivePaths.size()));
    for (const QString &archive : request.archivePaths) {
        fsArchives.push_back(toFsPath(archive));
    }
    auto outputPath = toFsPath(request.outputArchive);
    RuntimeConfig runtime = request.runtime;

    return launchOperation(
        OperationKind::Splice,
        [this, fsArchives = std::move(fsArchives), outputPath = std::move(outputPath),
         runtime = std::move(runtime)](std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::SpliceSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                seedarc::experimental::SpliceOptions options;
                options.jobs = runtime.extractJobs.value_or(defaultParallelJobs());
                options.memory_budget = runtime.memoryBudgetBytes;
                options.on_progress = makeProgressCallback(opId);
                result = seedarc::experimental::splice_archives(
                    std::span<const std::filesystem::path>{fsArchives}, outputPath, options,
                    opStopSource.get_token());
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit spliceFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startCheckSplit(const SplitCheckRequest &request) {
    if (running_) {
        return false;
    }

    QString archivePath = request.archivePath;
    QList<std::uint32_t> generations = request.generations;
    QString outputArchive = request.outputArchive;
    auto archiveFs = toFsPath(archivePath);
    std::vector<std::uint32_t> gens(generations.cbegin(), generations.cend());
    auto outputPath = toFsPath(outputArchive);

    return launchOperation(
        OperationKind::CheckSplit,
        [this, archivePath = std::move(archivePath), generations = std::move(generations),
         outputArchive = std::move(outputArchive), archiveFs = std::move(archiveFs),
         gens = std::move(gens), outputPath = std::move(outputPath)](
            std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::GenerationsCheck, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                const std::stop_token token = opStopSource.get_token();
                if (token.stop_requested()) {
                    result =
                        std::unexpected(seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                } else {
                    auto check = seedarc::experimental::check_split(
                        archiveFs, std::span<const std::uint32_t>{gens}, outputPath, token);
                    const bool issueCancelled = std::ranges::any_of(
                        check.issues, [](const seedarc::experimental::PlanIssue &issue) {
                            return issue.code == seedarc::ErrorCode::cancelled;
                        });
                    if (token.stop_requested() || issueCancelled) {
                        result = std::unexpected(
                            seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                    } else {
                        result = std::move(check);
                    }
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(
                opId, true,
                [this, archivePath = std::move(archivePath), generations = std::move(generations),
                 outputArchive = std::move(outputArchive),
                 result = std::move(result)](OperationKind kind) {
                    if (result) {
                        emit splitCheckFinished(archivePath, generations, outputArchive, *result);
                    } else {
                        emitErrorOrCancel(kind, result.error());
                    }
                });
        });
}

bool OperationRunner::startSplit(const SplitRequest &request) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(request.archivePath);
    std::vector<std::uint32_t> gens(request.generations.cbegin(), request.generations.cend());
    auto outputPath = toFsPath(request.outputArchive);
    RuntimeConfig runtime = request.runtime;

    return launchOperation(
        OperationKind::Split, [this, archiveFs = std::move(archiveFs), gens = std::move(gens),
                               outputPath = std::move(outputPath), runtime = std::move(runtime)](
                                  std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::SplitSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                seedarc::experimental::SplitOptions options;
                options.jobs = runtime.extractJobs.value_or(defaultParallelJobs());
                options.memory_budget = runtime.memoryBudgetBytes;
                options.on_progress = makeProgressCallback(opId);
                result = seedarc::experimental::split_archive(
                    archiveFs, std::span<const std::uint32_t>{gens}, outputPath, options,
                    opStopSource.get_token());
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit splitFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

bool OperationRunner::startCheckRemove(const RemoveCheckRequest &request) {
    if (running_) {
        return false;
    }

    QString archivePath = request.archivePath;
    QStringList archivePaths = request.archivePaths;
    QString outputArchive = request.outputArchive;
    auto archiveFs = toFsPath(archivePath);
    std::vector<std::string> paths;
    paths.reserve(static_cast<std::size_t>(archivePaths.size()));
    for (const QString &p : archivePaths) {
        paths.push_back(p.toUtf8().toStdString());
    }
    auto outputPath = toFsPath(outputArchive);

    return launchOperation(
        OperationKind::CheckRemove,
        [this, archivePath = std::move(archivePath), archivePaths = std::move(archivePaths),
         outputArchive = std::move(outputArchive), archiveFs = std::move(archiveFs),
         paths = std::move(paths), outputPath = std::move(outputPath)](
            std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::RemovePlan, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                const std::stop_token token = opStopSource.get_token();
                if (token.stop_requested()) {
                    result =
                        std::unexpected(seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                } else {
                    auto plan = seedarc::experimental::check_remove(
                        archiveFs, std::span<const std::string>{paths}, outputPath, token);
                    const bool issueCancelled = std::ranges::any_of(
                        plan.issues, [](const seedarc::experimental::PlanIssue &issue) {
                            return issue.code == seedarc::ErrorCode::cancelled;
                        });
                    if (token.stop_requested() || issueCancelled) {
                        result = std::unexpected(
                            seedarc::Error{seedarc::ErrorCode::cancelled, "cancelled"});
                    } else {
                        result = std::move(plan);
                    }
                }
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(
                opId, true,
                [this, archivePath = std::move(archivePath), archivePaths = std::move(archivePaths),
                 outputArchive = std::move(outputArchive),
                 result = std::move(result)](OperationKind kind) {
                    if (result) {
                        emit removeCheckFinished(archivePath, archivePaths, outputArchive, *result);
                    } else {
                        emitErrorOrCancel(kind, result.error());
                    }
                });
        });
}

bool OperationRunner::startRemove(const RemoveRequest &request) {
    if (running_) {
        return false;
    }

    auto archiveFs = toFsPath(request.archivePath);
    std::vector<std::string> paths;
    paths.reserve(static_cast<std::size_t>(request.archivePaths.size()));
    for (const QString &p : request.archivePaths) {
        paths.push_back(p.toUtf8().toStdString());
    }
    auto outputPath = toFsPath(request.outputArchive);
    RuntimeConfig runtime = request.runtime;

    return launchOperation(
        OperationKind::Remove, [this, archiveFs = std::move(archiveFs), paths = std::move(paths),
                                outputPath = std::move(outputPath), runtime = std::move(runtime)](
                                   std::uint64_t opId, std::stop_source opStopSource) mutable {
            std::expected<seedarc::experimental::RemoveSummary, seedarc::Error> result =
                std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error, "unknown error"});
            try {
                seedarc::experimental::RemoveOptions options;
                options.jobs = runtime.packJobs;
                options.memory_budget = runtime.memoryBudgetBytes;
                options.on_progress = makeProgressCallback(opId);
                result = seedarc::experimental::remove_from_archive(
                    archiveFs, std::span<const std::string>{paths}, outputPath, options,
                    opStopSource.get_token());
            } catch (const std::exception &ex) {
                result = std::unexpected(errorFromException(ex));
            } catch (...) {
                result = std::unexpected(seedarc::Error{seedarc::ErrorCode::io_error,
                                                        "unexpected non-standard exception"});
            }

            finishOnUiThread(opId, false, [this, result = std::move(result)](OperationKind kind) {
                if (result) {
                    emit removeFinished(*result);
                } else {
                    emitErrorOrCancel(kind, result.error());
                }
            });
        });
}

void OperationRunner::respondToExpansionPrompt(quint64 promptId, bool allow) {
    {
        std::lock_guard<std::mutex> lock(promptMutex_);
        if (!promptPending_ || promptResolved_ || promptId != static_cast<quint64>(promptId_)) {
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
