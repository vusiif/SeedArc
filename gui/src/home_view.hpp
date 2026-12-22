// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What the new window shows while no archive is open: a place to drop files, two buttons and the
// archives opened last.

#include <QString>
#include <QStringList>
#include <QWidget>

class QFrame;
class QLabel;
class QMenu;
class QPushButton;
class QVBoxLayout;

namespace seedarc::gui {

class HomeView final : public QWidget {
    Q_OBJECT

  public:
    explicit HomeView(QMenu *settingsMenu, QWidget *parent = nullptr);

    void setRecent(const QStringList &archives);
    // While files are held over the window.
    void setDropHighlight(bool over);
    void applyColors();

  signals:
    void openRequested();
    void compressFilesRequested();
    void compressFolderRequested();
    void recentChosen(const QString &archive);

  private:
    QPushButton *settingsButton_ = nullptr;
    QFrame *dropZone_ = nullptr;
    QLabel *dropIcon_ = nullptr;
    QLabel *recentTitle_ = nullptr;
    QVBoxLayout *recentRows_ = nullptr;
    QStringList recent_;
};

} // namespace seedarc::gui
