// SPDX-License-Identifier: GPL-3.0-or-later
// Changing an archive in place (ADR-0025): every way it can fail leaves the old contents complete.
// Only one test uses the real recycle bin, and it takes its own two files out again.
//
// With SEEDARC_GUI_SHOTS set to a directory, the new states of the window are saved there.
#include "app_window.hpp"
#include "archive_change.hpp"
#include "drag_out.hpp"
#include "history_strip.hpp"
#include "task_banner.hpp"
#include "test_support.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QDropEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QTableView>
#include <QUrl>
#include <QtTest/QtTest>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <memory>

using namespace seedarc::gui;
using namespace seedarc::gui::test_support;
using Files = std::map<QString, std::vector<std::uint8_t>>;

namespace {

std::vector<std::uint8_t> bytesOf(std::string_view text) { return {text.begin(), text.end()}; }

} // namespace

class GuiArchiveChangeTests final : public QObject {
    Q_OBJECT

  private slots:
    void init();
    void cleanup();

    void addsBelowAFolder();
    void sameNamesAreReportedThenReplaced();
    void replacingAsksAgainWhenArchiveChanges();
    void replacingAsksAgainWhenSameNamesChange();
    void replacingLastGenerationKeepsItsRecipe();
    void everythingReplaced();
    void savesAsAnother();
    void badRequestsChangeNothing();
    void cancelledChangesNothing();
    void openElsewhereChangesNothing();
    void failingHalfwayKeepsBoth_data();
    void failingHalfwayKeepsBoth();
    void changedMeanwhileIsLeftAlone();
    void changedAtTheLastMomentGoesBack();
    void withoutTheBinItStaysBeside();
    void fullDiskChangesNothing();
    void endedAfterTheReplacementKeepsBoth();
    void laterReplacementDoesNotGetAnUndo();
    void undoNeedsBothFilesUntouched();
    void failedUndoCanBeTriedAgain();
    void realRecycleBin();

    void removesAndGoesBack();
    void removingReportsFirst();
    void removingAsksAgainWhenArchiveChanges();
    void badRemovalsChangeNothing();
    void failedRemovalsChangeNothing();

    void recompressesAndGoesBack();
    void noSmallerWaits();
    void waitingOneIsCheckedAgain();
    void badRecompressionsChangeNothing();

    void deleteKeyRemoves();
    void historyFollowsChanges();
    void droppedFilesAreAdded();
    void windowAsksAboutSameNames();
    void windowRechecksRecycleAfterRefreshedConfirmation();
    void windowAsksWithoutRecycleBin();
    void droppedArchiveIsAsked();
    void otherFormatsCannotBeAddedTo();

  private:
    // The real replacement, with a folder of the test in place of the recycle bin.
    [[nodiscard]] ChangeSystem system() const;
    [[nodiscard]] Files contents(const QString &archive) const;
    [[nodiscard]] QStringList present() const; // names beside the archive
    [[nodiscard]] ChangeRequest request(const QStringList &inputs, const QString &into = {}) const;
    [[nodiscard]] std::expected<ChangeOutcome, seedarc::Error> add(const ChangeRequest &r,
                                                                   const ChangeSystem &s) const {
        return addToArchive(r, {}, {}, s);
    }
    [[nodiscard]] ChangeRequest removal(const QStringList &paths) const {
        ChangeRequest r;
        r.archive = archive_;
        r.remove = paths;
        return r;
    }
    [[nodiscard]] std::expected<ChangeOutcome, seedarc::Error>
    recompress(const ChangeRequest &r, const ChangeSystem &s, const std::stop_token &stop = {},
               const std::string &recipe = {}) const {
        seedarc::experimental::PackOptions options;
        options.recipe = recipe;
        return recompressArchive(r, options, stop, s);
    }
    std::unique_ptr<AppWindow> openWindow(const QString &path);
    void drop(AppWindow &window, const QStringList &paths);
    void press(AppWindow &window, const QString &button);
    void shot(QWidget &widget, const char *name);

    std::unique_ptr<ScopedTempDir> temp_;
    QString archive_;
    QString input_; // a file "a.txt" with other contents than the archive's
    QString folder_;
    std::vector<std::uint8_t> before_;
};

void GuiArchiveChangeTests::init() {
    temp_ = std::make_unique<ScopedTempDir>();
    QVERIFY(temp_->isValid());
    const fs::path src = temp_->fsChild(QStringLiteral("src"));
    QVERIFY(writeUtf8Text(src / "a.txt", "old a"));
    QVERIFY(writeUtf8Text(src / u8"照片" / "b.txt", "old b"));
    QVERIFY(fs::create_directories(temp_->fsChild(QStringLiteral("work"))));
    QVERIFY(fs::create_directories(temp_->fsChild(QStringLiteral("bin"))));
    archive_ = temp_->filePath(QStringLiteral("work/备份.sarc"));
    seedarc::experimental::PackOptions options;
    options.recipe = "solid/zstd-3/g1-r0/frame-16MiB/dedup";
    QVERIFY(seedarc::experimental::pack_tree(src, toFsPath(archive_), options).has_value());
    before_ = *readBytes(toFsPath(archive_));

    input_ = temp_->filePath(QStringLiteral("in/a.txt"));
    QVERIFY(writeUtf8Text(toFsPath(input_), "new a"));
    folder_ = temp_->filePath(QStringLiteral("in/旅行"));
    QVERIFY(writeUtf8Text(toFsPath(folder_) / "c.txt", "new c"));
    QVERIFY(writeUtf8Text(toFsPath(folder_) / "d" / "e.txt", "new e"));
}

void GuiArchiveChangeTests::cleanup() { temp_.reset(); }

ChangeSystem GuiArchiveChangeTests::system() const {
    ChangeSystem s = windowsChangeSystem();
    s.recycle = [this](const QString &path) -> std::optional<QString> {
        static int count = 0;
        const QString to = temp_->filePath(QStringLiteral("bin/%1.sarc").arg(++count));
        return windowsChangeSystem().move(path, to) ? std::optional(to) : std::nullopt;
    };
    s.recycles = [](const QString &, std::uint64_t) { return true; };
    return s;
}

Files GuiArchiveChangeTests::contents(const QString &archive) const {
    static int count = 0;
    const fs::path to = temp_->fsChild(QStringLiteral("out%1").arg(++count));
    if (!seedarc::experimental::extract_archive(toFsPath(archive), to)) {
        return {};
    }
    const auto snap = snapshotTree(to);
    return snap ? snap->files : Files{};
}

QStringList GuiArchiveChangeTests::present() const {
    return QDir(temp_->filePath(QStringLiteral("work")))
        .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
}

ChangeRequest GuiArchiveChangeTests::request(const QStringList &inputs, const QString &into) const {
    ChangeRequest r;
    r.archive = archive_;
    r.inputs = inputs;
    r.into = into;
    return r;
}

void GuiArchiveChangeTests::addsBelowAFolder() {
    // One folder keeps its name, unlike what the core does with a folder given alone.
    const auto done = add(request({folder_}, QStringLiteral("照片")), system());
    QVERIFY2(done.has_value(), done ? "" : done.error().message.c_str());
    QCOMPARE(done->added, std::uint64_t{2});
    QCOMPARE(done->oldBytes, static_cast<std::uint64_t>(before_.size()));
    QVERIFY(done->leftBeside.isEmpty());
    const Files expected{{QStringLiteral("a.txt"), bytesOf("old a")},
                         {QStringLiteral("照片/b.txt"), bytesOf("old b")},
                         {QStringLiteral("照片/旅行/c.txt"), bytesOf("new c")},
                         {QStringLiteral("照片/旅行/d/e.txt"), bytesOf("new e")}};
    QVERIFY(contents(archive_) == expected);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
    QVERIFY(done->undo.has_value());
    QVERIFY(readBytes(toFsPath(done->undo->old)) == before_);

    // Back again, byte for byte; what was undone is kept as well.
    const auto undone = undoChange(*done->undo, system());
    QVERIFY2(undone.has_value(), undone ? "" : undone.error().message.c_str());
    QVERIFY(!undone->undo.has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
    QCOMPARE(QDir(temp_->filePath(QStringLiteral("bin"))).entryList(QDir::Files).size(), 1);
}

void GuiArchiveChangeTests::sameNamesAreReportedThenReplaced() {
    const QString upper = temp_->filePath(QStringLiteral("in2/A.TXT"));
    QVERIFY(writeUtf8Text(toFsPath(upper), "upper a"));
    ChangeRequest r = request({upper, folder_});
    const auto asked = add(r, system());
    QVERIFY(asked && asked->confirmation);
    QCOMPARE(asked->confirmation->paths, QStringList{QStringLiteral("a.txt")});
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});

    r.confirmed = asked->confirmation;
    const auto done = add(r, system());
    QVERIFY2(done.has_value(), done ? "" : done.error().message.c_str());
    QCOMPARE(done->replaced, std::uint64_t{1});
    QCOMPARE(done->added, std::uint64_t{3});
    const Files expected{{QStringLiteral("A.TXT"), bytesOf("upper a")},
                         {QStringLiteral("照片/b.txt"), bytesOf("old b")},
                         {QStringLiteral("旅行/c.txt"), bytesOf("new c")},
                         {QStringLiteral("旅行/d/e.txt"), bytesOf("new e")}};
    QVERIFY(contents(archive_) == expected);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
}

void GuiArchiveChangeTests::replacingAsksAgainWhenArchiveChanges() {
    ChangeRequest r = request({input_});
    const auto asked = add(r, system());
    QVERIFY(asked && asked->confirmation);
    QVERIFY(add(request({folder_}), system()).has_value());
    const auto current = readBytes(toFsPath(archive_));
    QVERIFY(current.has_value());

    r.confirmed = asked->confirmation;
    const auto refreshed = add(r, system());
    QVERIFY(refreshed && refreshed->confirmation);
    QCOMPARE(refreshed->confirmation->paths, asked->confirmation->paths);
    QVERIFY(refreshed->confirmation->archive != asked->confirmation->archive);
    QVERIFY(readBytes(toFsPath(archive_)) == current);

    r.confirmed = refreshed->confirmation;
    const auto done = add(r, system());
    QVERIFY(done.has_value());
    QCOMPARE(done->replaced, std::uint64_t{1});
}

void GuiArchiveChangeTests::replacingAsksAgainWhenSameNamesChange() {
    const QString photos = temp_->filePath(QStringLiteral("in/照片"));
    QVERIFY(writeUtf8Text(toFsPath(photos) / "extra.txt", "extra"));
    ChangeRequest r = request({input_, photos});
    const auto asked = add(r, system());
    QVERIFY(asked && asked->confirmation);
    QCOMPARE(asked->confirmation->paths, QStringList{QStringLiteral("a.txt")});
    QVERIFY(writeUtf8Text(toFsPath(photos) / "b.txt", "new b"));

    r.confirmed = asked->confirmation;
    const auto refreshed = add(r, system());
    QVERIFY(refreshed && refreshed->confirmation);
    const QStringList names{QStringLiteral("a.txt"), QStringLiteral("照片/b.txt")};
    QCOMPARE(refreshed->confirmation->paths, names);
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
}

void GuiArchiveChangeTests::replacingLastGenerationKeepsItsRecipe() {
    using namespace seedarc::experimental;
    const QString tail = temp_->filePath(QStringLiteral("in/tail.txt"));
    QVERIFY(writeUtf8Text(toFsPath(tail), "old tail"));
    const QString two = temp_->filePath(QStringLiteral("work/two.sarc"));
    PackOptions options;
    options.recipe = "solid/zstd-3/g1-r0/frame-32MiB/dedup";
    QVERIFY(append_tree(toFsPath(archive_), toFsPath(tail), toFsPath(two), options).has_value());
    QVERIFY(windowsChangeSystem().move(archive_, temp_->filePath(QStringLiteral("original.sarc"))));
    QVERIFY(windowsChangeSystem().move(two, archive_));

    QVERIFY(writeUtf8Text(toFsPath(tail), "new tail"));
    ChangeRequest r = request({tail});
    const auto asked = add(r, system());
    QVERIFY(asked && asked->confirmation);
    r.confirmed = asked->confirmation;
    const auto done = add(r, system());
    QVERIFY2(done.has_value(), done ? "" : done.error().message.c_str());
    QCOMPARE(done->replaced, std::uint64_t{1});
    const auto result = describe_archive(toFsPath(archive_));
    QVERIFY(result.has_value());
    QCOMPARE(result->generations.size(), std::size_t{2});
    QCOMPARE(result->generations.back().recipe, options.recipe);
}

void GuiArchiveChangeTests::everythingReplaced() {
    const QString photos = temp_->filePath(QStringLiteral("in/照片"));
    QVERIFY(writeUtf8Text(toFsPath(photos) / "b.txt", "new b"));
    ChangeRequest r = request({input_, photos});
    const auto asked = add(r, system());
    QVERIFY(asked && asked->confirmation);
    r.confirmed = asked->confirmation;
    const auto done = add(r, system());
    QVERIFY2(done.has_value(), done ? "" : done.error().message.c_str());
    QCOMPARE(done->replaced, std::uint64_t{2});
    const Files expected{{QStringLiteral("a.txt"), bytesOf("new a")},
                         {QStringLiteral("照片/b.txt"), bytesOf("new b")}};
    QVERIFY(contents(archive_) == expected);
}

void GuiArchiveChangeTests::savesAsAnother() {
    ChangeRequest r = request({folder_});
    r.saveAs = temp_->filePath(QStringLiteral("work/另存.sarc"));
    const auto done = add(r, system());
    QVERIFY(done.has_value());
    QVERIFY(!done->undo.has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(contents(r.saveAs).size(), std::size_t{4});
    // A file that is there already is never replaced.
    const auto saved = readBytes(toFsPath(r.saveAs));
    QVERIFY(!add(r, system()).has_value());
    QVERIFY(readBytes(toFsPath(r.saveAs)) == saved);
}

void GuiArchiveChangeTests::badRequestsChangeNothing() {
    const QString empty = temp_->filePath(QStringLiteral("in/空"));
    QVERIFY(QDir().mkpath(empty));
    const std::vector<ChangeRequest> bad{
        request({}),
        request({empty}),
        request({temp_->filePath(QStringLiteral("in/not there"))}),
        request({archive_}),                                // itself
        request({temp_->filePath(QStringLiteral("work"))}), // the folder it is in
        request({temp_->path()}),                           // and further up
        request({input_}, QStringLiteral("../x")),          // out of the archive
        request({input_}, QStringLiteral("照片/b.txt")),    // a file, no folder
    };
    for (const ChangeRequest &r : bad) {
        QVERIFY(!add(r, system()).has_value());
        QVERIFY(readBytes(toFsPath(archive_)) == before_);
        QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
    }
    fs::permissions(toFsPath(archive_),
                    fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove);
    const auto refused = add(request({input_}, QStringLiteral("新")), system());
    fs::permissions(toFsPath(archive_), fs::perms::owner_write, fs::perm_options::add);
    QVERIFY(!refused.has_value());
    QVERIFY(QString::fromStdString(refused.error().message).contains(QStringLiteral("只读")));
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
}

void GuiArchiveChangeTests::cancelledChangesNothing() {
    // At the start, and as late as the last progress before the replacement.
    for (const bool late : {false, true}) {
        std::stop_source stop;
        if (!late) {
            stop.request_stop();
        }
        const auto done = addToArchive(
            request({folder_}),
            [&stop](const seedarc::experimental::Progress &p) {
                if (p.phase == seedarc::experimental::ProgressPhase::checking) {
                    stop.request_stop();
                }
            },
            stop.get_token(), system());
        QVERIFY(!done.has_value());
        QCOMPARE(done.error().code, seedarc::ErrorCode::cancelled);
        QVERIFY(readBytes(toFsPath(archive_)) == before_);
        QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
    }
}

void GuiArchiveChangeTests::openElsewhereChangesNothing() {
    const HANDLE held = CreateFileW(toFsPath(archive_).c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    QVERIFY(held != INVALID_HANDLE_VALUE);
    const auto done = add(request({folder_}), system());
    CloseHandle(held);
    QVERIFY(!done.has_value());
    QVERIFY(QString::fromStdString(done.error().message).contains(QStringLiteral("正开着它")));
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
}

void GuiArchiveChangeTests::failingHalfwayKeepsBoth_data() {
    QTest::addColumn<bool>("canGoBack");
    QTest::newRow("the old one gets its name back") << true;
    QTest::newRow("not even that") << false;
}

void GuiArchiveChangeTests::failingHalfwayKeepsBoth() {
    QFETCH(bool, canGoBack);
    // As ReplaceFileW may leave it: the old archive renamed, the new one not yet in its place.
    ChangeSystem s = system();
    s.replace = [](const QString &target, const QString &, const QString &backup) {
        return windowsChangeSystem().move(target, backup)
                   ? std::uint32_t{ERROR_UNABLE_TO_MOVE_REPLACEMENT_2}
                   : std::uint32_t{1};
    };
    if (!canGoBack) {
        s.move = [](const QString &, const QString &) { return false; };
    }
    const auto done = add(request({folder_}), s);
    QVERIFY(!done.has_value());
    if (canGoBack) {
        QVERIFY(readBytes(toFsPath(archive_)) == before_);
        QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
        return;
    }
    const QString old = QStringLiteral("备份（修改前）.sarc");
    const QString fresh = QStringLiteral("备份（修改后）.sarc");
    QStringList names = present();
    names.sort();
    QStringList both{old, fresh};
    both.sort();
    QCOMPARE(names, both);
    const QString message = QString::fromStdString(done.error().message);
    QVERIFY(message.contains(old) && message.contains(fresh));
    QVERIFY(readBytes(temp_->fsChild(QStringLiteral("work/") + old)) == before_);
    QCOMPARE(contents(temp_->filePath(QStringLiteral("work/") + fresh)).size(), std::size_t{4});
}

void GuiArchiveChangeTests::changedMeanwhileIsLeftAlone() {
    const auto theirs = bytesOf("somebody else wrote this");
    bool written = false;
    const auto done = addToArchive(
        request({folder_}),
        [&](const seedarc::experimental::Progress &p) {
            if (!written && p.phase == seedarc::experimental::ProgressPhase::checking) {
                written = writeBytes(toFsPath(archive_), theirs);
            }
        },
        {}, system());
    QVERIFY(written);
    QVERIFY(!done.has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == theirs);
    // What was written is not lost, and the message names it.
    const QString fresh = QStringLiteral("备份（修改后）.sarc");
    QVERIFY(QString::fromStdString(done.error().message).contains(fresh));
    QCOMPARE(contents(temp_->filePath(QStringLiteral("work/") + fresh)).size(), std::size_t{4});
}

void GuiArchiveChangeTests::changedAtTheLastMomentGoesBack() {
    const auto theirs = bytesOf("just before the replacement");
    ChangeSystem s = system();
    s.replace = [&theirs](const QString &target, const QString &fresh, const QString &backup) {
        (void)writeBytes(toFsPath(target), theirs);
        return windowsChangeSystem().replace(target, fresh, backup);
    };
    QVERIFY(!add(request({folder_}), s).has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == theirs);
}

void GuiArchiveChangeTests::withoutTheBinItStaysBeside() {
    ChangeSystem s = system();
    s.recycle = [](const QString &) { return std::optional<QString>(); };
    const QString beside = QStringLiteral("备份（修改前）.sarc");
    const auto done = add(request({folder_}), s);
    QVERIFY(done.has_value());
    QCOMPARE(done->leftBeside, beside);
    QVERIFY(readBytes(temp_->fsChild(QStringLiteral("work/") + beside)) == before_);
    QVERIFY(done->undo.has_value());
    const auto undone = undoChange(*done->undo, s);
    QVERIFY(undone.has_value());
    QCOMPARE(undone->leftBeside, QStringLiteral("备份（撤销前）.sarc"));
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QVERIFY(!fs::exists(temp_->fsChild(QStringLiteral("work/") + beside)));
}

void GuiArchiveChangeTests::fullDiskChangesNothing() {
    ChangeSystem s = system();
    s.freeBytes = [this](const QString &) { return std::optional<std::uint64_t>(before_.size()); };
    // Enough for one copy; replacing needs two for a while.
    ChangeRequest r = request({input_});
    const auto asked = add(r, s);
    QVERIFY(asked && asked->confirmation);
    r.confirmed = asked->confirmation;
    const auto done = add(r, s);
    QVERIFY(!done.has_value());
    QVERIFY(QString::fromStdString(done.error().message).contains(QStringLiteral("空间不够")));
    s.freeBytes = [](const QString &) { return std::optional<std::uint64_t>(0); };
    QVERIFY(!add(request({folder_}), s).has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
}

void GuiArchiveChangeTests::endedAfterTheReplacementKeepsBoth() {
    // What would be on the disk if the program were killed between replacing and recycling.
    ChangeSystem s = system();
    bool looked = false;
    s.recycle = [&](const QString &backup) -> std::optional<QString> {
        looked = readBytes(toFsPath(backup)) == before_ && contents(archive_).size() == 4 &&
                 backup.endsWith(QStringLiteral("备份（修改前）.sarc")) && present().size() == 2;
        return std::nullopt;
    };
    QVERIFY(add(request({folder_}), s).has_value());
    QVERIFY(looked);
}

void GuiArchiveChangeTests::laterReplacementDoesNotGetAnUndo() {
    const QString later = temp_->filePath(QStringLiteral("later.sarc"));
    const QString savedChange = temp_->filePath(QStringLiteral("saved-change.sarc"));
    QVERIFY(writeBytes(toFsPath(later), before_));
    ChangeSystem s = system();
    bool replaced = false;
    s.recycle = [&, recycle = s.recycle](const QString &backup) {
        auto place = recycle(backup);
        if (place) {
            replaced = windowsChangeSystem().replace(archive_, later, savedChange) == 0;
        }
        return place;
    };

    const auto done = add(request({folder_}), s);
    QVERIFY(done.has_value());
    QVERIFY(replaced);
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(contents(savedChange).size(), std::size_t{4});
    QVERIFY(!done->undo.has_value());
}

void GuiArchiveChangeTests::undoNeedsBothFilesUntouched() {
    const auto done = add(request({folder_}), system());
    QVERIFY(done.has_value() && done->undo.has_value());
    const auto now = readBytes(toFsPath(archive_));

    ChangeUndo other = *done->undo;
    ++other.now.size;
    QVERIFY(!undoChange(other, system()).has_value());
    other = *done->undo;
    ++other.oldStamp.modified;
    QVERIFY(!undoChange(other, system()).has_value());
    // The bin was emptied.
    fs::rename(toFsPath(done->undo->old), temp_->fsChild(QStringLiteral("gone")));
    QVERIFY(!undoChange(*done->undo, system()).has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == now);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
}

void GuiArchiveChangeTests::failedUndoCanBeTriedAgain() {
    const auto done = add(request({folder_}), system());
    QVERIFY(done.has_value() && done->undo.has_value());
    const auto now = readBytes(toFsPath(archive_));
    const HANDLE held = CreateFileW(toFsPath(archive_).c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    QVERIFY(held != INVALID_HANDLE_VALUE);
    const auto failed = undoChange(*done->undo, system());
    CloseHandle(held);
    QVERIFY(!failed.has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == now);
    QVERIFY(readBytes(toFsPath(done->undo->old)) == before_); // in the bin as before
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});

    const auto undone = undoChange(*done->undo, system());
    QVERIFY2(undone.has_value(), undone ? "" : undone.error().message.c_str());
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
}

void GuiArchiveChangeTests::realRecycleBin() {
    if (!recycleBinTakes(archive_, before_.size())) {
        QSKIP("no recycle bin for the temporary directory");
    }
    QVERIFY(!recycleBinTakes(archive_, UINT64_MAX) || !recycleBinTakes(QStringLiteral("Z:/x"), 1));
    ChangeSystem s = windowsChangeSystem();
    QStringList recycled;
    s.recycle = [&recycled](const QString &path) {
        auto place = windowsChangeSystem().recycle(path);
        if (place) {
            recycled += *place;
        }
        return place;
    };
    const auto done = add(request({folder_}), s);
    // Only what this test put there, by its exact name.
    const auto tidy = qScopeGuard([&recycled]() {
        for (const QString &path : recycled) {
            const QFileInfo info(path);
            if (info.fileName().startsWith(QStringLiteral("$R"))) {
                std::error_code ec;
                fs::remove(toFsPath(path), ec);
                fs::remove(
                    toFsPath(info.path() + QStringLiteral("/$I") + info.fileName().sliced(2)), ec);
            }
        }
    });
    QVERIFY2(done.has_value(), done ? "" : done.error().message.c_str());
    QVERIFY(done->leftBeside.isEmpty());
    QCOMPARE(recycled.size(), 1);
    QVERIFY2(recycled.first().contains(QStringLiteral("$R")), qPrintable(recycled.first()));
    QVERIFY(done->undo.has_value());
    QVERIFY(readBytes(toFsPath(done->undo->old)) == before_);
    const auto undone = undoChange(*done->undo, s);
    QVERIFY2(undone.has_value(), undone ? "" : undone.error().message.c_str());
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
    QCOMPARE(recycled.size(), 2);
}

// ---- removing -----------------------------------------------------------------------------------

void GuiArchiveChangeTests::removesAndGoesBack() {
    // Two generations, and from both of them.
    QVERIFY(add(request({folder_}, QStringLiteral("照片")), system()).has_value());
    const auto both = readBytes(toFsPath(archive_));
    ChangeRequest r = removal({QStringLiteral("a.txt"), QStringLiteral("照片/旅行/d")});
    const auto asked = removeFromArchive(r, {}, {}, system());
    QVERIFY(asked && asked->confirmation);
    r.confirmed = asked->confirmation;
    const auto done = removeFromArchive(r, {}, {}, system());
    QVERIFY2(done.has_value(), done ? "" : done.error().message.c_str());
    QCOMPARE(done->removed, std::uint64_t{2});
    QVERIFY(!done->plan.has_value());
    const Files expected{{QStringLiteral("照片/b.txt"), bytesOf("old b")},
                         {QStringLiteral("照片/旅行/c.txt"), bytesOf("new c")}};
    QVERIFY(contents(archive_) == expected);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
    QVERIFY(done->undo.has_value());
    QVERIFY(undoChange(*done->undo, system()).has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == both);

    ChangeRequest other = removal({QStringLiteral("a.txt")});
    other.saveAs = temp_->filePath(QStringLiteral("work/另存.sarc"));
    const auto otherAsked = removeFromArchive(other, {}, {}, system());
    QVERIFY(otherAsked && otherAsked->confirmation);
    other.confirmed = otherAsked->confirmation;
    QVERIFY(removeFromArchive(other, {}, {}, system()).has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == both);
    QCOMPARE(contents(other.saveAs).size(), std::size_t{3});
}

void GuiArchiveChangeTests::removingReportsFirst() {
    const ChangeRequest r = removal({QStringLiteral("照片")});
    const auto asked = removeFromArchive(r, {}, {}, system());
    QVERIFY(asked.has_value() && asked->plan.has_value());
    QCOMPARE(asked->plan->removed_files, std::uint64_t{1});
    QCOMPARE(asked->plan->removed_bytes, std::uint64_t{5});
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
}

void GuiArchiveChangeTests::removingAsksAgainWhenArchiveChanges() {
    ChangeRequest r = removal({QStringLiteral("a.txt")});
    const auto asked = removeFromArchive(r, {}, {}, system());
    QVERIFY(asked && asked->plan && asked->confirmation);
    QVERIFY(add(request({folder_}), system()).has_value());
    const auto current = readBytes(toFsPath(archive_));
    QVERIFY(current.has_value());

    r.confirmed = asked->confirmation;
    const auto refreshed = removeFromArchive(r, {}, {}, system());
    QVERIFY(refreshed && refreshed->plan && refreshed->confirmation);
    QCOMPARE(refreshed->plan->removed_files, std::uint64_t{1});
    QVERIFY(readBytes(toFsPath(archive_)) == current);

    r.confirmed = refreshed->confirmation;
    const auto done = removeFromArchive(r, {}, {}, system());
    QVERIFY(done.has_value());
    QCOMPARE(done->removed, std::uint64_t{1});
}

void GuiArchiveChangeTests::badRemovalsChangeNothing() {
    for (const QStringList &paths :
         {QStringList{QStringLiteral("a.txt"), QStringLiteral("照片")}, // all there is
          QStringList{QStringLiteral("not there")}, QStringList{QString()}}) {
        const auto done = removeFromArchive(removal(paths), {}, {}, system());
        QVERIFY(!done.has_value());
        QCOMPARE(QString::fromStdString(done.error().message).contains(QStringLiteral("空的")),
                 paths.size() == 2);
        QVERIFY(readBytes(toFsPath(archive_)) == before_);
        QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
    }
}

void GuiArchiveChangeTests::failedRemovalsChangeNothing() {
    ChangeRequest r = removal({QStringLiteral("a.txt")});
    const auto asked = removeFromArchive(r, {}, {}, system());
    QVERIFY(asked && asked->confirmation);
    r.confirmed = asked->confirmation;
    const auto same = [this]() {
        return readBytes(toFsPath(archive_)) == before_ &&
               present() == QStringList{QStringLiteral("备份.sarc")};
    };
    // Room for the new archive, but not for the files unpacked meanwhile.
    ChangeSystem s = system();
    s.freeBytes = [this](const QString &) { return std::optional<std::uint64_t>(before_.size()); };
    QVERIFY(!removeFromArchive(r, {}, {}, s).has_value());
    QVERIFY(same());
    // Cancelled as late as possible.
    std::stop_source stop;
    const auto cancelled = removeFromArchive(
        r,
        [&stop](const seedarc::experimental::Progress &p) {
            if (p.phase == seedarc::experimental::ProgressPhase::checking) {
                stop.request_stop();
            }
        },
        stop.get_token(), system());
    QVERIFY(!cancelled.has_value());
    QCOMPARE(cancelled.error().code, seedarc::ErrorCode::cancelled);
    QVERIFY(same());
    // Halfway through the replacement.
    s = system();
    s.replace = [](const QString &target, const QString &, const QString &backup) {
        return windowsChangeSystem().move(target, backup)
                   ? std::uint32_t{ERROR_UNABLE_TO_MOVE_REPLACEMENT_2}
                   : std::uint32_t{1};
    };
    QVERIFY(!removeFromArchive(r, {}, {}, s).has_value());
    QVERIFY(same());
    // Open in another program.
    const HANDLE held = CreateFileW(toFsPath(archive_).c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    QVERIFY(held != INVALID_HANDLE_VALUE);
    const auto done = removeFromArchive(r, {}, {}, system());
    CloseHandle(held);
    QVERIFY(!done.has_value());
    QVERIFY(same());
}

// ---- the window ---------------------------------------------------------------------------------

std::unique_ptr<AppWindow> GuiArchiveChangeTests::openWindow(const QString &path) {
    auto window = std::make_unique<AppWindow>(
        SettingsStore(temp_->filePath(QStringLiteral("settings.ini"))), false);
    window->setChangeSystem(system());
    window->show();
    window->openArchive(path);
    if (!QTest::qWaitFor([&] { return !window->isBusy() && window->openedArchive() == path; },
                         30'000)) {
        return nullptr;
    }
    return window;
}

void GuiArchiveChangeTests::drop(AppWindow &window, const QStringList &paths) {
    QMimeData mime;
    QList<QUrl> urls;
    for (const QString &path : paths) {
        urls += QUrl::fromLocalFile(path);
    }
    mime.setUrls(urls);
    QDragEnterEvent enter(QPointF(300, 300), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&window, &enter);
    QVERIFY(enter.isAccepted());
    auto *hint = window.findChild<QLabel *>(QStringLiteral("DropHint"));
    QVERIFY(hint->isVisible());
    shot(window, "change-hint");
    QDropEvent event(QPointF(300, 300), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&window, &event);
    QVERIFY(!hint->isVisible());
}

void GuiArchiveChangeTests::press(AppWindow &window, const QString &text) {
    QAbstractButton *found = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(
        [&]() {
            for (QMessageBox *box : window.findChildren<QMessageBox *>()) {
                for (QAbstractButton *b : box->buttons()) {
                    if (box->isVisible() && b->text() == text) {
                        found = b;
                    }
                }
            }
            return found != nullptr;
        }(),
        30'000);
    shot(*found->window(), "change-question");
    found->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void GuiArchiveChangeTests::shot(QWidget &widget, const char *name) {
    const QString directory = qEnvironmentVariable("SEEDARC_GUI_SHOTS");
    if (!directory.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(widget.grab().save(QDir(directory).filePath(
            QStringLiteral("%1-%2.png")
                .arg(QString::fromUtf8(name), QString::fromUtf8(QTest::currentTestFunction())))));
    }
}

void GuiArchiveChangeTests::historyFollowsChanges() {
    const auto window = openWindow(archive_);
    QVERIFY(window != nullptr);
    auto *strip = window->findChild<HistoryStrip *>();
    auto *cells = strip->findChild<QListWidget *>();
    auto *banner = window->findChild<TaskBanner *>();
    for (QPushButton *b : window->findChildren<QPushButton *>()) {
        if (b->accessibleName() == QStringLiteral("历史")) {
            b->click();
        }
    }
    QVERIFY(strip->isVisible());
    QCOMPARE(strip->lastStep(), 0);
    const QString file = temp_->filePath(QStringLiteral("in/new file.txt"));
    QVERIFY(writeUtf8Text(toFsPath(file), "new"));
    drop(*window, {file});
    QTRY_VERIFY_WITH_TIMEOUT(strip->lastStep() == 1 && !window->isBusy(), 30'000);
    QCOMPARE(strip->step(), 1);
    const auto after = readBytes(toFsPath(archive_));

    // In the past a dropped file is refused, with a word about why.
    cells->setCurrentRow(0);
    drop(*window, {file});
    QTRY_VERIFY(banner->text().contains(QStringLiteral("回到最新")));
    QVERIFY(!window->isBusy());
    QVERIFY(readBytes(toFsPath(archive_)) == after);
    shot(*window, "history-refused");
}

// ---- recompressing ------------------------------------------------------------------------------

void GuiArchiveChangeTests::recompressesAndGoesBack() {
    QVERIFY(add(request({folder_}), system()).has_value());
    const auto both = readBytes(toFsPath(archive_));
    const Files files = contents(archive_);
    const auto done = recompress(request({}), system());
    QVERIFY2(done.has_value(), done ? "" : done.error().message.c_str());
    QVERIFY(!done->waiting);
    QCOMPARE(done->oldBytes, std::uint64_t{both->size()});
    QCOMPARE(done->newBytes, std::uint64_t{fs::file_size(toFsPath(archive_))});
    QVERIFY(done->newBytes < done->oldBytes);
    QVERIFY(contents(archive_) == files);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
    const auto description = seedarc::experimental::describe_archive(toFsPath(archive_));
    QVERIFY(description.has_value());
    QCOMPARE(description->generations.size(), std::size_t{1});
    QVERIFY(done->undo.has_value());
    QVERIFY(undoChange(*done->undo, system()).has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == both);

    // Saved as another one, whatever its size.
    ChangeRequest other = request({});
    other.saveAs = temp_->filePath(QStringLiteral("work/另存.sarc"));
    const auto saved = recompress(other, system());
    QVERIFY(saved.has_value() && !saved->undo);
    QVERIFY(contents(other.saveAs) == files);
    QVERIFY(readBytes(toFsPath(archive_)) == both);
}

void GuiArchiveChangeTests::noSmallerWaits() {
    const QString fresh = QStringLiteral("备份（修改后）.sarc");
    {
        const auto done = recompress(request({}), system());
        QVERIFY(done.has_value() && done->waiting && !done->undo);
        QCOMPARE(done->newBytes, done->oldBytes);
        QVERIFY(readBytes(toFsPath(archive_)) == before_);
        QVERIFY(present().contains(fresh));
    }
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")}); // turned down

    const auto stamp = fileStamp(archive_);
    {
        ChangeRequest again = request({});
        again.waiting = recompress(request({}), system())->waiting;
        const auto done = recompress(again, system());
        QVERIFY2(done.has_value(), done ? "" : done.error().message.c_str());
        QVERIFY(done->undo.has_value());
        QCOMPARE(done->newBytes, std::uint64_t{before_.size()});
        QVERIFY(fileStamp(archive_) != stamp);
    }
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
    QCOMPARE(contents(archive_).size(), std::size_t{2});
}

void GuiArchiveChangeTests::waitingOneIsCheckedAgain() {
    const fs::path fresh = temp_->fsChild(QStringLiteral("work/备份（修改后）.sarc"));
    // Either file changed while the question stood: nothing is replaced, theirs is not deleted.
    {
        ChangeRequest again = request({});
        again.waiting = recompress(request({}), system())->waiting;
        QVERIFY(writeUtf8Text(fresh, "somebody else's"));
        QVERIFY(!recompress(again, system()).has_value());
        QVERIFY(readBytes(toFsPath(archive_)) == before_);
    }
    QVERIFY(readBytes(fresh) == bytesOf("somebody else's"));
    fs::remove(fresh);
    {
        ChangeRequest again = request({});
        again.waiting = recompress(request({}), system())->waiting;
        QVERIFY(writeUtf8Text(toFsPath(archive_), "changed"));
        QVERIFY(!recompress(again, system()).has_value());
        QVERIFY(readBytes(toFsPath(archive_)) == bytesOf("changed"));
    }
}

void GuiArchiveChangeTests::badRecompressionsChangeNothing() {
    ChangeSystem full = system();
    full.freeBytes = [this](const QString &) {
        return std::optional<std::uint64_t>(before_.size()); // and nothing for the files
    };
    const auto noRoom = recompress(request({}), full);
    QVERIFY(!noRoom.has_value());
    QVERIFY(QString::fromStdString(noRoom.error().message).contains(QStringLiteral("空间不够")));
    std::stop_source stop;
    stop.request_stop();
    const auto stopped = recompress(request({}), system(), stop.get_token());
    QVERIFY(!stopped.has_value());
    QCOMPARE(stopped.error().code, seedarc::ErrorCode::cancelled);
    QVERIFY(!recompress(request({}), system(), {}, "no such recipe").has_value());
    ChangeRequest taken = request({});
    taken.saveAs = archive_;
    QVERIFY(!recompress(taken, system()).has_value());
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(present(), QStringList{QStringLiteral("备份.sarc")});
}

void GuiArchiveChangeTests::deleteKeyRemoves() {
    const auto window = openWindow(archive_);
    QVERIFY(window != nullptr);
    auto *table = window->findChild<QTableView *>(QStringLiteral("FileList"));
    QPushButton *button = nullptr;
    for (QPushButton *b : window->findChildren<QPushButton *>()) {
        if (b->text() == QStringLiteral("删除")) {
            button = b;
        }
    }
    QVERIFY(button != nullptr && button->isVisible());
    QVERIFY(!button->isEnabled()); // nothing selected
    window->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(window.get()));
    table->setFocus();
    table->selectRow(1); // a.txt
    QVERIFY(button->isEnabled());
    shot(*window, "change-selected");
    QTest::keyClick(table, Qt::Key_Delete);
    QMessageBox *box = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((box = window->findChild<QMessageBox *>()) != nullptr, 30'000);
    QVERIFY(box->text().contains(QStringLiteral("a.txt"))); // asked once, not in the title too
    QVERIFY(!box->text().contains(box->windowTitle()));
    press(*window, QStringLiteral("取消"));
    QVERIFY(!window->isBusy());
    QVERIFY(readBytes(toFsPath(archive_)) == before_);

    table->selectRow(1);
    button->click();
    press(*window, QStringLiteral("删除"));
    auto *banner = window->findChild<TaskBanner *>();
    QTRY_VERIFY_WITH_TIMEOUT(banner->text().contains(QStringLiteral("已删除 1 个文件")), 30'000);
    QCOMPARE(table->model()->rowCount(), 1);
    shot(*window, "change-removed");
    QCOMPARE(contents(archive_).size(), std::size_t{1});
    const auto undo = [&banner]() {
        for (QPushButton *b : banner->findChildren<QPushButton *>()) {
            if (b->text() == QStringLiteral("撤销")) {
                b->click();
                break;
            }
        }
    };
    // Not while another program still copies what was dragged out; then from the menu.
    std::shared_ptr<DragOut> dragged;
    window->setDragger([&dragged](const std::shared_ptr<DragOut> &d) { dragged = d; });
    table->selectAll();
    window->dragOut();
    QVERIFY(dragged != nullptr);
    dragged->setCopying(true);
    undo();
    QVERIFY(!window->isBusy());
    QVERIFY(banner->text().contains(QStringLiteral("还没复制完")));
    dragged->setCopying(false);
    for (QAction *action : window->findChildren<QAction *>()) {
        if (action->text() == QStringLiteral("撤销上次修改")) {
            QVERIFY(action->isEnabled());
            action->trigger();
        }
    }
    QTRY_VERIFY_WITH_TIMEOUT(banner->text().contains(QStringLiteral("已撤销")), 30'000);
    QVERIFY(readBytes(toFsPath(archive_)) == before_);

    // In the search field the key deletes letters.
    table->selectRow(1);
    auto *search = window->findChild<QLineEdit *>(QStringLiteral("SearchEdit"));
    search->setFocus();
    QTest::keyClick(search, Qt::Key_Delete);
    QVERIFY(!window->isBusy());
}

void GuiArchiveChangeTests::droppedFilesAreAdded() {
    const auto window = openWindow(archive_);
    QVERIFY(window != nullptr);
    auto *table = window->findChild<QTableView *>(QStringLiteral("FileList"));
    emit table->activated(table->model()->index(0, 0)); // 照片
    QCOMPARE(table->model()->rowCount(), 1);
    drop(*window, {input_, folder_});
    auto *banner = window->findChild<TaskBanner *>();
    QTRY_VERIFY_WITH_TIMEOUT(
        banner->isVisible() && banner->text().contains(QStringLiteral("已添加 3 个文件")), 30'000);
    QVERIFY(banner->text().contains(QStringLiteral("回收站")));
    QCOMPARE(table->model()->rowCount(), 3); // still in that folder
    shot(*window, "change-added");
    QVERIFY(contents(archive_).at(QStringLiteral("照片/a.txt")) == bytesOf("new a"));

    // Undone from the banner.
    for (QPushButton *b : banner->findChildren<QPushButton *>()) {
        if (b->text() == QStringLiteral("撤销")) {
            b->click();
            break;
        }
    }
    QTRY_VERIFY_WITH_TIMEOUT(banner->text().contains(QStringLiteral("已撤销")), 30'000);
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    QCOMPARE(table->model()->rowCount(), 1);
}

void GuiArchiveChangeTests::windowAsksAboutSameNames() {
    const auto window = openWindow(archive_);
    QVERIFY(window != nullptr);
    drop(*window, {input_});
    press(*window, QStringLiteral("取消"));
    QVERIFY(!window->isBusy());
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    drop(*window, {input_});
    press(*window, QStringLiteral("替换"));
    auto *banner = window->findChild<TaskBanner *>();
    QTRY_VERIFY_WITH_TIMEOUT(banner->text().contains(QStringLiteral("换掉了同名的")), 30'000);
    QVERIFY(contents(archive_).at(QStringLiteral("a.txt")) == bytesOf("new a"));
}

void GuiArchiveChangeTests::windowRechecksRecycleAfterRefreshedConfirmation() {
    const auto window = openWindow(archive_);
    QVERIFY(window != nullptr);
    ChangeSystem s = system();
    s.recycles = [limit = before_.size()](const QString &, std::uint64_t bytes) {
        return bytes <= limit;
    };
    window->setChangeSystem(s);
    drop(*window, {input_});
    QTRY_VERIFY_WITH_TIMEOUT(
        std::ranges::any_of(window->findChildren<QMessageBox *>(),
                            [](const QMessageBox *box) {
                                return box->isVisible() &&
                                       box->windowTitle() == QStringLiteral("包里已经有同名的文件");
                            }),
        30'000);

    QVERIFY(add(request({folder_}), system()).has_value());
    const auto updated = readBytes(toFsPath(archive_));
    QVERIFY(updated && updated->size() > before_.size());
    press(*window, QStringLiteral("替换")); // the old confirmation causes a fresh preflight
    press(*window, QStringLiteral("替换")); // the new archive is too large for the recycle bin
    QTRY_VERIFY_WITH_TIMEOUT(!window->isBusy(), 30'000);
    QVERIFY(readBytes(toFsPath(archive_)) == updated);
    press(*window, QStringLiteral("修改并留下旧包"));

    const QString old = QStringLiteral("备份（修改前）.sarc");
    auto *banner = window->findChild<TaskBanner *>();
    QTRY_VERIFY_WITH_TIMEOUT(banner->text().contains(old), 30'000);
    QVERIFY(readBytes(temp_->fsChild(QStringLiteral("work/") + old)) == updated);
    QVERIFY(contents(archive_).at(QStringLiteral("a.txt")) == bytesOf("new a"));
}

void GuiArchiveChangeTests::windowAsksWithoutRecycleBin() {
    const auto window = openWindow(archive_);
    QVERIFY(window != nullptr);
    ChangeSystem s = system();
    s.recycles = [](const QString &, std::uint64_t) { return false; };
    window->setChangeSystem(s);
    drop(*window, {folder_});
    press(*window, QStringLiteral("取消"));
    QVERIFY(!window->isBusy());
    QVERIFY(readBytes(toFsPath(archive_)) == before_);
    drop(*window, {folder_});
    press(*window, QStringLiteral("修改并留下旧包"));
    auto *banner = window->findChild<TaskBanner *>();
    const QString old = QStringLiteral("备份（修改前）.sarc");
    QTRY_VERIFY_WITH_TIMEOUT(banner->text().contains(old), 30'000);
    QVERIFY(readBytes(temp_->fsChild(QStringLiteral("work/") + old)) == before_);
}

void GuiArchiveChangeTests::droppedArchiveIsAsked() {
    const QString other = temp_->filePath(QStringLiteral("in/other.sarc"));
    fs::copy_file(toFsPath(archive_), toFsPath(other));
    const auto window = openWindow(archive_);
    QVERIFY(window != nullptr);
    drop(*window, {other});
    press(*window, QStringLiteral("加进来"));
    QTRY_VERIFY_WITH_TIMEOUT(
        !window->isBusy() && contents(archive_).contains(QStringLiteral("other.sarc")), 30'000);
    QTRY_VERIFY_WITH_TIMEOUT(!window->isBusy(), 30'000);
    drop(*window, {other});
    press(*window, QStringLiteral("打开它"));
    QTRY_COMPARE_WITH_TIMEOUT(window->openedArchive(), other, 30'000);
}

void GuiArchiveChangeTests::otherFormatsCannotBeAddedTo() {
    const QString zip = temp_->filePath(QStringLiteral("work/x.zip"));
    fs::copy_file(
        toFsPath(QString::fromUtf8(SEEDARC_FOREIGN_FIXTURES_DIR) + QStringLiteral("/tree.zip")),
        toFsPath(zip));
    const auto bytes = readBytes(toFsPath(zip));
    const auto window = openWindow(zip);
    QVERIFY(window != nullptr);
    for (const QPushButton *b : window->findChildren<QPushButton *>()) {
        QVERIFY((b->text() != QStringLiteral("添加") && b->text() != QStringLiteral("删除")) ||
                !b->isVisible());
    }
    drop(*window, {input_});
    press(*window, QStringLiteral("取消"));
    QVERIFY(!window->isBusy());
    QVERIFY(readBytes(toFsPath(zip)) == bytes);
}

QTEST_MAIN(GuiArchiveChangeTests)
#include "gui_archive_change_tests.moc"
