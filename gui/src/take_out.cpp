// SPDX-License-Identifier: GPL-3.0-or-later
#include "take_out.hpp"

#include "path_utils.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"

#include <QFileInfo>
#include <QStorageInfo>

#include <algorithm>
#include <charconv>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace seedarc::gui {

namespace {

namespace fs = std::filesystem;

constexpr std::uint64_t kSpaceReserve = std::uint64_t{64} << 20;

std::vector<std::string> archivePaths(const QStringList &paths) {
    std::vector<std::string> out;
    for (const QString &path : paths) {
        out.push_back(path.toUtf8().toStdString());
    }
    return out;
}

#ifdef _WIN32
constexpr const wchar_t *kMarkStream = L":Zone.Identifier";

class Handle {
  public:
    explicit Handle(HANDLE h) : h_(h) {}
    ~Handle() {
        if (valid()) {
            CloseHandle(h_);
        }
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    [[nodiscard]] bool valid() const { return h_ != INVALID_HANDLE_VALUE; }
    [[nodiscard]] HANDLE get() const { return h_; }

  private:
    HANDLE h_;
};

// What the archive's mark of the web says: empty when it has none, the plain internet mark when it
// cannot be read (as extraction of other programs' archives has it).
std::string markOf(const fs::path &archive) {
    constexpr std::string_view internet = "[ZoneTransfer]\r\nZoneId=3\r\n";
    const Handle in(CreateFileW((archive.native() + kMarkStream).c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!in.valid()) {
        const DWORD error = GetLastError();
        // No mark, or a file system without named streams.
        const bool none = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ||
                          error == ERROR_INVALID_NAME;
        return std::string{none ? std::string_view{} : internet};
    }
    std::string mark(seedarc::experimental::max_zone_identifier_bytes + 1, '\0');
    DWORD got = 0;
    const bool read =
        ReadFile(in.get(), mark.data(), static_cast<DWORD>(mark.size()), &got, nullptr) != 0;
    mark.resize(got);
    if (!read || got == 0 || got > seedarc::experimental::max_zone_identifier_bytes) {
        return std::string{internet};
    }
    return mark;
}
#endif

void describe(Taken &taken, const seedarc::Error &error, bool withPassword) {
    const QString message = QString::fromStdString(error.message);
    if (const auto plain = archiveProblem(error.code, message, false, withPassword)) {
        taken.problem = *plain;
    } else {
        taken.problem = errorTitle(error.code) + QStringLiteral("。");
    }
    taken.details = message; // the core's, in English
}

QString overOwnLimit() { return QStringLiteral("解出来会超过设置里的“一次最多解压出多少”。"); }

// From an archive of another program: the core passes the mark of the web on itself.
Taken takeOutForeign(const TakeRequest &request, const QString &directory,
                     const std::stop_token &stop,
                     const std::function<void(std::uint64_t, std::uint64_t)> &progress) {
    using namespace seedarc::experimental;
    // Not every format tells the size beforehand, so a limit takes the place of a question. Cap
    // it by the free space, the user's output limit, and the same expansion rule as for .sarc.
    std::error_code ec;
    const auto archiveBytes = fs::file_size(toFsPath(request.archive), ec);
    std::uint64_t limit = expansion_warn_min_bytes;
    if (!ec) {
        limit = std::max(limit, archiveBytes > UINT64_MAX / expansion_warn_ratio
                                    ? UINT64_MAX
                                    : archiveBytes * expansion_warn_ratio);
    }
    const QStorageInfo disk(QFileInfo(directory).path());
    if (disk.isValid() && disk.bytesAvailable() >= 0) {
        const auto room = static_cast<std::uint64_t>(disk.bytesAvailable());
        limit = std::min(limit, room > kSpaceReserve ? room - kSpaceReserve : 0);
    }
    ForeignExtractOptions options;
    options.paths = archivePaths(request.paths);
    options.limits.max_output_bytes =
        std::min(limit, request.runtime.maxOutputBytes.value_or(limit));
    options.name_encoding = request.nameEncoding;
    if (request.password) {
        options.password = request.password->toUtf8().toStdString();
    }
    options.on_progress = [&progress](const Progress &p) { progress(p.done, p.total); };
    const auto done =
        extract_foreign_archive(toFsPath(request.archive), toFsPath(directory), options, stop);
    if (options.password) {
        std::ranges::fill(*options.password, '\0');
    }
    Taken taken;
    if (!done) {
        const QString message = QString::fromStdString(done.error().message);
        if (message == QLatin1StringView(foreign_password_needed) ||
            message == QLatin1StringView(foreign_wrong_password)) {
            taken.problem = message;
        } else {
            describe(taken, done.error(), request.password.has_value());
            const bool outputLimitHit =
                done.error().code == seedarc::ErrorCode::resource_limit &&
                message.startsWith(QStringLiteral("extraction would write more than "));
            if (outputLimitHit && request.runtime.maxOutputBytes &&
                *request.runtime.maxOutputBytes < limit) {
                taken.problem = overOwnLimit();
                taken.details = message;
            } else if (outputLimitHit) {
                taken.problem += QStringLiteral("\n确定需要时请用“解压”。");
                taken.details = message;
            }
        }
        return taken;
    }
    taken.bytes = done->bytes;
    return taken;
}

Taken takeOutOwn(const TakeRequest &request, const QString &directory, std::stop_source &stop,
                 const std::function<void(std::uint64_t, std::uint64_t)> &progress) {
    using namespace seedarc::experimental;
    const RuntimeConfig &runtime = request.runtime;
    const std::vector<std::string> paths = archivePaths(request.paths);
    QString refused;
    ExtractOptions options;
    options.decode_jobs = runtime.extractJobs.value_or(defaultParallelJobs());
    options.write_jobs = 1;
    options.memory_budget = runtime.memoryBudgetBytes;
    options.max_output_bytes = runtime.maxOutputBytes;
    bool planned = false; // the user's limit is checked before
    options.on_plan = [&](std::uint64_t output, std::uint64_t archiveBytes) {
        planned = true;
        const QStorageInfo disk(QFileInfo(directory).path());
        if (expansion_is_suspicious(output, archiveBytes)) {
            refused = QStringLiteral("解出来有 %1，比压缩包大得多。确定需要时请用“解压”。")
                          .arg(formatBytes(output));
        } else if (disk.isValid() && disk.bytesAvailable() >= 0 &&
                   static_cast<std::uint64_t>(disk.bytesAvailable()) < kSpaceReserve + output) {
            refused =
                QStringLiteral("放临时文件的磁盘空间不够，需要 %1。").arg(formatBytes(output));
        }
        if (!refused.isEmpty()) {
            stop.request_stop();
        }
    };
    options.on_progress = [&progress](const Progress &p) { progress(p.done, p.total); };
    const fs::path target = toFsPath(directory);
    const auto done =
        extract_archive(toFsPath(request.archive), target, paths, options, stop.get_token());
    Taken taken;
    if (!done) {
        if (!planned && runtime.maxOutputBytes &&
            done.error().code == seedarc::ErrorCode::resource_limit) {
            taken.problem = overOwnLimit();
            taken.details = QString::fromStdString(done.error().message);
        } else if (refused.isEmpty()) {
            describe(taken, done.error(), false);
        } else {
            taken.problem = refused;
        }
        return taken;
    }
    taken.bytes = done->bytes;
    return taken;
}

} // namespace

Taken takeOut(const TakeRequest &request, const QString &directory, std::stop_source &stop,
              const std::function<void(std::uint64_t, std::uint64_t)> &progress) {
    return request.foreign ? takeOutForeign(request, directory, stop.get_token(), progress)
                           : takeOutOwn(request, directory, stop, progress);
}

bool removeTree(const QString &path) {
    std::error_code ec;
    fs::remove_all(toFsPath(path), ec);
    return !ec;
}

#ifdef _WIN32
bool passOnMark(const fs::path &archive, const fs::path &file) {
    const std::string mark = markOf(archive);
    if (mark.empty()) {
        return true;
    }
    const Handle out(CreateFileW((file.native() + kMarkStream).c_str(), GENERIC_WRITE, 0, nullptr,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    DWORD put = 0;
    return out.valid() &&
           WriteFile(out.get(), mark.data(), static_cast<DWORD>(mark.size()), &put, nullptr) != 0 &&
           put == mark.size();
}

std::optional<std::uint32_t> markedZone(const QString &archive) {
    constexpr std::string_view key = "ZoneId=";
    constexpr std::uint32_t internet = 3;
    const std::string mark = markOf(toFsPath(archive));
    if (mark.empty()) {
        return std::nullopt;
    }
    std::uint32_t zone = internet;
    if (const auto at = mark.find(key); at != std::string::npos) {
        const char *first = mark.data() + at + key.size();
        if (std::from_chars(first, mark.data() + mark.size(), zone).ec != std::errc{}) {
            zone = internet;
        }
    }
    return zone;
}
#else
bool passOnMark(const fs::path &, const fs::path &) { return true; }
std::optional<std::uint32_t> markedZone(const QString &) { return std::nullopt; }
#endif

void wipePassword(std::optional<QString> &password) {
    if (password) {
        password->fill(QChar(u'\0'));
        password.reset();
    }
}

} // namespace seedarc::gui
