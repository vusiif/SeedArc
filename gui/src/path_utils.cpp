// SPDX-License-Identifier: GPL-3.0-or-later
#include "path_utils.hpp"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QLatin1StringView>
#include <QStringList>
#include <QTemporaryFile>
#include <QTimeZone>

#include <algorithm>
#include <array>
#include <limits>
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

QString formatTimestampNs(std::int64_t nsSinceEpoch, bool utc) {
    constexpr std::int64_t kNsPerSec = 1'000'000'000;
    std::int64_t secs = nsSinceEpoch / kNsPerSec;
    const std::int64_t rem = nsSinceEpoch % kNsPerSec;
    if (rem < 0) {
        secs -= 1;
    }
    const QDateTime dt = QDateTime::fromSecsSinceEpoch(
        static_cast<qint64>(secs), utc ? QTimeZone::utc() : QTimeZone::systemTimeZone());
    if (!dt.isValid()) {
        return QString::number(nsSinceEpoch);
    }
    return dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString formatSavedPercent(std::uint64_t compressedBytes, std::uint64_t originalBytes,
                           int decimals) {
    if (originalBytes == 0) {
        return QStringLiteral("—");
    }
    const double saved =
        (1.0 - static_cast<double>(compressedBytes) / static_cast<double>(originalBytes)) * 100.0;
    if (saved < 0.0) {
        return QStringLiteral("反增 %1%").arg(QString::number(-saved, 'f', decimals));
    }
    return QStringLiteral("%1%").arg(QString::number(saved, 'f', decimals));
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

QString tierLabel(std::string_view tierName) { return tierDisplayName(tierName); }

QString formatElapsedMs(qint64 elapsedMs) {
    const qint64 totalSeconds = elapsedMs > 0 ? (elapsedMs / 1000) : 0;
    const qint64 hours = totalSeconds / 3600;
    const qint64 minutes = (totalSeconds % 3600) / 60;
    const qint64 seconds = totalSeconds % 60;
    if (hours > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hours)
            .arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(seconds, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'));
}

std::optional<std::uint64_t> parseByteSize(const QString &text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return std::nullopt;
    }

    qsizetype pos = 0;
    const qsizetype len = trimmed.size();

    std::uint64_t whole = 0;
    qsizetype intDigits = 0;
    while (pos < len) {
        const char16_t ch = trimmed[pos].unicode();
        if (ch < u'0' || ch > u'9') {
            break;
        }
        const auto digit = static_cast<std::uint64_t>(ch - u'0');
        if (whole > (std::numeric_limits<std::uint64_t>::max() - digit) / 10ULL) {
            return std::nullopt;
        }
        whole = whole * 10ULL + digit;
        ++intDigits;
        ++pos;
    }
    if (intDigits == 0) {
        return std::nullopt;
    }

    bool hasFraction = false;
    std::uint64_t fracNum = 0;
    std::uint64_t fracDen = 1;
    if (pos < len && trimmed[pos] == QLatin1Char('.')) {
        hasFraction = true;
        ++pos;
        qsizetype fracDigits = 0;
        while (pos < len) {
            const char16_t ch = trimmed[pos].unicode();
            if (ch < u'0' || ch > u'9') {
                break;
            }
            // Keep up to 6 fractional digits: 10^6 * 1 TiB < 2^61 < UINT64_MAX.
            if (fracDen < 1'000'000ULL) {
                fracNum = fracNum * 10ULL + static_cast<std::uint64_t>(ch - u'0');
                fracDen *= 10ULL;
            }
            ++fracDigits;
            ++pos;
        }
        if (fracDigits == 0) {
            return std::nullopt;
        }
    }

    while (pos < len && trimmed[pos].isSpace()) {
        ++pos;
    }

    const QString suffix = trimmed.mid(pos).toLower();
    std::uint64_t multiplier = 1ULL;
    if (suffix.isEmpty() || suffix == QStringLiteral("b")) {
        multiplier = 1ULL;
    } else if (suffix == QStringLiteral("kib")) {
        multiplier = 1024ULL;
    } else if (suffix == QStringLiteral("mib")) {
        multiplier = 1024ULL * 1024ULL;
    } else if (suffix == QStringLiteral("gib")) {
        multiplier = 1024ULL * 1024ULL * 1024ULL;
    } else if (suffix == QStringLiteral("tib")) {
        multiplier = 1024ULL * 1024ULL * 1024ULL * 1024ULL;
    } else if (suffix == QStringLiteral("kb")) {
        multiplier = 1000ULL;
    } else if (suffix == QStringLiteral("mb")) {
        multiplier = 1000ULL * 1000ULL;
    } else if (suffix == QStringLiteral("gb")) {
        multiplier = 1000ULL * 1000ULL * 1000ULL;
    } else if (suffix == QStringLiteral("tb")) {
        multiplier = 1000ULL * 1000ULL * 1000ULL * 1000ULL;
    } else {
        return std::nullopt;
    }

    if (hasFraction && multiplier == 1ULL) {
        return std::nullopt;
    }

    if (whole > std::numeric_limits<std::uint64_t>::max() / multiplier) {
        return std::nullopt;
    }
    const std::uint64_t wholeBytes = whole * multiplier;
    const std::uint64_t fracBytes = hasFraction ? (fracNum * multiplier) / fracDen : 0ULL;
    if (wholeBytes > std::numeric_limits<std::uint64_t>::max() - fracBytes) {
        return std::nullopt;
    }
    return wholeBytes + fracBytes;
}

QString formatCompactByteLimit(std::uint64_t bytes) {
    if (bytes == 0) {
        return QStringLiteral("0 B");
    }

    constexpr std::uint64_t kKiB = 1024ULL;
    constexpr std::uint64_t kMiB = 1024ULL * kKiB;
    constexpr std::uint64_t kGiB = 1024ULL * kMiB;
    constexpr std::uint64_t kTiB = 1024ULL * kGiB;

    if (bytes % kTiB == 0) {
        return QStringLiteral("%1 TiB").arg(bytes / kTiB);
    }
    if (bytes % kGiB == 0) {
        return QStringLiteral("%1 GiB").arg(bytes / kGiB);
    }
    if (bytes % kMiB == 0) {
        return QStringLiteral("%1 MiB").arg(bytes / kMiB);
    }
    if (bytes % kKiB == 0) {
        return QStringLiteral("%1 KiB").arg(bytes / kKiB);
    }

    constexpr std::uint64_t kKB = 1000ULL;
    constexpr std::uint64_t kMB = 1000ULL * kKB;
    constexpr std::uint64_t kGB = 1000ULL * kMB;
    constexpr std::uint64_t kTB = 1000ULL * kGB;

    if (bytes % kTB == 0) {
        return QStringLiteral("%1 TB").arg(bytes / kTB);
    }
    if (bytes % kGB == 0) {
        return QStringLiteral("%1 GB").arg(bytes / kGB);
    }
    if (bytes % kMB == 0) {
        return QStringLiteral("%1 MB").arg(bytes / kMB);
    }
    if (bytes % kKB == 0) {
        return QStringLiteral("%1 KB").arg(bytes / kKB);
    }

    return QStringLiteral("%1 B").arg(bytes);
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

std::optional<QString> archiveProblem(seedarc::ErrorCode code, const QString &message, bool opening,
                                      bool withPassword) {
    if (!message.isEmpty() && message.front().unicode() > 0x7f) {
        return std::nullopt; // the interface's own; the core's messages are English
    }
    QString text;
    switch (code) {
    case seedarc::ErrorCode::malformed_archive:
    case seedarc::ErrorCode::integrity_error:
        text = opening ? QStringLiteral("这个文件不是压缩包，或者已经损坏。")
                       : QStringLiteral("压缩包没有通过检查，可能已经损坏，或者不完整。");
        break;
    case seedarc::ErrorCode::unsupported_feature:
        return QStringLiteral("这个压缩包的格式或压缩方法，SeedArc 还不支持。");
    default:
        return std::nullopt;
    }
    if (withPassword) {
        text += QStringLiteral("\n密码不对时也可能这样，可以再试一次。");
    }
    return text;
}

QString progressPhaseText(seedarc::experimental::ProgressPhase phase, OperationKind kind) {
    if (kind == OperationKind::CheckSplice) {
        return QStringLiteral("预检拼包…");
    }
    if (kind == OperationKind::CheckSplit) {
        return QStringLiteral("预检拆包…");
    }
    if (kind == OperationKind::CheckRemove) {
        return QStringLiteral("预检删除…");
    }
    if (kind == OperationKind::Detect) {
        return QStringLiteral("识别格式…");
    }
    switch (phase) {
    case seedarc::experimental::ProgressPhase::preparing:
        if (kind == OperationKind::Append) {
            return QStringLiteral("准备追加…");
        }
        if (kind == OperationKind::Consolidate) {
            return QStringLiteral("准备重压…");
        }
        if (kind == OperationKind::Remove) {
            return QStringLiteral("准备重建受影响代…");
        }
        return QStringLiteral("准备中…");
    case seedarc::experimental::ProgressPhase::encoding:
        if (kind == OperationKind::Append) {
            return QStringLiteral("追加压缩中…");
        }
        if (kind == OperationKind::Consolidate) {
            return QStringLiteral("重压中…");
        }
        if (kind == OperationKind::Remove) {
            return QStringLiteral("重建受影响代…");
        }
        return QStringLiteral("压缩中…");
    case seedarc::experimental::ProgressPhase::decoding:
        if (kind == OperationKind::Verify) {
            return QStringLiteral("校验中…");
        }
        if (kind == OperationKind::Splice || kind == OperationKind::Split) {
            return QStringLiteral("校验并复制帧…");
        }
        if (kind == OperationKind::Remove) {
            return QStringLiteral("校验并提取保留帧…");
        }
        if (kind == OperationKind::Inspect) {
            return QStringLiteral("读取归档…");
        }
        return QStringLiteral("解压中…");
    case seedarc::experimental::ProgressPhase::checking:
        if (kind == OperationKind::Append) {
            return QStringLiteral("检查新归档…");
        }
        if (kind == OperationKind::Consolidate) {
            return QStringLiteral("检查重压归档…");
        }
        if (kind == OperationKind::Splice) {
            return QStringLiteral("检查拼包归档…");
        }
        if (kind == OperationKind::Split) {
            return QStringLiteral("检查拆包归档…");
        }
        if (kind == OperationKind::Remove) {
            return QStringLiteral("检查删除后归档…");
        }
        return QStringLiteral("检查中…");
    }
    return QStringLiteral("处理中…");
}

QString formatRecipeFeatures(std::string_view canonicalRecipe) {
    if (canonicalRecipe.empty()) {
        return {};
    }
    QStringList tags;
    const bool hasStore = canonicalRecipe.ends_with("/store");
    const std::string_view withoutStore =
        hasStore ? canonicalRecipe.substr(0, canonicalRecipe.size() - 6) : canonicalRecipe;
    const bool hasX86 = withoutStore.ends_with("/x86");
    if (hasStore) {
        tags.append(QStringLiteral("已压缩直存 (rev 6)"));
    } else if (hasX86) {
        tags.append(QStringLiteral("全量试压 (rev 5)"));
    } else {
        tags.append(QStringLiteral("标准固实 (rev 4)"));
    }
    if (hasX86) {
        tags.append(QStringLiteral("x86 过滤"));
    }
    if (canonicalRecipe.find("/dedup") != std::string_view::npos) {
        tags.append(QStringLiteral("整文件去重"));
    }
    return tags.join(QStringLiteral(" · "));
}

QString suggestedRemoveOutputPath(const QString &archivePath) {
    const QFileInfo fi(archivePath);
    const QString dir = fi.absolutePath();
    const QString stem =
        fi.completeBaseName().isEmpty() ? QStringLiteral("archive") : fi.completeBaseName();
    const QString suffix = fi.suffix().isEmpty() ? QStringLiteral("sarc") : fi.suffix();
    return QDir::toNativeSeparators(
        QDir(dir).filePath(QStringLiteral("%1-removed.%2").arg(stem, suffix)));
}

std::size_t defaultParallelJobs() noexcept {
    const auto hw = static_cast<std::size_t>(std::thread::hardware_concurrency());
    return std::clamp<std::size_t>(hw, 1, 8);
}

bool isValidNewFileName(const QString &name) {
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")) {
        return false;
    }
    if (name.endsWith(QLatin1Char('.')) || name.back().isSpace()) {
        return false;
    }
    for (const QChar ch : name) {
        const char16_t u = ch.unicode();
        if (u < 0x20U || u == u'<' || u == u'>' || u == u':' || u == u'"' || u == u'/' ||
            u == u'\\' || u == u'|' || u == u'?' || u == u'*') {
            return false;
        }
    }
    if (isWindowsReservedDeviceName(name)) {
        return false;
    }
    return true;
}

bool refusesNewFiles(const QString &directory) {
    QTemporaryFile probe(QDir(directory).filePath(QStringLiteral(".seedarc-probe-XXXXXX")));
    return !probe.open();
}

bool isWindowsReservedDeviceName(const QString &name) {
    const qsizetype dotPos = name.indexOf(QLatin1Char('.'));
    const QString stem = (dotPos >= 0 ? name.left(dotPos) : name).trimmed().toUpper();
    static constexpr std::array<QLatin1StringView, 22> kReserved{
        QLatin1StringView("CON"),  QLatin1StringView("PRN"),  QLatin1StringView("AUX"),
        QLatin1StringView("NUL"),  QLatin1StringView("COM1"), QLatin1StringView("COM2"),
        QLatin1StringView("COM3"), QLatin1StringView("COM4"), QLatin1StringView("COM5"),
        QLatin1StringView("COM6"), QLatin1StringView("COM7"), QLatin1StringView("COM8"),
        QLatin1StringView("COM9"), QLatin1StringView("LPT1"), QLatin1StringView("LPT2"),
        QLatin1StringView("LPT3"), QLatin1StringView("LPT4"), QLatin1StringView("LPT5"),
        QLatin1StringView("LPT6"), QLatin1StringView("LPT7"), QLatin1StringView("LPT8"),
        QLatin1StringView("LPT9"),
    };
    for (const QLatin1StringView reserved : kReserved) {
        if (stem == reserved) {
            return true;
        }
    }
    return false;
}

QString stripArchiveExtension(const QString &name) {
    // Longest first (".tar.gz" before ".gz").
    static constexpr std::array<const char *, 17> kArchiveExtensions{
        ".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tgz", ".tbz2", ".tbz", ".txz", ".tzst",
        ".sarc",   ".zip",     ".7z",     ".tar",     ".gz",  ".bz2",  ".xz",  ".zst"};
    for (const char *extension : kArchiveExtensions) {
        const QLatin1StringView ext(extension);
        if (name.size() > ext.size() && name.endsWith(ext, Qt::CaseInsensitive)) {
            return name.chopped(ext.size());
        }
    }
    return name;
}

bool hasArchiveName(const QString &name) {
    return stripArchiveExtension(name) != name ||
           name.endsWith(QStringLiteral(".rar"), Qt::CaseInsensitive);
}

QString withArchiveExtension(QString path,
                             const std::optional<seedarc::experimental::ForeignLayers> &format) {
    path = path.trimmed();
    if (path.isEmpty()) {
        return path;
    }
    if (format) {
        if (seedarc::experimental::foreign_format_for_name(toFsPath(path)) == format) {
            return path; // .tgz stays .tgz
        }
    } else if (path.endsWith(QStringLiteral(".sarc"), Qt::CaseInsensitive)) {
        return path;
    }
    return stripArchiveExtension(path) + QLatin1Char('.') +
           (format ? QString::fromStdString(seedarc::experimental::foreign_format_label(*format))
                   : QStringLiteral("sarc"));
}

} // namespace seedarc::gui
