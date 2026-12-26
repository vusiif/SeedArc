// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Changing an archive in place (ADR-0025). The core only ever writes new archives; here the new
// one takes the place of the old, which goes to the recycle bin or stays beside it. At every
// moment the old contents are complete under some name, and errors say which. Runs on the
// caller's thread.

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"
#include "settings_store.hpp"

#include <QString>
#include <QStringList>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>

namespace seedarc::gui {

// Tells whether a file is still the one it was.
struct FileStamp {
    std::uint64_t volume = 0;
    std::array<std::byte, 16> id{};
    std::uint64_t size = 0;
    std::int64_t modified = 0;

    bool operator==(const FileStamp &) const = default;
};
[[nodiscard]] std::optional<FileStamp> fileStamp(const QString &path);

// A new archive that was written and has not taken the place of the old one; its file goes with
// the last reference to it.
struct WaitingArchive;

struct ChangeConfirmation {
    enum class Kind { replace, remove };
    Kind kind;
    FileStamp archive;
    QStringList paths; // sorted same-name files or the selected paths to remove

    bool operator==(const ChangeConfirmation &) const = default;
};

struct ChangeRequest {
    QString archive;
    QStringList inputs; // files and folders, each stored under its own name
    QString into;       // the archive's folder they go to; empty: the top
    // Instead of adding: paths of the archive to remove, a folder with everything in it.
    QStringList remove;
    // The confirmation returned by preflight, if the user accepted it.
    std::optional<ChangeConfirmation> confirmed;
    // Instead of adding: everything compressed again, as one generation (section 7).
    struct Recompression {
        bool keepRecipe = true; // the last generation's; else `compression`
        CompressionConfig compression;
    };
    std::optional<Recompression> recompress;
    // What ChangeOutcome::waiting held, to be put in place after all.
    std::shared_ptr<WaitingArchive> waiting;
    bool keepOldBeside = false; // instead of the recycle bin
    QString saveAs;             // write this new archive and leave the old one alone
    RuntimeConfig runtime;
};

// What it takes to go back, as long as neither file is touched.
struct ChangeUndo {
    QString archive;
    FileStamp now;
    QString old;
    FileStamp oldStamp;
};

struct ChangeOutcome {
    std::optional<ChangeConfirmation> confirmation; // preflight only; nothing was changed
    std::uint64_t added = 0;
    std::uint64_t replaced = 0;
    std::uint64_t removed = 0;
    std::optional<seedarc::experimental::RemovePlan> plan; // nothing was removed yet
    QString leftover; // a temporary folder that could not be removed, in the core's words
    std::uint64_t oldBytes = 0;
    std::uint64_t newBytes = 0; // after recompressing
    // Recompressing made it no smaller: nothing was replaced yet.
    std::shared_ptr<WaitingArchive> waiting;
    QString leftBeside; // the archive that was replaced, when it is not in the recycle bin
    std::optional<ChangeUndo> undo;
};

// The steps that can fail halfway, so that tests can make them fail.
struct ChangeSystem {
    // Puts `fresh` in the place of `target`, which becomes `backup`. 0, or a Windows error code.
    std::function<std::uint32_t(const QString &target, const QString &fresh, const QString &backup)>
        replace;
    std::function<bool(const QString &from, const QString &to)> move; // never replaces anything
    // Where the file is in the recycle bin; nothing when it is still where it was.
    std::function<std::optional<QString>(const QString &path)> recycle;
    // Whether recycle() is likely to work for a file of this size.
    std::function<bool(const QString &path, std::uint64_t bytes)> recycles;
    // Free space for files in that folder; nothing when unknown.
    std::function<std::optional<std::uint64_t>(const QString &folder)> freeBytes;
};
[[nodiscard]] const ChangeSystem &windowsChangeSystem();

[[nodiscard]] std::expected<ChangeOutcome, seedarc::Error>
addToArchive(const ChangeRequest &request, const seedarc::experimental::ProgressCallback &progress,
             const std::stop_token &stop, const ChangeSystem &system = windowsChangeSystem());

[[nodiscard]] std::expected<ChangeOutcome, seedarc::Error>
removeFromArchive(const ChangeRequest &request,
                  const seedarc::experimental::ProgressCallback &progress,
                  const std::stop_token &stop, const ChangeSystem &system = windowsChangeSystem());

// `options`: how to compress; an empty recipe keeps the archive's own.
[[nodiscard]] std::expected<ChangeOutcome, seedarc::Error>
recompressArchive(const ChangeRequest &request, const seedarc::experimental::PackOptions &options,
                  const std::stop_token &stop, const ChangeSystem &system = windowsChangeSystem());

// The archive as it was before; the changed one goes to the recycle bin or stays beside it.
[[nodiscard]] std::expected<ChangeOutcome, seedarc::Error>
undoChange(const ChangeUndo &undo, const ChangeSystem &system = windowsChangeSystem());

// Whether the recycle bin is likely to take a file of this size from there: Windows tells for
// certain only when it is moved, and then nothing is deleted either.
[[nodiscard]] bool recycleBinTakes(const QString &path, std::uint64_t bytes);

} // namespace seedarc::gui
