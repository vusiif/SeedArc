// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive_change.hpp"

#include "path_utils.hpp"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QStorageInfo>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#endif

namespace seedarc::gui {

namespace {

namespace fs = std::filesystem;
using seedarc::Error;
using seedarc::ErrorCode;

std::unexpected<Error> failure(ErrorCode code, const QString &message) {
    return std::unexpected(Error{code, message.toUtf8().toStdString()});
}

QString nameOf(const QString &path) { return QFileInfo(path).fileName(); }

// "photos（修改前）.sarc" beside "photos.sarc", or with a number when that is taken.
QString freeNameBeside(const QString &archive, const QString &tag) {
    const QFileInfo info(archive);
    const QString name = info.fileName();
    const QString stem = stripArchiveExtension(name);
    const QString extension = name.sliced(stem.size());
    for (int n = 1; n <= 1000; ++n) {
        const QString path = info.absolutePath() + QLatin1Char('/') + stem +
                             (n == 1 ? QStringLiteral("（%1）").arg(tag)
                                     : QStringLiteral("（%1 %2）").arg(tag).arg(n)) +
                             extension;
        std::error_code ec;
        if (fs::symlink_status(toFsPath(path), ec).type() == fs::file_type::not_found) {
            return path;
        }
    }
    return {};
}

// A file made here, removed at the end unless it was handed on or somebody changed it.
class OwnFile {
  public:
    explicit OwnFile(QString path) : path_(std::move(path)) {}
    ~OwnFile() {
        if (stamp_ && fileStamp(path_) == stamp_) {
            std::error_code ec;
            fs::remove(toFsPath(path_), ec);
        }
    }
    OwnFile(const OwnFile &) = delete;
    OwnFile &operator=(const OwnFile &) = delete;

    [[nodiscard]] const QString &path() const { return path_; }
    void written() { stamp_ = fileStamp(path_); }
    void release() { stamp_.reset(); }
    [[nodiscard]] const std::optional<FileStamp> &stamp() const { return stamp_; }

  private:
    QString path_;
    std::optional<FileStamp> stamp_;
};

QString joined(const QString &folder, const QString &name) {
    return folder.isEmpty() || name.isEmpty() ? folder + name : folder + QLatin1Char('/') + name;
}

QString key(const QString &path) {
    return path.normalized(QString::NormalizationForm_C).toCaseFolded();
}

bool holds(const QString &folder, const QString &file) {
    std::error_code ec;
    const fs::path outer = toFsPath(folder);
    for (fs::path p = fs::absolute(toFsPath(file), ec); !ec; p = p.parent_path()) {
        std::error_code ignored;
        if (fs::equivalent(p, outer, ignored)) {
            return true;
        }
        if (p == p.parent_path()) {
            break;
        }
    }
    return false;
}

// The archive paths the inputs' files will get.
std::expected<QStringList, Error> pathsToAdd(const QStringList &inputs, const QString &into,
                                             std::uint64_t maxFiles, const std::stop_token &stop) {
    QStringList out;
    for (const QString &input : inputs) {
        const fs::path root = toFsPath(input);
        const QString base = joined(into, nameOf(input));
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            out += base;
            continue;
        }
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end;
             it.increment(ec)) {
            if (stop.stop_requested()) {
                return failure(ErrorCode::cancelled, QStringLiteral("cancelled"));
            }
            if (!it->is_directory(ec)) {
                out += joined(base, fromFsPath(it->path().lexically_relative(root))
                                        .replace(QLatin1Char('\\'), QLatin1Char('/')));
            }
            if (static_cast<std::uint64_t>(out.size()) > maxFiles) {
                return failure(ErrorCode::resource_limit,
                               QStringLiteral("文件太多，超过了设置里的上限。"));
            }
        }
        if (ec) {
            return failure(ErrorCode::io_error, QStringLiteral("读不了“%1”。").arg(input));
        }
    }
    if (out.isEmpty()) {
        return failure(ErrorCode::invalid_argument,
                       QStringLiteral("里面没有文件可以添加，空文件夹不能单独加。"));
    }
    return out;
}

std::optional<std::uint64_t> freeBytesIn(const QString &folder) {
    const QStorageInfo disk(folder);
    if (!disk.isValid() || disk.bytesAvailable() < 0) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(disk.bytesAvailable());
}

std::unexpected<Error> changedMeanwhile(const QString &archive) {
    return failure(ErrorCode::output_conflict,
                   QStringLiteral("“%1”被别的程序改过，所以没有动它。").arg(nameOf(archive)));
}

// `fresh` in the place of `target`, which has to be `expected` still and becomes `backup`.
std::expected<void, Error> putInPlace(const QString &target, const FileStamp &expected,
                                      const QString &fresh, const QString &backup,
                                      const ChangeSystem &system) {
    constexpr int tries = 10; // a virus scanner or our own preview may hold it for a moment
    std::error_code ec;
    for (int n = 1;; ++n) {
        if (fileStamp(target) != expected) {
            return changedMeanwhile(target);
        }
        const std::uint32_t error = system.replace(target, fresh, backup);
        if (error == 0) {
            break;
        }
        // The one bad place to stop: the old archive has its new name, the new one not yet.
        if (!fs::exists(toFsPath(target), ec) && fs::exists(toFsPath(backup), ec) &&
            !system.move(backup, target)) {
            return failure(ErrorCode::io_error,
                           QStringLiteral("替换到一半时出错，“%1”这个名字现在空着。原来的压缩包"
                                          "完好，叫“%2”；改过的叫“%3”。请把需要的那个改回原名。")
                               .arg(nameOf(target), nameOf(backup), nameOf(fresh)));
        }
        if (n == tries) {
            return failure(ErrorCode::io_error,
                           QStringLiteral("替换不了“%1”，可能有别的程序正开着它。原来的压缩包没有"
                                          "变。（Windows 错误 %2）")
                               .arg(nameOf(target))
                               .arg(error));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (fileStamp(backup) == expected) {
        return {};
    }
    // Somebody changed it between the look and the replacement: theirs goes back.
    if (system.move(target, fresh) && system.move(backup, target)) {
        return changedMeanwhile(target);
    }
    return failure(ErrorCode::io_error,
                   QStringLiteral("“%1”在替换时被别的程序改过。那一份叫“%2”，请检查。")
                       .arg(nameOf(target), nameOf(backup)));
}

// The replaced archive at `backup` goes to the recycle bin, or stays beside the archive.
QString putAway(const QString &backup, const FileStamp &stamp, bool keep,
                const ChangeSystem &system, ChangeOutcome &out) {
    QString place = backup;
    if (!keep) {
        if (const auto recycled = system.recycle(backup)) {
            place = *recycled;
        }
    }
    out.oldBytes = stamp.size;
    if (place == backup) {
        out.leftBeside = nameOf(backup);
    }
    return place;
}

std::expected<FileStamp, Error> beginChange(const ChangeRequest &request) {
    const auto stamp = fileStamp(request.archive);
    if (!stamp) {
        return failure(ErrorCode::io_error,
                       QStringLiteral("读不了“%1”。").arg(nameOf(request.archive)));
    }
    if (request.saveAs.isEmpty() && !QFileInfo(request.archive).isWritable()) {
        return failure(ErrorCode::io_error,
                       QStringLiteral("“%1”是只读的，改不了。").arg(nameOf(request.archive)));
    }
    return *stamp;
}

std::expected<void, Error> checkSpace(const ChangeRequest &request, const ChangeSystem &system,
                                      std::uint64_t needed) {
    const QString &target = request.saveAs.isEmpty() ? request.archive : request.saveAs;
    const auto free = system.freeBytes(QFileInfo(target).absolutePath());
    if (free && *free < needed) {
        return failure(ErrorCode::io_error,
                       QStringLiteral("磁盘空间不够：要先写好新的压缩包，至少还要 %1。")
                           .arg(formatBytes(needed)));
    }
    return {};
}

QString newFileName(const ChangeRequest &request) {
    return request.saveAs.isEmpty() ? freeNameBeside(request.archive, QStringLiteral("修改后"))
                                    : request.saveAs;
}

bool leavesNothing(const fs::path &archive, const std::vector<std::string> &paths) {
    const auto listing = seedarc::experimental::list_archive(archive);
    if (!listing) {
        return false;
    }
    const std::set<std::string, std::less<>> chosen(paths.begin(), paths.end());
    const auto goes = [&chosen](std::string_view path) {
        for (auto end = path.size(); end != std::string_view::npos && end != 0;
             end = path.rfind('/', end - 1)) {
            if (chosen.contains(path.substr(0, end))) {
                return true;
            }
        }
        return false;
    };
    return std::ranges::all_of(listing->files, goes, &seedarc::experimental::ListedFile::path) &&
           std::ranges::all_of(listing->empty_directories, goes);
}

// `fresh` is written: it takes the place of the old archive, unless it was to be another one.
std::expected<ChangeOutcome, Error> finishChange(const ChangeRequest &request,
                                                 const FileStamp &before, OwnFile &fresh,
                                                 const std::stop_token &stop,
                                                 const ChangeSystem &system, ChangeOutcome out) {
    if (!request.saveAs.isEmpty()) {
        return out;
    }
    fresh.written();
    if (stop.stop_requested()) {
        return failure(ErrorCode::cancelled, QStringLiteral("cancelled"));
    }
    const QString backup = freeNameBeside(request.archive, QStringLiteral("修改前"));
    if (backup.isEmpty() || !fresh.stamp()) {
        return failure(ErrorCode::io_error, QStringLiteral("替换不了原来的压缩包，它没有变。"));
    }
    // ReplaceFileW gives the target the replacement file's ID. Keep that identity through the
    // recycle operation, which can take long enough for the archive to change again.
    const FileStamp installed = *fresh.stamp();
    if (auto placed = putInPlace(request.archive, before, fresh.path(), backup, system); !placed) {
        if (fileStamp(request.archive) == before) {
            return std::unexpected(placed.error()); // all as it was; `fresh` goes
        }
        fresh.release();
        std::error_code ec;
        if (placed.error().code == ErrorCode::output_conflict &&
            fs::exists(toFsPath(fresh.path()), ec)) {
            placed.error().message += QStringLiteral("改好的那一份叫“%1”。")
                                          .arg(nameOf(fresh.path()))
                                          .toUtf8()
                                          .toStdString();
        }
        return std::unexpected(placed.error());
    }
    fresh.release();
    const QString place = putAway(backup, before, request.keepOldBeside, system, out);
    if (fileStamp(request.archive) == installed && !place.isEmpty() && fileStamp(place) == before) {
        out.undo = ChangeUndo{request.archive, installed, place, before};
    }
    return out;
}

} // namespace

struct WaitingArchive {
    WaitingArchive(QString archive_, const FileStamp &before_, QString path)
        : archive(std::move(archive_)), before(before_), fresh(std::move(path)) {}

    QString archive;
    FileStamp before;
    OwnFile fresh;
};

std::expected<ChangeOutcome, Error>
addToArchive(const ChangeRequest &request, const seedarc::experimental::ProgressCallback &progress,
             const std::stop_token &stop, const ChangeSystem &system) {
    using namespace seedarc::experimental;
    QStringList inputs;
    std::vector<fs::path> sources;
    for (const QString &input : request.inputs) {
        inputs += QDir::cleanPath(QDir::fromNativeSeparators(input));
        sources.push_back(toFsPath(inputs.last()));
        if (holds(inputs.last(), request.archive)) {
            return failure(ErrorCode::invalid_argument,
                           QStringLiteral("不能把压缩包自己，或者放着它的文件夹，加到它里面。"));
        }
    }
    if (inputs.isEmpty()) {
        return failure(ErrorCode::invalid_argument, QStringLiteral("没有选文件。"));
    }
    const fs::path archive = toFsPath(request.archive);
    const auto before = beginChange(request);
    if (!before) {
        return std::unexpected(before.error());
    }
    const auto adding = pathsToAdd(inputs, request.into, request.runtime.maxFiles, stop);
    if (!adding) {
        return std::unexpected(adding.error());
    }
    const auto listing = list_archive(archive);
    if (!listing) {
        return std::unexpected(listing.error());
    }
    ChangeOutcome out;
    std::vector<std::string> same;
    QStringList sameNames;
    {
        QHash<QString, const std::string *> held;
        for (const ListedFile &file : listing->files) {
            held.insert(key(fromArchivePath(file.path)), &file.path);
        }
        for (const QString &path : *adding) {
            if (const std::string *there = held.take(key(path))) {
                same.push_back(*there);
                sameNames += fromArchivePath(*there);
            }
        }
    }
    sameNames.sort();
    ChangeConfirmation confirmation{ChangeConfirmation::Kind::replace, *before,
                                    std::move(sameNames)};
    if ((!same.empty() || request.confirmed) && request.confirmed != confirmation) {
        out.confirmation = std::move(confirmation);
        return out;
    }
    const std::uint64_t copies = same.empty() ? 1 : 2;
    if (auto ok = checkSpace(request, system, copies * before->size); !ok) {
        return std::unexpected(ok.error());
    }

    PackOptions options;
    options.jobs = request.runtime.packJobs;
    options.memory_budget = request.runtime.memoryBudgetBytes;
    options.max_files = request.runtime.maxFiles;
    options.on_progress = progress;
    // The core stores the contents of a folder given alone; here it keeps its name.
    const QString into = inputs.size() == 1 && QFileInfo(inputs.first()).isDir()
                             ? joined(request.into, nameOf(inputs.first()))
                             : request.into;
    options.into = into.normalized(QString::NormalizationForm_C).toUtf8().toStdString();

    OwnFile fresh(newFileName(request));
    if (fresh.path().isEmpty()) {
        return failure(ErrorCode::output_conflict, QStringLiteral("找不到可用的临时文件名。"));
    }
    const bool replaceAll = !same.empty() && same.size() == listing->files.size();
    if (replaceAll && !listing->empty_directories.empty()) {
        return failure(ErrorCode::unsupported_feature,
                       QStringLiteral("包里的文件会全部换掉，只剩空文件夹，这种情况还做不了。"
                                      "请压缩成新的包。"));
    }
    if (!same.empty()) {
        // Removing the replaced entries can drop the original last generation.
        const auto description = describe_archive(archive);
        if (!description) {
            return std::unexpected(description.error());
        }
        options.recipe = description->generations.back().recipe;
    }
    if (replaceAll) {
        // Every file is replaced: a new archive, since one without files cannot be written.
        const auto packed = pack_tree(sources, toFsPath(fresh.path()), options, stop);
        if (!packed) {
            return std::unexpected(packed.error());
        }
        out.added = packed->files;
    } else {
        std::optional<OwnFile> without;
        if (!same.empty()) {
            without.emplace(freeNameBeside(request.archive, QStringLiteral("处理中")));
            if (without->path().isEmpty()) {
                return failure(ErrorCode::output_conflict,
                               QStringLiteral("找不到可用的临时文件名。"));
            }
            RemoveOptions removing;
            removing.jobs = request.runtime.packJobs;
            removing.memory_budget = request.runtime.memoryBudgetBytes;
            removing.on_progress = progress;
            const auto removed =
                remove_from_archive(archive, same, toFsPath(without->path()), removing, stop);
            if (!removed) {
                return std::unexpected(removed.error());
            }
            without->written();
            out.leftover = QString::fromUtf8(removed->leftover);
        }
        const auto appended = append_tree(without ? toFsPath(without->path()) : archive, sources,
                                          toFsPath(fresh.path()), options, stop);
        if (!appended) {
            return std::unexpected(appended.error());
        }
        out.added = appended->added.files;
    }
    out.replaced = same.size();
    return finishChange(request, *before, fresh, stop, system, std::move(out));
}

std::expected<ChangeOutcome, Error>
removeFromArchive(const ChangeRequest &request,
                  const seedarc::experimental::ProgressCallback &progress,
                  const std::stop_token &stop, const ChangeSystem &system) {
    using namespace seedarc::experimental;
    const auto before = beginChange(request);
    if (!before) {
        return std::unexpected(before.error());
    }
    const fs::path archive = toFsPath(request.archive);
    std::vector<std::string> paths;
    for (const QString &path : request.remove) {
        paths.push_back(path.toUtf8().toStdString());
    }
    OwnFile fresh(newFileName(request));
    if (fresh.path().isEmpty()) {
        return failure(ErrorCode::output_conflict, QStringLiteral("找不到可用的临时文件名。"));
    }
    auto plan = check_remove(archive, paths, toFsPath(fresh.path()), stop);
    if (!plan.ok()) {
        if (plan.issues.front().code == ErrorCode::invalid_argument &&
            leavesNothing(archive, paths)) {
            return failure(ErrorCode::invalid_argument,
                           QStringLiteral("这样包里就什么都不剩了，压缩包不能是空的。整个都不要的"
                                          "话，请直接删除压缩包文件。"));
        }
        return std::unexpected(Error{plan.issues.front().code, plan.issues.front().message});
    }
    // The new archive is hardly larger than the old one; rebuilding unpacks files beside it.
    const auto needed = before->size > UINT64_MAX - plan.staging_bytes
                            ? UINT64_MAX
                            : before->size + plan.staging_bytes;
    if (auto ok = checkSpace(request, system, needed); !ok) {
        return std::unexpected(ok.error());
    }
    ChangeOutcome out;
    ChangeConfirmation confirmation{ChangeConfirmation::Kind::remove, *before, request.remove};
    if (request.confirmed != confirmation) {
        out.confirmation = std::move(confirmation);
        out.plan = std::move(plan);
        return out;
    }
    RemoveOptions options;
    options.jobs = request.runtime.packJobs;
    options.memory_budget = request.runtime.memoryBudgetBytes;
    options.on_progress = progress;
    const auto removed = remove_from_archive(archive, paths, toFsPath(fresh.path()), options, stop);
    if (!removed) {
        return std::unexpected(removed.error());
    }
    out.removed = removed->removed_files;
    out.leftover = QString::fromUtf8(removed->leftover);
    return finishChange(request, *before, fresh, stop, system, std::move(out));
}

std::expected<ChangeOutcome, Error>
recompressArchive(const ChangeRequest &request, const seedarc::experimental::PackOptions &options,
                  const std::stop_token &stop, const ChangeSystem &system) {
    using namespace seedarc::experimental;
    if (const auto &waiting = request.waiting) {
        const auto now = fileStamp(waiting->fresh.path());
        if (waiting->archive != request.archive || !now || now != waiting->fresh.stamp()) {
            return failure(ErrorCode::output_conflict,
                           QStringLiteral("重新压缩好的那一份被别的程序动过，所以没有替换。原来的"
                                          "压缩包没有变。"));
        }
        ChangeOutcome out;
        out.newBytes = now->size;
        return finishChange(request, waiting->before, waiting->fresh, stop, system, std::move(out));
    }
    const auto before = beginChange(request);
    if (!before) {
        return std::unexpected(before.error());
    }
    const fs::path archive = toFsPath(request.archive);
    const auto description = describe_archive(archive);
    if (!description) {
        return std::unexpected(description.error());
    }
    // Everything is unpacked beside the archive before the new one is written.
    const std::uint64_t needed = description->expanded_bytes > UINT64_MAX - before->size
                                     ? UINT64_MAX
                                     : description->expanded_bytes + before->size;
    if (auto ok = checkSpace(request, system, needed); !ok) {
        return std::unexpected(ok.error());
    }
    const auto made =
        std::make_shared<WaitingArchive>(request.archive, *before, newFileName(request));
    if (made->fresh.path().isEmpty()) {
        return failure(ErrorCode::output_conflict, QStringLiteral("找不到可用的临时文件名。"));
    }
    const auto packed = consolidate_archive(archive, toFsPath(made->fresh.path()), options, stop);
    if (!packed) {
        return std::unexpected(packed.error());
    }
    ChangeOutcome out;
    out.leftover = QString::fromUtf8(packed->leftover);
    out.oldBytes = before->size;
    out.newBytes = packed->packed.archive_bytes;
    if (request.saveAs.isEmpty() && out.newBytes >= before->size) {
        made->fresh.written();
        out.waiting = made;
        return out;
    }
    return finishChange(request, *before, made->fresh, stop, system, std::move(out));
}

std::expected<ChangeOutcome, Error> undoChange(const ChangeUndo &undo, const ChangeSystem &system) {
    if (fileStamp(undo.archive) != undo.now) {
        return changedMeanwhile(undo.archive);
    }
    if (fileStamp(undo.old) != undo.oldStamp) {
        return failure(ErrorCode::io_error,
                       QStringLiteral("原来的压缩包已经不在回收站里，或者被改过，撤销不了。"));
    }
    const bool beside =
        QFileInfo(undo.old).absolutePath() == QFileInfo(undo.archive).absolutePath();
    QString old = undo.old;
    if (!beside) {
        old = freeNameBeside(undo.archive, QStringLiteral("修改前"));
        if (old.isEmpty() || !system.move(undo.old, old)) {
            return failure(ErrorCode::io_error,
                           QStringLiteral("没能把原来的压缩包从回收站拿出来。"));
        }
    }
    const QString backup = freeNameBeside(undo.archive, QStringLiteral("撤销前"));
    auto placed = backup.isEmpty()
                      ? std::expected<void, Error>(failure(
                            ErrorCode::output_conflict, QStringLiteral("找不到可用的临时文件名。")))
                      : putInPlace(undo.archive, undo.now, old, backup, system);
    if (!placed) {
        // Back to where it was, so that undoing can be tried again; not when it is what is left
        // under a name the message gives.
        if (!beside && fileStamp(undo.archive) && !system.move(old, undo.old) &&
            fileStamp(old) == undo.oldStamp) {
            placed.error().message +=
                QStringLiteral("原来的压缩包叫“%1”。").arg(nameOf(old)).toUtf8().toStdString();
        }
        return std::unexpected(placed.error());
    }
    // The bin's own note about a file "$Rxyz" is called "$Ixyz".
    if (const QFileInfo info(undo.old);
        !beside && info.fileName().startsWith(QStringLiteral("$R"))) {
        std::error_code ec;
        fs::remove(
            toFsPath(info.absolutePath() + QStringLiteral("/$I") + info.fileName().sliced(2)), ec);
    }
    ChangeOutcome out;
    putAway(backup, undo.now, false, system, out);
    return out;
}

// ---- Windows ------------------------------------------------------------------------------------

#ifdef _WIN32

namespace {

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

// Stops a deletion that would not go to the recycle bin, and notes where the file went.
class RecycleSink final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IFileOperationProgressSink> {
  public:
    QString place;

    IFACEMETHODIMP PreDeleteItem(DWORD flags, IShellItem *) override {
        return (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) != 0 ? S_OK : E_ABORT;
    }
    IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem *, HRESULT hr, IShellItem *created) override {
        PWSTR name = nullptr;
        if (SUCCEEDED(hr) && created != nullptr &&
            SUCCEEDED(created->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
            place = QDir::fromNativeSeparators(QString::fromWCharArray(name));
            CoTaskMemFree(name);
        }
        return S_OK;
    }
    IFACEMETHODIMP StartOperations() override { return S_OK; }
    IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    IFACEMETHODIMP PreRenameItem(DWORD, IShellItem *, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostRenameItem(DWORD, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override {
        return S_OK;
    }
    IFACEMETHODIMP PreMoveItem(DWORD, IShellItem *, IShellItem *, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostMoveItem(DWORD, IShellItem *, IShellItem *, LPCWSTR, HRESULT,
                                IShellItem *) override {
        return S_OK;
    }
    IFACEMETHODIMP PreCopyItem(DWORD, IShellItem *, IShellItem *, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostCopyItem(DWORD, IShellItem *, IShellItem *, LPCWSTR, HRESULT,
                                IShellItem *) override {
        return S_OK;
    }
    IFACEMETHODIMP PreNewItem(DWORD, IShellItem *, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostNewItem(DWORD, IShellItem *, LPCWSTR, LPCWSTR, DWORD, HRESULT,
                               IShellItem *) override {
        return S_OK;
    }
    IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
    IFACEMETHODIMP ResetTimer() override { return S_OK; }
    IFACEMETHODIMP PauseTimer() override { return S_OK; }
    IFACEMETHODIMP ResumeTimer() override { return S_OK; }
};

std::optional<QString> recycle(const QString &path) {
    const HRESULT apartment =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::optional<QString> place;
    {
        const std::wstring name = QDir::toNativeSeparators(path).toStdWString();
        ComPtr<IFileOperation> operation;
        ComPtr<IShellItem> item;
        const ComPtr<RecycleSink> sink = Make<RecycleSink>();
        if (sink &&
            SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL,
                                       IID_PPV_ARGS(&operation))) &&
            SUCCEEDED(operation->SetOperationFlags(FOF_ALLOWUNDO | FOF_NO_UI | FOFX_EARLYFAILURE |
                                                   FOFX_RECYCLEONDELETE)) &&
            SUCCEEDED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
            SUCCEEDED(operation->DeleteItem(item.Get(), sink.Get()))) {
            (void)operation->PerformOperations();
        }
        std::error_code ec;
        if (sink && !fs::exists(toFsPath(path), ec) && !ec) {
            place = sink->place; // empty: gone, but Windows did not say where to
        }
    }
    if (SUCCEEDED(apartment)) {
        CoUninitialize();
    }
    return place;
}

std::uint32_t replaceFile(const QString &target, const QString &fresh, const QString &backup) {
    return ReplaceFileW(toFsPath(target).c_str(), toFsPath(fresh).c_str(), toFsPath(backup).c_str(),
                        0, nullptr, nullptr) != FALSE
               ? 0
               : GetLastError();
}

std::optional<DWORD> number(const std::wstring &folder, const wchar_t *value) {
    DWORD data = 0;
    DWORD bytes = sizeof(data);
    if (RegGetValueW(HKEY_CURRENT_USER, folder.c_str(), value, RRF_RT_REG_DWORD, nullptr, &data,
                     &bytes) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return data;
}

} // namespace

std::optional<FileStamp> fileStamp(const QString &path) {
    const HANDLE file = CreateFileW(toFsPath(path).c_str(), FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    FILE_ID_INFO id{};
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    const bool read =
        GetFileInformationByHandleEx(file, FileIdInfo, &id, sizeof(id)) != FALSE &&
        GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof(basic)) != FALSE &&
        GetFileInformationByHandleEx(file, FileStandardInfo, &standard, sizeof(standard)) != FALSE;
    CloseHandle(file);
    if (!read || standard.Directory != FALSE) {
        return std::nullopt;
    }
    FileStamp stamp;
    stamp.volume = id.VolumeSerialNumber;
    static_assert(sizeof(id.FileId) == sizeof(stamp.id));
    std::memcpy(stamp.id.data(), &id.FileId, sizeof(stamp.id));
    stamp.size = static_cast<std::uint64_t>(standard.EndOfFile.QuadPart);
    stamp.modified = basic.LastWriteTime.QuadPart;
    return stamp;
}

const ChangeSystem &windowsChangeSystem() {
    static const ChangeSystem system{replaceFile,
                                     [](const QString &from, const QString &to) {
                                         return MoveFileExW(toFsPath(from).c_str(),
                                                            toFsPath(to).c_str(), 0) != FALSE;
                                     },
                                     recycle, recycleBinTakes, freeBytesIn};
    return system;
}

bool recycleBinTakes(const QString &path, std::uint64_t bytes) {
    const std::wstring name = QDir::toNativeSeparators(path).toStdWString();
    std::array<wchar_t, 512> root{};
    std::array<wchar_t, 64> volume{}; // \\?\Volume{...}\ in 50
    if (GetVolumePathNameW(name.c_str(), root.data(), static_cast<DWORD>(root.size())) == FALSE ||
        GetDriveTypeW(root.data()) != DRIVE_FIXED ||
        GetVolumeNameForVolumeMountPointW(root.data(), volume.data(),
                                          static_cast<DWORD>(volume.size())) == FALSE) {
        return false;
    }
    if (number(L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer",
               L"NoRecycleFiles")
            .value_or(0) != 0) {
        return false;
    }
    const std::wstring text = volume.data();
    const auto from = text.find(L'{');
    const auto to = text.find(L'}');
    if (from == std::wstring::npos || to == std::wstring::npos) {
        return false;
    }
    // What the recycle bin's properties are kept as; absent until they are first needed.
    const std::wstring own =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\BitBucket\\Volume\\" +
        text.substr(from, to - from + 1);
    if (number(own, L"NukeOnDelete").value_or(0) != 0) {
        return false;
    }
    const auto capacity = number(own, L"MaxCapacity"); // in MiB
    return !capacity || bytes >> 20 < *capacity;
}

#else

std::optional<FileStamp> fileStamp(const QString &) { return std::nullopt; }
const ChangeSystem &windowsChangeSystem() {
    static const ChangeSystem none{
        [](const QString &, const QString &, const QString &) { return std::uint32_t{1}; },
        [](const QString &, const QString &) { return false; },
        [](const QString &) { return std::optional<QString>(); }, recycleBinTakes, freeBytesIn};
    return none;
}
bool recycleBinTakes(const QString &, std::uint64_t) { return false; }

#endif

} // namespace seedarc::gui
