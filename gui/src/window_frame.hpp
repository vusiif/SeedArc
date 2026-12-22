// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// A top-level window without the system's title bar: the content reaches the top edge, and
// minimise, maximise and close lie over its top right corner. Windows still moves, resizes, snaps
// and shadows it as usual. The old MainWindow has its own copy of this until it goes (GUI-006).

#include <QWidget>

class QPushButton;

class QApplication;

namespace seedarc::gui {

// From now on the system's title bar of every window and dialog is light or dark as the theme is.
void themeTitleBars(QApplication &app);

class FramelessWindow : public QWidget {
    Q_OBJECT

  public:
    // Height of the strip that drags the window; its right end belongs to the caption buttons.
    static constexpr int kTitleHeight = 46;

    explicit FramelessWindow(QWidget *parent = nullptr);

  protected:
    // Light or dark for the frame, and the colours of the caption icons.
    void applyFrameTheme();

    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
#ifdef _WIN32
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
#endif

  private:
    void createCaption();
    void placeCaption();
    void updateCaptionIcons();

    QWidget *caption_ = nullptr; // null where the system draws the title bar
    QPushButton *minimizeButton_ = nullptr;
    QPushButton *maximizeButton_ = nullptr;
    QPushButton *closeButton_ = nullptr;
    bool frameApplied_ = false;
};

} // namespace seedarc::gui
