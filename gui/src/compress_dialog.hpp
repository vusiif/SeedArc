// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Asks what to compress files into (GUI-006): name, format, place and level; Seed, limits and
// encryption are below 更多选项, each only for the formats that know it. It starts nothing itself.

#include "operation_runner.hpp"
#include "settings_store.hpp"

#include <QDialog>
#include <QStringList>

#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSlider;

namespace seedarc::gui {

class LimitFields;
class PackQueueModel;

class CompressDialog final : public QDialog {
    Q_OBJECT

  public:
    // `paths` not empty, and no drive among several. `format`: the one to start with.
    CompressDialog(const QStringList &paths, const AppSettings &settings, QWidget *parent = nullptr,
                   const QString &format = QStringLiteral("sarc"));

    // Something else is running: it can be filled in, not started.
    void setBusy(bool busy);

    void done(int result) override; // forgets the password

  signals:
    // The dialog closes right after this. The output did not exist a moment ago. A password in it
    // is the receiver's to wipe.
    void packRequested(const seedarc::gui::PackRequest &request);

  private:
    struct Problem {
        QString text;
        bool wrong = false; // else something is still missing
    };

    QWidget *createMain(QWidget *parent);
    QWidget *createMore(QWidget *parent);
    void connectFields();
    void showMore(bool shown);
    // Room for what is shown, as far as sensible; the rest scrolls.
    void fitHeight(bool mayShrink);
    void chooseFolder();
    void takeExtensionFromName();
    void showTotal();
    void refresh();
    void start();

    [[nodiscard]] QString formatName() const; // "sarc", "zip", "tar.gz" ...
    [[nodiscard]] QString tierName() const;
    [[nodiscard]] bool canEncrypt() const;
    [[nodiscard]] Problem problem() const;
    // Free, with native separators; empty when there is none.
    [[nodiscard]] QString outputPath() const;

    QStringList paths_;
    AppSettings settings_;
    PackQueueModel *inputs_ = nullptr; // counts them in the background
    bool busy_ = false;
    bool wholeDrive_ = false; // has no place next to it

    QScrollArea *scroll_ = nullptr;
    QWidget *content_ = nullptr;
    QLabel *total_ = nullptr;
    QLineEdit *name_ = nullptr;
    QComboBox *format_ = nullptr;
    QLineEdit *folder_ = nullptr;
    QPushButton *browse_ = nullptr;
    QLabel *levelName_ = nullptr;
    QSlider *level_ = nullptr;
    QLabel *levelHint_ = nullptr;

    QPushButton *moreButton_ = nullptr;
    QWidget *more_ = nullptr;
    QWidget *sarcOptions_ = nullptr;
    QLineEdit *seed_ = nullptr;
    QLabel *seedHint_ = nullptr;
    LimitFields *limits_ = nullptr;
    QWidget *lockOptions_ = nullptr;
    QCheckBox *encrypt_ = nullptr;
    QWidget *passwords_ = nullptr;
    QLineEdit *password_ = nullptr;
    QLineEdit *again_ = nullptr;
    QLabel *lockHint_ = nullptr;
    QCheckBox *encryptNames_ = nullptr;

    QWidget *footer_ = nullptr;
    QLabel *hint_ = nullptr;
    QPushButton *start_ = nullptr;
};

} // namespace seedarc::gui
