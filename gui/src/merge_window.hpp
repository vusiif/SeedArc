// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Several .sarc files into a new one, in an order the user sets (ADR-0020: splice).

#include "tool_window.hpp"

#include <QString>
#include <QStringList>

class QListWidget;
class QPlainTextEdit;
class QPushButton;

namespace seedarc::gui {

class MergeWindow final : public ToolWindow {
    Q_OBJECT

  public:
    MergeWindow(const AppSettings &settings, const SettingsStore &store, QWidget *parent = nullptr);

    void takeArchive(const QString &path) override { add({path}); }
    void applyColors() override;
    [[nodiscard]] QStringList archives() const;

  protected:
    [[nodiscard]] QString missing() const override;
    void read(const QString &output) override;
    void write(const QString &output) override;
    void showIssues(const seedarc::experimental::GenerationsCheck *check) override;
    void readFailed(const QString &why) override;
    void setInputsEnabled(bool enabled) override;

    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

  private:
    void add(const QStringList &paths);
    void choose();
    void move(int by);
    void remove();
    void onListChanged();
    void updateButtons();

    QListWidget *list_ = nullptr;
    QPushButton *add_ = nullptr;
    QPushButton *up_ = nullptr;
    QPushButton *down_ = nullptr;
    QPushButton *remove_ = nullptr;
    QPlainTextEdit *issues_ = nullptr;
    bool enabled_ = true;
};

} // namespace seedarc::gui
