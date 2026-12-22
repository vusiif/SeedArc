// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Dragging files out of an archive (docs/gui-redesign-plan.md, section 5). The other program gets
// names at once and a stream for each file; nothing is extracted before the mouse button is
// released and the first content is asked for. Then everything dragged is extracted together into
// a temporary directory, and the streams wait for it, on threads of their own: this window stays
// alive meanwhile.

#include "archive_browser_model.hpp"
#include "take_out.hpp"

#include <QImage>
#include <QPoint>
#include <QString>
#include <QWindow>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

struct IDataObject;

namespace seedarc::gui {

// What is dragged, shared by the window, the data object and its streams. The last of them to let
// go of it removes the temporary directory.
class DragOut final {
  public:
    static constexpr std::size_t kMaxItems = 20'000;

    // Called on the worker thread, never after close().
    struct Callbacks {
        std::function<void()> started;
        std::function<void(std::uint64_t, std::uint64_t)> progress;
        std::function<void(const Taken &, bool cancelled)> finished;
    };

    // `directory`: does not exist yet, its parent does.
    DragOut(TakeRequest request, std::vector<SubtreeItem> items, QString directory,
            Callbacks callbacks);
    ~DragOut();
    DragOut(const DragOut &) = delete;
    DragOut &operator=(const DragOut &) = delete;

    // Why these items cannot be dragged; empty when they can. Their names go to other programs,
    // so each must be a proper relative path.
    [[nodiscard]] static QString refusal(const std::vector<SubtreeItem> &items);

    [[nodiscard]] const std::vector<SubtreeItem> &items() const { return items_; }
    [[nodiscard]] std::optional<std::uint32_t> zone() const { return zone_; }

    // The mouse button was released over something; before that no content is given out.
    void drop() { dropped_ = true; }
    [[nodiscard]] bool isDropped() const { return dropped_; }

    void start(); // once; later calls do nothing
    // Waits for the extraction. The local file of an item, or nothing when it failed.
    [[nodiscard]] std::optional<QString> waitFor(std::size_t item);
    void cancel();
    [[nodiscard]] bool isCancelled() const { return cancelled_; }
    // Cancels, and waits for the worker; nothing starts afterwards.
    void close();

    // The receiving program copies in the background.
    void setCopying(bool copying) { copying_ = copying; }
    [[nodiscard]] bool isCopying() const { return copying_; }
    // Ending this process now would break something off.
    [[nodiscard]] bool isBusy() const;

  private:
    enum class State : std::uint8_t { idle, running, done, failed };

    void run();

    TakeRequest request_;
    const std::vector<SubtreeItem> items_;
    const QString directory_;
    const std::optional<std::uint32_t> zone_;
    Callbacks callbacks_;

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    State state_ = State::idle;
    std::atomic<bool> dropped_ = false;
    std::atomic<bool> cancelled_ = false;
    std::atomic<bool> copying_ = false;
    std::stop_source stop_;
    std::thread worker_;
};

// The object given to the other program; the caller releases it. Null where there is none.
[[nodiscard]] IDataObject *makeDragData(const std::shared_ptr<DragOut> &drag);

// Drags from `window` until the mouse button is released. False: not dropped anywhere.
bool runDrag(const std::shared_ptr<DragOut> &drag, WId window, const QImage &image,
             const QPoint &hotSpot);

} // namespace seedarc::gui
