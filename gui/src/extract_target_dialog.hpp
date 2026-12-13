// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QString>

class QLabel;
class QLineEdit;
class QWidget;

namespace seedarc::gui {

[[nodiscard]] QString suggestExtractFolderName(const QString &parentDir,
                                               const QString &archivePath);

class ExtractTargetDialog final : public QDialog {
  public:
    ExtractTargetDialog(const QString &title, const QString &defaultParentDir,
                        const QString &suggestedName, QWidget *parent = nullptr);

    [[nodiscard]] QString targetDirectory() const { return targetPath_; }

  private:
    [[nodiscard]] QString composeTargetPath() const;
    void setValidation(const QString &text, const char *role, bool folderInvalid);
    void updatePreviewAndValidation();
    void validateAndAccept();

    QLineEdit *parentEdit_ = nullptr;
    QLineEdit *folderNameEdit_ = nullptr;
    QLabel *previewLabel_ = nullptr;
    QLabel *validationLabel_ = nullptr;
    QString targetPath_;
};

} // namespace seedarc::gui
