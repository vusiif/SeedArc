// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Asks what to compress files into (GUI-006): name, format, place and level; Seed, limits and
// encryption are below 更多选项, each only for the formats that know it. More files and folders can
// be added, from anywhere, and taken out again. It starts nothing itself.

#include "form_fields.hpp"
#include "operation_runner.hpp"
#include "settings_store.hpp"

#include <QDialog>
#include <QStringList>

#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;

namespace seedarc::gui {

class LevelField;
class LimitFields;
class PackQueueModel;
class SizeEstimator;

class CompressDialog final : public QDialog {
    Q_OBJECT

  public:
    // `format`: the one to start with.
    CompressDialog(const QStringList &paths, const AppSettings &settings, QWidget *parent = nullptr,
                   const QString &format = QStringLiteral("sarc"));

    // Start at a place for the files (level_habit.hpp) instead of the level of the settings, as
    // long as the user has not moved it. `learned`: what is known of the user, if anything.
    void placeByHabit(const std::optional<LevelHabit> &learned);

    // Something else is running: it can be filled in, not started.
    void setBusy(bool busy);

    void done(int result) override; // forgets the password

  signals:
    // The dialog closes right after this. The output did not exist a moment ago. A password in it
    // is the receiver's to wipe.
    // Right before packRequested(), when the user has moved from where it started.
    void habitLearned(const seedarc::gui::LevelHabit &habit);
    void packRequested(const seedarc::gui::PackRequest &request);

  protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

  private:
    QWidget *createInputs(QWidget *parent);
    QWidget *createMain(QWidget *parent);
    QWidget *createMore(QWidget *parent);
    void connectFields();
    void showMore(bool shown);
    // Room for what is shown, as far as sensible; the rest scrolls.
    void fitHeight(bool mayShrink);
    void addFiles();
    void addFolder();
    void addInputs(const QStringList &paths);
    void removeSelected();
    // After what is to be compressed has changed: title, list, formats, and the name and the folder
    // as long as the user has not chosen them.
    void showInputs();
    void offerFormats(const QString &wanted);
    [[nodiscard]] QString inputsProblem() const; // why these cannot go into one archive
    void chooseFolder();
    void takeExtensionFromName();
    void showTotal();
    void updateEstimate();
    void placeLevel();
    void learnHabit();
    [[nodiscard]] QString placeNote() const; // why it is where it is
    void refresh();
    void start();

    [[nodiscard]] QString formatName() const; // "sarc", "zip", "tar.gz" ...
    [[nodiscard]] QString tierName() const;
    [[nodiscard]] bool canEncrypt() const;
    [[nodiscard]] FormProblem problem() const;
    // Free, with native separators; empty when there is none.
    [[nodiscard]] QString outputPath() const;

    AppSettings settings_;
    PackQueueModel *inputs_ = nullptr; // what to compress; counts it in the background
    SizeEstimator *estimator_ = nullptr;
    QStringList estimatedFor_; // what the estimate, or the one under way, is about
    bool byHabit_ = false;
    std::optional<LevelHabit> learned_;
    std::optional<SizeEstimate> estimate_; // about estimatedFor_
    bool placedBySize_ = false;
    QString placed_;           // the level it was put at; a .sarc only
    bool placing_ = false;     // it is not the user who moves it
    bool levelChosen_ = false; // by the user
    bool busy_ = false;
    bool wholeDrive_ = false; // has no place next to it
    bool nameChosen_ = false; // by the user, as the next one
    bool folderChosen_ = false;

    QScrollArea *scroll_ = nullptr;
    QWidget *content_ = nullptr;
    QLabel *title_ = nullptr;
    QLabel *total_ = nullptr;
    QPushButton *add_ = nullptr;
    QPushButton *remove_ = nullptr;
    QListWidget *list_ = nullptr; // a row for each of `inputs_`, shown for more than one
    QLabel *leftOut_ = nullptr;
    QLineEdit *name_ = nullptr;
    QComboBox *format_ = nullptr;
    QLineEdit *folder_ = nullptr;
    QPushButton *browse_ = nullptr;
    LevelField *level_ = nullptr;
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
