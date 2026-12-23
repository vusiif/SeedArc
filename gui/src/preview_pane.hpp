// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The strip beside the file list: what the selected file looks like, without extracting it
// anywhere the user has to clean up. It only asks for files; ItemFetcher takes them out.

#include "theme.hpp"

#include <QFrame>
#include <QImage>
#include <QMetaType>
#include <QString>

#include <cstdint>
#include <functional>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTimer;

namespace seedarc::gui {

enum class PreviewKind : std::uint8_t { none, image, text };

// By the name alone; loadPreview() looks at the bytes.
[[nodiscard]] PreviewKind previewKind(const QString &name);
[[nodiscard]] IconKind fileIcon(const QString &name);

// Folders keep their yellow in both modes.
[[nodiscard]] QColor folderIconColor(const ThemeTokens &tokens);

struct Preview {
    QImage image;
    QString text;
    bool textCut = false; // only the beginning of a longer text
    QString problem;      // set: nothing to show, and why
};
// Reads a local file of whatever content; safe to call on any thread. Only pixel formats are
// decoded and only up to a size, text is read up to a limit and never interpreted.
[[nodiscard]] Preview loadPreview(const QString &localPath, PreviewKind kind);

// The same for an image alone, to fit a square of `side` pixels; null when there is none to show.
[[nodiscard]] QImage loadThumbnail(const QString &localPath, int side);

class PreviewPane final : public QFrame {
    Q_OBJECT

  public:
    // A file that needs no more than this decoded is shown as soon as it is selected.
    static constexpr std::uint64_t kAutoDecodeBytes = std::uint64_t{64} << 20;
    static constexpr int kWidth = 300;

    struct Item {
        QString path; // in the archive
        QString details;
        std::uint64_t decodeBytes = 0;
        bool folder = false;
    };

    explicit PreviewPane(QWidget *parent = nullptr);

    void showMessage(const QString &text);
    // `blocked`: why the file cannot be taken out; empty when it can. The same item again
    // changes nothing.
    void showItem(const Item &item);
    // The answers to contentWanted(); ignored when another item is shown by now.
    void showContent(const QString &path, const Preview &preview);
    void showProblem(const QString &path, const QString &problem);
    void applyColors();

  signals:
    void contentWanted(const QString &path);
    void contentDropped(); // what was asked for is no longer needed
    void openRequested(const QString &path);

  protected:
    void hideEvent(QHideEvent *event) override;
    void showEvent(QShowEvent *event) override;

  private:
    class ImageView;

    void ask();
    void askIfCheap();
    void clearTo(const QString &text);
    void change(const std::function<void()> &what); // with a short fade
    void drop();
    void setHint(const QString &text);
    void updateIcon();

    QStackedWidget *body_ = nullptr;
    QLabel *icon_ = nullptr;
    ImageView *image_ = nullptr;
    QPlainTextEdit *text_ = nullptr;
    QLabel *name_ = nullptr;
    QLabel *details_ = nullptr;
    QLabel *hint_ = nullptr;
    QPushButton *loadButton_ = nullptr;
    QPushButton *openButton_ = nullptr;
    QTimer *askTimer_ = nullptr;
    QTimer *slowTimer_ = nullptr;

    Item item_;
    bool asked_ = false; // an answer is on its way
    bool done_ = false;  // content or problem shown
};

} // namespace seedarc::gui

Q_DECLARE_METATYPE(seedarc::gui::Preview)
