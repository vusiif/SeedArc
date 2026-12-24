// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What the new window shows while no archive is open: a place to drop files, three buttons and the
// archives opened last.

#include <QString>
#include <QStringList>
#include <QWidget>

class QFrame;
class QLabel;
class QPushButton;
class QVBoxLayout;

namespace seedarc::gui {

class HomeView final : public QWidget {
    Q_OBJECT

  public:
    explicit HomeView(QWidget *parent = nullptr);

    void setRecent(const QStringList &archives);
    // While files are held over the window.
    void setDropHighlight(bool over);
    void setRunning(bool running);
    void applyColors();

  signals:
    void openRequested();
    void compressFilesRequested();
    void compressFolderRequested();
    void mergeRequested(); // several .sarc into one
    void recentChosen(const QString &archive);
    void clearRecentRequested();
    void settingsRequested();

  private:
    QPushButton *settingsButton_ = nullptr;
    QFrame *dropZone_ = nullptr;
    QLabel *dropIcon_ = nullptr;
    QLabel *recentTitle_ = nullptr;
    QPushButton *recentClear_ = nullptr;
    QVBoxLayout *recentRows_ = nullptr;
    QStringList recent_;
};

} // namespace seedarc::gui
