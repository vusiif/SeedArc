// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QString>

class QLabel;
class QLineEdit;
class QPushButton;
class QWidget;

namespace seedarc::gui {

[[nodiscard]] QString suggestExtractFolderName(const QString &parentDir,
                                               const QString &archivePath);

// Asks for the new folder to extract to. A taken name is not refused: the next free one is used.
class ExtractTargetDialog final : public QDialog {
    Q_OBJECT

  public:
    ExtractTargetDialog(const QString &title, const QString &defaultParentDir,
                        const QString &suggestedName, QWidget *parent = nullptr);

    // Did not exist a moment ago; native separators.
    [[nodiscard]] QString targetDirectory() const { return target_; }

    void accept() override;

  private:
    void refresh();

    QLineEdit *name_ = nullptr;
    QLineEdit *parent_ = nullptr;
    QLabel *hint_ = nullptr;
    QPushButton *start_ = nullptr;
    QString target_; // empty while something is wrong
};

} // namespace seedarc::gui
