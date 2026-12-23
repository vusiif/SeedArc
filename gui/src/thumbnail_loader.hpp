// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Small pictures of the open folder's images. Images that are decoded together are taken out
// together: one image of a solid archive costs as much as all that share its frame. Runs beside
// ItemFetcher, which goes on serving the preview and opening.

#include "take_out.hpp"

#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace seedarc::gui {

// An image file as the archive's listing has it (ListedFile).
struct ThumbnailFile {
    QString path;
    std::size_t place = 0; // in archive order
    std::uint64_t size = 0;
    std::uint32_t firstFrame = 0;
    std::uint32_t frames = 0;
    std::uint64_t decodeBytes = 0;

    [[nodiscard]] bool operator==(const ThumbnailFile &) const = default;
};

// What is taken out in one go.
struct ThumbnailGroup {
    std::vector<int> files; // indices, in archive order
    std::uint64_t cost = 0; // bytes decoded, not more than about that
};

// Each file but the empty ones is in exactly one group, and no frame is needed by two. Archives of
// other programs have no frames to tell: there, solid blocks are guessed from the sizes.
[[nodiscard]] std::vector<ThumbnailGroup> groupThumbnails(const std::vector<ThumbnailFile> &files,
                                                          bool foreign);

class ThumbnailLoader final : public QObject {
    Q_OBJECT

  public:
    // Decoded for one folder without being asked: one to three seconds of work for most
    // archives, some twelve in the background for the smallest tier
    // (research/experiments/20261223-ui-thumbnail-budget-main-001).
    static constexpr std::uint64_t kBudget = std::uint64_t{256} << 20;
    static constexpr std::size_t kCacheBytes = std::size_t{256} << 20;

    // `source`: the archive and how to read it, asked for before each batch; without an archive
    // nothing starts until resume(). `newDirectory`: ItemFetcher::newDirectory().
    ThumbnailLoader(std::function<TakeRequest()> source, std::function<QString()> newDirectory,
                    QObject *parent = nullptr);
    // Waits for the worker; before the directories it was given go.
    ~ThumbnailLoader() override;

    ThumbnailLoader(const ThumbnailLoader &) = delete;
    ThumbnailLoader &operator=(const ThumbnailLoader &) = delete;

    void forgetArchive(); // another one is open, or the same one has changed
    // Images fit into a square of `side` pixels.
    void setSide(int side);
    // The folder's images; what runs for another one stops. The same again changes nothing.
    void setFolder(std::vector<ThumbnailFile> files, bool foreign);
    void setVisible(const QStringList &paths); // these come first, and nothing starts without them
    void pause();                              // stops what runs; resume() starts it again
    void resume();                             // also after a password has become known
    void loadAnyway();                         // whatever it costs, for this folder

    // Null: not there yet, or never.
    [[nodiscard]] const QImage *image(const QString &path) const;
    // Bytes to decode for visible images that loadAnyway() would show; 0: none is held back.
    [[nodiscard]] std::uint64_t heldBack() const { return heldBack_; }
    [[nodiscard]] bool isWorking() const { return running_; }

    // For tests.
    void setBudget(std::uint64_t bytes) { budget_ = bytes; }

  signals:
    void loaded(const QString &path);
    void heldBackChanged();
    // For tests: files taken out together.
    void started(const QStringList &paths);

  private:
    struct Batch;

    void next();
    void start(int group);
    void take(const std::shared_ptr<Batch> &batch, const QString &path, const QImage &image);
    void finish(const std::shared_ptr<Batch> &batch);
    void stop();
    void setHeldBack(std::uint64_t bytes);

    std::function<TakeRequest()> source_;
    std::function<QString()> newDirectory_;
    std::uint64_t budget_ = kBudget;
    int side_ = 128;

    std::vector<ThumbnailFile> files_;
    bool foreign_ = false;
    std::vector<ThumbnailGroup> groups_;
    std::vector<int> groupOf_; // by file; -1: none
    QHash<QString, int> byPath_;
    std::vector<int> visible_;
    std::uint64_t spent_ = 0;
    bool anyway_ = false;
    bool locked_ = false; // needs a password, or another one
    std::uint64_t heldBack_ = 0;

    QCache<QString, QImage> images_; // a null image: tried, and nothing to show
    std::shared_ptr<Batch> batch_;   // the one whose images are wanted
    bool running_ = false;
    std::jthread worker_;
};

} // namespace seedarc::gui
