// SPDX-License-Identifier: GPL-3.0-or-later
#include "path_utils.hpp"

#include <QByteArray>
#include <QDateTime>
#include <QTimeZone>

#include <algorithm>
#include <array>
#include <string>
#include <thread>

namespace seedarc::gui {

std::filesystem::path toFsPath(const QString &path) {
#ifdef _WIN32
    return std::filesystem::path(path.toStdWString());
#else
    const QByteArray utf8 = path.toUtf8();
    const std::u8string u8(reinterpret_cast<const char8_t *>(utf8.constData()),
                           static_cast<std::size_t>(utf8.size()));
    return std::filesystem::path(u8);
#endif
}

QString fromFsPath(const std::filesystem::path &path) {
#ifdef _WIN32
    return QString::fromStdWString(path.wstring());
#else
    const std::u8string u8 = path.u8string();
    return QString::fromUtf8(reinterpret_cast<const char *>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
#endif
}

QString fromArchivePath(std::string_view archivePath) {
    if (archivePath.empty()) {
        return {};
    }
    return QString::fromUtf8(archivePath.data(), static_cast<qsizetype>(archivePath.size()));
}

QString formatBytes(std::uint64_t bytes) {
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    static constexpr std::array<const char *, 5> kUnits{"B", "KiB", "MiB", "GiB", "TiB"};
    auto value = static_cast<double>(bytes);
    std::size_t unitIndex = 0;
    while (value >= 1024.0 && unitIndex + 1 < kUnits.size()) {
        value /= 1024.0;
        ++unitIndex;
    }
    return QStringLiteral("%1 %2").arg(QString::number(value, 'f', 2),
                                       QString::fromLatin1(kUnits[unitIndex]));
}

QString formatBytesDetailed(std::uint64_t bytes) {
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    return QStringLiteral("%1 (%2 B)").arg(formatBytes(bytes)).arg(bytes);
}

QString formatTimestampNs(std::int64_t nsSinceEpoch) {
    constexpr std::int64_t kNsPerSec = 1'000'000'000;
    std::int64_t secs = nsSinceEpoch / kNsPerSec;
    const std::int64_t rem = nsSinceEpoch % kNsPerSec;
    if (rem < 0) {
        secs -= 1;
    }
    const QDateTime dt = QDateTime::fromSecsSinceEpoch(static_cast<qint64>(secs), QTimeZone::utc());
    if (!dt.isValid()) {
        return QString::number(nsSinceEpoch);
    }
    return dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString formatSeedHex(std::uint32_t seed) {
    return QStringLiteral("0x%1").arg(seed, 8, 16, QLatin1Char('0'));
}

QString tierDisplayName(std::string_view tierName) {
    if (tierName == "smallest") {
        return QStringLiteral("极限压缩 (smallest)");
    }
    if (tierName == "smaller") {
        return QStringLiteral("高压缩 (smaller)");
    }
    if (tierName == "medium") {
        return QStringLiteral("均衡 (medium)");
    }
    if (tierName == "faster") {
        return QStringLiteral("较快 (faster)");
    }
    if (tierName == "fastest") {
        return QStringLiteral("极速 (fastest)");
    }
    return fromArchivePath(tierName);
}

QString errorTitle(seedarc::ErrorCode code) {
    switch (code) {
    case seedarc::ErrorCode::invalid_argument:
        return QStringLiteral("参数无效");
    case seedarc::ErrorCode::arithmetic_overflow:
        return QStringLiteral("数值溢出");
    case seedarc::ErrorCode::not_implemented:
        return QStringLiteral("功能未实现");
    case seedarc::ErrorCode::malformed_archive:
        return QStringLiteral("归档格式损坏或无效");
    case seedarc::ErrorCode::unsupported_feature:
        return QStringLiteral("不支持的归档特性");
    case seedarc::ErrorCode::resource_limit:
        return QStringLiteral("超出资源限制");
    case seedarc::ErrorCode::unsafe_path:
        return QStringLiteral("不安全的路径");
    case seedarc::ErrorCode::io_error:
        return QStringLiteral("文件读写错误");
    case seedarc::ErrorCode::output_conflict:
        return QStringLiteral("输出路径已存在或冲突");
    case seedarc::ErrorCode::integrity_error:
        return QStringLiteral("数据完整性校验失败");
    case seedarc::ErrorCode::cancelled:
        return QStringLiteral("操作已取消");
    }
    return QStringLiteral("未知错误");
}

QString progressPhaseText(seedarc::experimental::ProgressPhase phase, OperationKind kind) {
    switch (phase) {
    case seedarc::experimental::ProgressPhase::preparing:
        return QStringLiteral("准备中…");
    case seedarc::experimental::ProgressPhase::encoding:
        return QStringLiteral("压缩中…");
    case seedarc::experimental::ProgressPhase::decoding:
        if (kind == OperationKind::Verify) {
            return QStringLiteral("校验中…");
        }
        return QStringLiteral("解压中…");
    case seedarc::experimental::ProgressPhase::checking:
        return QStringLiteral("检查中…");
    }
    return QStringLiteral("处理中…");
}

std::size_t defaultParallelJobs() noexcept {
    const auto hw = static_cast<std::size_t>(std::thread::hardware_concurrency());
    return std::clamp<std::size_t>(hw, 1, 8);
}

} // namespace seedarc::gui
