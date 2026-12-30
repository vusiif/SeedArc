// SPDX-License-Identifier: GPL-3.0-or-later
#include "shell_request.hpp"

#include "path_utils.hpp"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>
#include <QStringView>

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace seedarc::gui {

namespace {

constexpr qint64 kMaxListBytes = qint64{32} * 1024 * 1024;
constexpr qsizetype kMaxListPaths = 100'000;
constexpr qsizetype kMaxPathLength = 32'767; // Windows' own limit
constexpr int kMaxNameSuffix = 9'999;

ShellList refused(const QString &why) { return ShellList{{}, why}; }

bool isLink(const QFileInfo &info) { return info.isSymLink() || info.isJunction(); }

// The path cleaned up, or an empty string when it is not a plain absolute path.
QString cleanAbsolutePath(QString path) {
    if (path.size() > kMaxPathLength || std::ranges::any_of(path, [](QChar c) {
            return c.unicode() < 0x20 || c.unicode() == 0x7F;
        })) {
        return {};
    }
#ifdef _WIN32
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    // The long-path spelling of an ordinary path.
    if (path.startsWith(QStringLiteral("//?/UNC/"), Qt::CaseInsensitive)) {
        path = QStringLiteral("//") + path.sliced(8);
    } else if (path.startsWith(QStringLiteral("//?/"))) {
        path = path.sliced(4);
    }
    const bool drive = path.size() >= 3 && path[0].unicode() < 0x80 && path[0].isLetter() &&
                       path[1] == QLatin1Char(':') && path[2] == QLatin1Char('/');
    // Not \\.\ or a second \\?\ (devices).
    const bool share = path.size() >= 5 && path.startsWith(QStringLiteral("//")) &&
                       path[2] != QLatin1Char('.') && path[2] != QLatin1Char('?') &&
                       path[2] != QLatin1Char('/');
    // A further ':' would name an alternate data stream.
    if ((!drive && !share) || path.indexOf(QLatin1Char(':'), drive ? 2 : 0) >= 0) {
        return {};
    }
#else
    if (!path.startsWith(QLatin1Char('/'))) {
        return {};
    }
#endif
    return QDir::cleanPath(path);
}

bool pathTaken(const std::filesystem::path &path) {
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::symlink_status(path, ec));
}

// A drive or a network share: no name of its own, and nothing next to it to write to.
bool isRoot(const std::filesystem::path &path) {
    const std::filesystem::path below = path.relative_path();
#ifdef _WIN32
    // For \\srv\share, std::filesystem takes only \\srv as the root.
    if (path.root_name().native().starts_with(L"//")) {
        return !below.has_parent_path();
    }
#endif
    return below.empty();
}

struct Volume {
    QString set;
    bool first = false;
};

// Only RAR 5+ `.partN.rar` multi-volume naming is deduplicated here (ADR-0024); legacy `.rar` /
// `.r00` volume sets are intentionally excluded from Explorer selection collapsing.
std::optional<Volume> volumeOf(const QString &archive) {
    static const QRegularExpression pattern(QStringLiteral("^(.*)\\.part([0-9]{1,9})\\.rar$"),
                                            QRegularExpression::CaseInsensitiveOption |
                                                QRegularExpression::DotMatchesEverythingOption);
    const auto match = pattern.match(archive);
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    return Volume{match.captured(1).toLower(), match.captured(2).toInt() == 1};
}

} // namespace

std::optional<ShellAction> parseShellAction(const QString &name) {
    if (name == QStringLiteral("compress-quick")) {
        return ShellAction::CompressQuick;
    }
    if (name == QStringLiteral("compress-dialog")) {
        return ShellAction::CompressDialog;
    }
    if (name == QStringLiteral("extract-quick")) {
        return ShellAction::ExtractQuick;
    }
    if (name == QStringLiteral("extract-dialog")) {
        return ShellAction::ExtractDialog;
    }
    return std::nullopt;
}

QString shellListDirectory() { return QDir(QDir::tempPath()).filePath(QStringLiteral("SeedArc")); }

ShellList readShellList(const QString &listFile, const QString &directory) {
    const QFileInfo dirInfo(directory);
    const QFileInfo info(listFile);
    const QString allowed = dirInfo.canonicalFilePath();
    if (allowed.isEmpty() || !dirInfo.isDir() || isLink(dirInfo) || !info.isAbsolute() ||
        info.canonicalPath().compare(allowed, Qt::CaseInsensitive) != 0) {
        return refused(QStringLiteral("参数文件不在 SeedArc 的临时目录里。"));
    }
    if (isLink(info) || !info.isFile()) {
        return refused(QStringLiteral("参数文件不存在，或不是普通文件。"));
    }

    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return refused(QStringLiteral("无法读取参数文件：%1").arg(file.errorString()));
    }
    const QByteArray bytes = file.read(kMaxListBytes + 1);
    const bool readFailed = file.error() != QFileDevice::NoError;
    file.close();
    // Its only reader is this process; a leftover does no harm beyond the space it takes.
    file.remove();
    if (readFailed) {
        return refused(QStringLiteral("无法读取参数文件。"));
    }
    if (bytes.size() > kMaxListBytes) {
        return refused(QStringLiteral("选中的项目太多，参数文件超过了大小上限。"));
    }

    QStringDecoder decode(QStringDecoder::Utf8); // drops a BOM
    const QString text = decode(bytes);
    if (decode.hasError()) {
        return refused(QStringLiteral("参数文件不是有效的 UTF-8。"));
    }

    ShellList out;
    QSet<QString> seen;
    for (QStringView line : QStringView(text).split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }
        if (line.isEmpty()) {
            continue;
        }
        const QString path = cleanAbsolutePath(line.toString());
        if (path.isEmpty()) {
            return refused(QStringLiteral("参数文件里有无效的路径：%1").arg(line.left(200)));
        }
        if (seen.contains(path)) {
            continue;
        }
        if (out.paths.size() == kMaxListPaths) {
            return refused(QStringLiteral("一次最多处理 %1 个选中项。").arg(kMaxListPaths));
        }
        seen.insert(path);
        out.paths.push_back(path);
    }
    if (out.paths.isEmpty()) {
        return refused(QStringLiteral("没有选中任何文件或文件夹。"));
    }
    return out;
}

std::optional<OutputPlace> compressOutputPlace(const QStringList &paths) {
    if (paths.isEmpty() ||
        std::ranges::any_of(paths, [](const QString &path) { return isRoot(toFsPath(path)); })) {
        return std::nullopt;
    }
    const std::filesystem::path first = toFsPath(paths.front());
    const std::filesystem::path parent = first.parent_path();
    if (paths.size() == 1) {
        return OutputPlace{fromFsPath(parent), fromFsPath(first.filename())};
    }
    return OutputPlace{fromFsPath(parent), parent.has_relative_path()
                                               ? fromFsPath(parent.filename())
                                               : QStringLiteral("归档")};
}

OutputPlace extractOutputPlace(const QString &archivePath) {
    const std::filesystem::path path = toFsPath(archivePath);
    const QString name = fromFsPath(path.filename());
    QString stem = stripArchiveExtension(name);
    if (stem == name) {
        static const QRegularExpression rar(QStringLiteral("(\\.part[0-9]{1,9})?\\.rar$"),
                                            QRegularExpression::CaseInsensitiveOption);
        const auto match = rar.match(name);
        // Anything else that holds an archive: an image, a self-extractor.
        stem = match.hasMatch() ? name.left(match.capturedStart())
                                : QFileInfo(name).completeBaseName();
    }
    // Windows drops trailing dots and spaces from a name.
    while (stem.endsWith(QLatin1Char('.')) || stem.endsWith(QLatin1Char(' '))) {
        stem.chop(1);
    }
    if (stem.isEmpty()) {
        stem = QStringLiteral("解压");
    } else if (isWindowsReservedDeviceName(stem)) {
        stem.prepend(QLatin1Char('_'));
    }
    return OutputPlace{fromFsPath(path.parent_path()), stem};
}

QString freeOutputPath(const OutputPlace &place, const QString &extension) {
    const std::filesystem::path directory = toFsPath(place.directory);
    for (int i = 1; i <= kMaxNameSuffix; ++i) {
        // Not QString::arg on the stem: it may hold "%1" itself.
        const QString name = i == 1 ? place.stem + extension
                                    : place.stem + QStringLiteral(" (") + QString::number(i) +
                                          QLatin1Char(')') + extension;
        const std::filesystem::path candidate = directory / toFsPath(name);
        if (!pathTaken(candidate)) {
            return QDir::toNativeSeparators(fromFsPath(candidate));
        }
    }
    return {};
}

QStringList withoutFollowingVolumes(const QStringList &archives) {
    // Any volume opens the whole set: the first one if it is there, else the first in the list.
    QHash<QString, QString> chosen;
    for (const QString &archive : archives) {
        if (const auto volume = volumeOf(archive);
            volume && (volume->first || !chosen.contains(volume->set))) {
            chosen.insert(volume->set, archive);
        }
    }
    QStringList out;
    for (const QString &archive : archives) {
        const auto volume = volumeOf(archive);
        if (!volume || chosen.value(volume->set) == archive) {
            out.push_back(archive);
        }
    }
    return out;
}

} // namespace seedarc::gui
