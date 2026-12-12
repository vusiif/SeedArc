// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

#include <QMetaType>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace seedarc::gui {

enum class OperationKind : std::uint8_t {
    None,
    Pack,
    Extract,
    Verify,
    Inspect,
};

[[nodiscard]] std::filesystem::path toFsPath(const QString &path);
[[nodiscard]] QString fromFsPath(const std::filesystem::path &path);
[[nodiscard]] QString fromArchivePath(std::string_view archivePath);

[[nodiscard]] QString formatBytes(std::uint64_t bytes);
[[nodiscard]] QString formatBytesDetailed(std::uint64_t bytes);
[[nodiscard]] QString formatTimestampNs(std::int64_t nsSinceEpoch);
[[nodiscard]] QString formatSeedHex(std::uint32_t seed);

[[nodiscard]] QString tierDisplayName(std::string_view tierName);
[[nodiscard]] QString errorTitle(seedarc::ErrorCode code);
[[nodiscard]] QString progressPhaseText(seedarc::experimental::ProgressPhase phase,
                                        OperationKind kind);

[[nodiscard]] std::size_t defaultParallelJobs() noexcept;

} // namespace seedarc::gui

Q_DECLARE_METATYPE(seedarc::ErrorCode)
Q_DECLARE_METATYPE(seedarc::experimental::ProgressPhase)
Q_DECLARE_METATYPE(seedarc::gui::OperationKind)
