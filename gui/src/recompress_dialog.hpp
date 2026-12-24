// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Asks how to compress everything in the open .sarc again (ADR-0025 section 7): as it was, or at
// another level. The new archive takes the place of the old one, or is saved beside it. It starts
// nothing itself.

#include "archive_change.hpp"
#include "archive_info_dialog.hpp"
#include "form_fields.hpp"
#include "settings_store.hpp"

#include <QDialog>
#include <QString>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;

namespace seedarc::gui {

class LevelField;

class RecompressDialog final : public QDialog {
    Q_OBJECT

  public:
    // `info`: of a .sarc.
    RecompressDialog(const QString &archivePath, const ArchiveInfo &info,
                     const AppSettings &settings, QWidget *parent = nullptr);

  signals:
    // The dialog has just closed. `saveAs` empty: in the place of the old archive.
    void recompressRequested(const seedarc::gui::ChangeRequest::Recompression &how,
                             const QString &saveAs);

  private:
    QWidget *createMore(QWidget *parent);
    void refresh();
    void start();
    [[nodiscard]] FormProblem problem();

    ArchiveInfo info_;
    QScrollArea *scroll_ = nullptr;
    QWidget *content_ = nullptr;
    QCheckBox *keep_ = nullptr;
    LevelField *level_ = nullptr;
    QLabel *levelHint_ = nullptr;
    QPushButton *moreButton_ = nullptr;
    QWidget *more_ = nullptr;
    QLineEdit *seed_ = nullptr;
    QLabel *seedHint_ = nullptr;
    LimitFields *limits_ = nullptr;
    QCheckBox *separate_ = nullptr;
    OutputFields *output_ = nullptr;
    QWidget *footer_ = nullptr;
    QLabel *plan_ = nullptr;
    QLabel *hint_ = nullptr;
    QPushButton *start_ = nullptr;
};

} // namespace seedarc::gui
