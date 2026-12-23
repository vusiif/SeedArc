// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "seedarc/error.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/solid_archive.hpp"

#include <QMetaType>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace seedarc::gui {

enum class OperationKind : std::uint8_t {
    None,
    Pack,
    Extract,
    Verify,
    Inspect,
    Describe,
    Append,
    Consolidate,
    CheckSplice,
    Splice,
    CheckSplit,
    Split,
    CheckRemove,
    Remove,
    Detect,
};

[[nodiscard]] std::filesystem::path toFsPath(const QString &path);
[[nodiscard]] QString fromFsPath(const std::filesystem::path &path);
[[nodiscard]] QString fromArchivePath(std::string_view archivePath);

[[nodiscard]] QString formatBytes(std::uint64_t bytes);
[[nodiscard]] QString formatBytesDetailed(std::uint64_t bytes);
// UTC by default; pass utc = false for the system's local time zone.
[[nodiscard]] QString formatTimestampNs(std::int64_t nsSinceEpoch, bool utc = true);
// The share of the original size saved ("96.1%"); "反增 2.0%" when the archive is larger.
[[nodiscard]] QString formatSavedPercent(std::uint64_t compressedBytes, std::uint64_t originalBytes,
                                         int decimals = 1);
[[nodiscard]] QString formatSeedHex(std::uint32_t seed);

[[nodiscard]] QString tierDisplayName(std::string_view tierName);
// Same text as tierDisplayName: one name per tier everywhere in the GUI.
[[nodiscard]] QString tierLabel(std::string_view tierName);
[[nodiscard]] QString formatElapsedMs(qint64 elapsedMs);
[[nodiscard]] std::optional<std::uint64_t> parseByteSize(const QString &text);
[[nodiscard]] QString formatCompactByteLimit(std::uint64_t bytes);
[[nodiscard]] QString errorTitle(seedarc::ErrorCode code);
// What is wrong with an archive in plain words, for errors that say it is damaged or not one that
// can be read; the core's own message then goes under "details". nullopt: another kind of error,
// or a message that is in plain words already.
[[nodiscard]] std::optional<QString> archiveProblem(seedarc::ErrorCode code, const QString &message,
                                                    bool opening, bool withPassword);
[[nodiscard]] QString progressPhaseText(seedarc::experimental::ProgressPhase phase,
                                        OperationKind kind);
[[nodiscard]] QString formatRecipeFeatures(std::string_view canonicalRecipe);
[[nodiscard]] QString suggestedRemoveOutputPath(const QString &archivePath);

// Whether Windows reserves `name` for a device ("con", "NUL.txt").
[[nodiscard]] bool isWindowsReservedDeviceName(const QString &name);
// Whether Windows can make a file or folder of exactly that name.
[[nodiscard]] bool isValidNewFileName(const QString &name);
// After an I/O error: whether `directory` takes no new file, which the core's message (an OS error
// number) does not say plainly.
[[nodiscard]] bool refusesNewFiles(const QString &directory);
// `name` without its archive extension (".sarc", ".zip", ".tar.gz" as one ...); unchanged when it
// has none or is nothing else. RAR, which is never written, is not among them.
[[nodiscard]] QString stripArchiveExtension(const QString &name);
// The name says it is an archive this program reads.
[[nodiscard]] bool hasArchiveName(const QString &name);
// `path` with the extension of `format` (nullopt: .sarc) in place of another archive extension.
[[nodiscard]] QString
withArchiveExtension(QString path,
                     const std::optional<seedarc::experimental::ForeignLayers> &format);

[[nodiscard]] std::size_t defaultParallelJobs() noexcept;

} // namespace seedarc::gui

Q_DECLARE_METATYPE(seedarc::ErrorCode)
Q_DECLARE_METATYPE(seedarc::experimental::ProgressPhase)
Q_DECLARE_METATYPE(seedarc::gui::OperationKind)
