// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Takes single files out of the open archive into a temporary directory of this process, to look
// at them or to open them (docs/gui-redesign-plan.md, section 5). It runs beside OperationRunner,
// one file at a time; a new request takes the place of the one before.

#include "seedarc/foreign_archive.hpp"
#include "settings_store.hpp"

#include <QList>
#include <QObject>
#include <QString>
#include <QVariant>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <thread>

class QLockFile;

namespace seedarc::gui {

struct FetchRequest {
    QString item; // the file's archive path
    RuntimeConfig runtime;
    // Runs on the worker with the file's local path; what it returns comes with fetched().
    std::function<QVariant(const QString &)> prepare;
    // The file goes to another program: it is not removed while this process runs.
    bool keep = false;
    // An archive of another program (ExtractRequest). When it needs a password, or another one,
    // failed() carries foreign_password_needed or foreign_wrong_password as its message.
    bool foreign = false;
    std::optional<QString> password;
    seedarc::experimental::ForeignNameEncoding nameEncoding =
        seedarc::experimental::ForeignNameEncoding::automatic;
};

class ItemFetcher final : public QObject {
    Q_OBJECT

  public:
    static constexpr std::uint64_t kCacheLimit = std::uint64_t{512} << 20;

    // `root`: where the temporary directories go; those that ended processes left are removed.
    explicit ItemFetcher(QObject *parent = nullptr, const QString &root = defaultRoot(),
                         std::uint64_t cacheLimit = kCacheLimit);
    // Waits for the worker, and removes everything but the files handed to other programs.
    ~ItemFetcher() override;

    ItemFetcher(const ItemFetcher &) = delete;
    ItemFetcher &operator=(const ItemFetcher &) = delete;

    [[nodiscard]] static QString defaultRoot();

    // The archive fetch() takes files from (empty: none). What was taken out before is dropped,
    // also when the path is the same: the archive may have changed.
    void setArchive(const QString &path);

    // Exactly one of fetched() and failed() follows with the number returned, unless the request
    // is cancelled or replaced: then neither. 0: refused, no archive is set.
    quint64 fetch(FetchRequest request);
    void cancel();

    // Hands over a file fetched() came with: it stays when the archive changes, and the caller
    // removes the directory returned when done with it, or leaves that to the fetcher's end. Empty:
    // another program may have the file too, so it stays anyway.
    [[nodiscard]] QString release(const QString &localPath);

    // A place for a directory of the caller's in this process's own one: it does not exist yet.
    // Removed at the latest when the fetcher goes. Empty: no temporary directory could be made.
    [[nodiscard]] QString newDirectory();

    // This process's own directory; empty before the first request.
    [[nodiscard]] QString directory() const { return directory_; }

  signals:
    void progressChanged(quint64 id, quint64 done, quint64 total);
    void fetched(quint64 id, const QString &localPath, const QVariant &prepared);
    // `details`: the core's own words, when `message` puts them plainly.
    void failed(quint64 id, const QString &message, const QString &details);

  private:
    struct Entry {
        QString item;
        QString directory;
        QString file;
        std::uint64_t bytes = 0;
        bool keep = false;
    };
    struct Outcome {
        std::optional<Entry> entry;
        QVariant prepared;
        QString problem;
        QString details;
    };

    bool openDirectory();
    void start(quint64 id, FetchRequest request);
    void finish(quint64 id, const std::shared_ptr<Outcome> &outcome);
    void trimCache();
    void dropCache();

    QString root_;
    std::uint64_t cacheLimit_;
    QString directory_;
    std::unique_ptr<QLockFile> lock_; // held while directory_ is in use
    QString archive_;
    std::uint64_t archiveNumber_ = 0; // counts setArchive()
    std::uint64_t runningArchive_ = 0;
    int nextDirectory_ = 0;
    QList<Entry> cache_; // the latest used last

    quint64 lastId_ = 0;
    quint64 wantedId_ = 0; // whose result is still wanted; 0: none
    bool running_ = false;
    std::optional<FetchRequest> next_; // waits for the worker to stop
    std::jthread worker_;
};

} // namespace seedarc::gui
