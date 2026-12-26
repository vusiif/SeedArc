// SPDX-License-Identifier: GPL-3.0-or-later
// Explorer's right-click commands (SHELL-001): the list file, the output names, and the quick
// window from the selected paths to the files on disk.
#include "compress_dialog.hpp"
#include "extract_target_dialog.hpp"
#include "operation_runner.hpp"
#include "path_utils.hpp"
#include "progress_details.hpp"
#include "quick_window.hpp"
#include "seedarc/foreign_archive.hpp"
#include "settings_dialog.hpp"
#include "settings_store.hpp"
#include "shell_request.hpp"
#include "test_support.hpp"
#include "theme.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QtTest/QtTest>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

using namespace seedarc::gui;
using namespace seedarc::gui::test_support;

namespace {

constexpr int kTimeoutMs = 30'000;

QString fixture(const char *name) {
    return QString::fromUtf8(SEEDARC_FOREIGN_FIXTURES_DIR) + QLatin1Char('/') +
           QString::fromLatin1(name);
}

QPushButton *button(QWidget &root, const QString &text) {
    for (QPushButton *b : root.findChildren<QPushButton *>()) {
        if (b->text() == text) {
            return b;
        }
    }
    return nullptr;
}

// A quick window with its own settings file, so that the user's is never touched.
struct Quick {
    Quick(ShellAction action, const QStringList &paths, const ScopedTempDir &temp,
          AppSettings settings = {})
        : store(temp.filePath(QStringLiteral("settings.ini"))) {
        settings.compression.tierName = QStringLiteral("fastest");
        window = std::make_unique<QuickWindow>(action, paths, settings, store);
        runner = window->findChild<OperationRunner *>();
        QObject::connect(window.get(), &QuickWindow::closed, window.get(),
                         [this]() { closed = true; });
    }

    [[nodiscard]] bool waitClosed() const {
        return QTest::qWaitFor([this]() { return closed; }, kTimeoutMs) && !window->isVisible();
    }
    // The text it stays open with.
    [[nodiscard]] QString waitResult() const {
        auto *text = window->findChild<QPlainTextEdit *>();
        return QTest::qWaitFor([text]() { return text->isVisible(); }, kTimeoutMs)
                   ? text->toPlainText()
                   : QString();
    }

    SettingsStore store;
    std::unique_ptr<QuickWindow> window;
    OperationRunner *runner = nullptr;
    bool closed = false;
};

// Saved below SEEDARC_GUI_SHOTS when that is set, to be looked at.
void shot(QWidget *widget, const char *name) {
    const QString directory = qEnvironmentVariable("SEEDARC_GUI_SHOTS");
    if (!directory.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(widget->grab().save(QDir(directory).filePath(QString::fromUtf8(name) + ".png")));
    }
}

// The dialog the window asks with; it is a window of its own.
CompressDialog *compressDialog() {
    CompressDialog *found = nullptr;
    (void)QTest::qWaitFor([&found]() {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (auto *dialog = qobject_cast<CompressDialog *>(w);
                dialog != nullptr && dialog->isVisible()) {
                found = dialog;
            }
        }
        return found != nullptr;
    });
    return found;
}

template <typename T> T *named(const QWidget &root, const QString &name) {
    for (T *w : root.findChildren<T *>()) {
        if (w->accessibleName() == name) {
            return w;
        }
    }
    return nullptr;
}

// Runs `act` on the next dialog of type T, once it is visible.
template <typename T> void onDialog(QObject *context, std::function<void(T *)> act) {
    auto *timer = new QTimer(context);
    timer->setInterval(20);
    QObject::connect(timer, &QTimer::timeout, context, [timer, act = std::move(act)]() {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (auto *dialog = qobject_cast<T *>(w); dialog != nullptr && dialog->isVisible()) {
                timer->stop();
                act(dialog);
                return;
            }
        }
    });
    timer->start();
}

// Names, bytes, times and directories; both must exist.
bool sameTree(const fs::path &a, const fs::path &b) {
    const auto left = snapshotTree(a);
    const auto right = snapshotTree(b);
    return fs::is_directory(a) && left && right && !left->files.empty() &&
           left->files == right->files && left->mtimesNs == right->mtimesNs &&
           left->directories == right->directories;
}

bool extractTo(const QString &archive, const QString &target) {
    OperationRunner runner;
    OperationWaiter waiter(runner);
    return runner.startExtract(makeExtractReq(archive, target)) && waiter.wait() &&
           waiter.extractSummary.has_value();
}

} // namespace

class GuiShellTests final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void listFileIsReadOnceAndDeleted();
    void listFileRefusals();
    void outputNames();
    void compressSingleFileAndRename();
    void compressSeveralItemsIntoOneArchive();
    void compressTakesTheNextNameInARace();
    void compressCollidingItemsFails();
    void compressAsZipFromSettings();
    void cancelLeavesNothing();
    void closingAsksThenCancels();
    void detailsOfTheProgress();
    void remainingTimeIsRough();
    void compressDialogRenamesAndStarts();
    void compressDialogStartsFromTheSettings();
    void driveRootAsksForAPlace();
    void extractRoundTripAndRename();
    void extractSeveralKeepsGoingAfterAFailure();
    void extractSeveralShowsTheWhole();
    void extractAsksForThePassword();
    void extractAnswersTheExpansionWarning();
    void extractDialogAsksWhereTo();
    void extractDialogExplains();
    void settingsStoreTheFormat();
    void quickCompressUsesItsOwnSeed();

  private:
    QString gotRecipe_;
};

void GuiShellTests::initTestCase() { applyAppTheme(*qApp, false); }

void GuiShellTests::listFileIsReadOnceAndDeleted() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString list = temp.filePath(QStringLiteral("a.txt"));
    QVERIFY(writeUtf8Text(toFsPath(list), "\xEF\xBB\xBF"
                                          "C:\\数据\\一 二.txt\r\n\r\n"
                                          "D:\\\n\\\\srv\\share\\x\n\\\\?\\C:\\long\\y\n"
                                          "C:\\数据\\一 二.txt"));
    const ShellList got = readShellList(list, temp.path());
    QCOMPARE(got.error, QString());
    QCOMPARE(got.paths,
             (QStringList{QStringLiteral("C:/数据/一 二.txt"), QStringLiteral("D:/"),
                          QStringLiteral("//srv/share/x"), QStringLiteral("C:/long/y")}));
    QVERIFY(!QFile::exists(list));

    QCOMPARE(parseShellAction(QStringLiteral("extract-quick")), ShellAction::ExtractQuick);
    QVERIFY(!parseShellAction(QStringLiteral("delete")).has_value());
    QVERIFY(!parseShellAction(QString()).has_value());
}

void GuiShellTests::listFileRefusals() {
    ScopedTempDir temp;
    ScopedTempDir other;
    QVERIFY(temp.isValid() && other.isValid());
    const auto refuse = [&temp](std::string_view text) {
        const QString list = temp.filePath(QStringLiteral("bad.txt"));
        return writeUtf8Text(toFsPath(list), text) && [&]() {
            const ShellList got = readShellList(list, temp.path());
            return !got.error.isEmpty() && got.paths.isEmpty() && !QFile::exists(list);
        }();
    };
    QVERIFY(refuse(""));
    QVERIFY(refuse("\r\n\n"));
    QVERIFY(refuse("a.txt"));
    QVERIFY(refuse("C:a.txt"));
    QVERIFY(refuse("\\a.txt"));
    QVERIFY(refuse("C:\\ok.txt\n..\\a.txt")); // one bad line refuses all
    QVERIFY(refuse("\\\\.\\PhysicalDrive0"));
    QVERIFY(refuse("\\\\?\\GLOBALROOT\\x"));
    QVERIFY(refuse("C:\\a.txt:stream"));
    QVERIFY(refuse("C:\\a\tb"));
    QVERIFY(refuse("C:\\\xFF\xFE"));
    QVERIFY(refuse(std::string("C:\\") + std::string(40'000, 'a')));
    std::string many;
    for (int i = 0; i <= 100'000; ++i) {
        many += "C:\\" + std::to_string(i) + "\n";
    }
    QVERIFY(refuse(many));
    QVERIFY(refuse(std::string(32 * 1024 * 1024 + 1, '\n')));

    // Outside the directory (also below it): refused and left alone.
    const QString outside = other.filePath(QStringLiteral("a.txt"));
    const QString below = temp.filePath(QStringLiteral("sub/a.txt"));
    for (const QString &path : {outside, below}) {
        QVERIFY(writeUtf8Text(toFsPath(path), "C:\\a.txt"));
        QVERIFY(!readShellList(path, temp.path()).error.isEmpty());
        QVERIFY(QFile::exists(path));
    }
    QVERIFY(!readShellList(temp.filePath(QStringLiteral("none.txt")), temp.path()).error.isEmpty());
    QVERIFY(!readShellList(temp.filePath(QStringLiteral("sub")), temp.path()).error.isEmpty());
    QVERIFY(!readShellList(QStringLiteral("a.txt"), temp.path()).error.isEmpty());
}

void GuiShellTests::outputNames() {
    const auto stem = [](const char *path) {
        return extractOutputPlace(QString::fromUtf8(path)).stem;
    };
    QCOMPARE(stem("C:/x/a.sarc"), QStringLiteral("a"));
    QCOMPARE(stem("C:/x/a.tar.gz"), QStringLiteral("a"));
    QCOMPARE(stem("C:/x/v1.2.TGZ"), QStringLiteral("v1.2"));
    QCOMPARE(stem("C:/x/b.part01.rar"), QStringLiteral("b"));
    QCOMPARE(stem("C:/x/b.rar"), QStringLiteral("b"));
    QCOMPARE(stem("C:/x/图.jpg"), QStringLiteral("图"));
    QCOMPARE(stem("C:/x/noext"), QStringLiteral("noext"));
    QCOMPARE(stem("C:/x/a. .zip"), QStringLiteral("a"));
    QCOMPARE(stem("C:/x/con.zip"), QStringLiteral("_con"));
    QCOMPARE(extractOutputPlace(QStringLiteral("C:/x/a.zip")).directory, QStringLiteral("C:/x"));

    const auto one = compressOutputPlace({QStringLiteral("C:/x/a.txt")});
    QVERIFY(one.has_value());
    QCOMPARE(one->stem, QStringLiteral("a.txt"));
    const auto several =
        compressOutputPlace({QStringLiteral("C:/x/a.txt"), QStringLiteral("C:/x/b")});
    QVERIFY(several.has_value());
    QCOMPARE(several->stem, QStringLiteral("x"));
    QCOMPARE(several->directory, QStringLiteral("C:/x"));
    const auto atRoot = compressOutputPlace({QStringLiteral("C:/a"), QStringLiteral("C:/b")});
    QVERIFY(atRoot.has_value());
    QCOMPARE(atRoot->stem, QStringLiteral("归档"));
    QVERIFY(!compressOutputPlace({QStringLiteral("D:/")}).has_value());
    QVERIFY(!compressOutputPlace({QStringLiteral("//srv/share")}).has_value());

    const auto onShare = compressOutputPlace({QStringLiteral("//srv/share/a")});
    QVERIFY(onShare.has_value());
    QCOMPARE(onShare->stem, QStringLiteral("a"));

    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const OutputPlace place{temp.path(), QStringLiteral("100%1")};
    const auto name = [&place]() {
        return fromFsPath(toFsPath(freeOutputPath(place, QStringLiteral(".sarc"))).filename());
    };
    QCOMPARE(name(), QStringLiteral("100%1.sarc"));
    QVERIFY(writeUtf8Text(temp.fsChild(QStringLiteral("100%1.sarc")), "x"));
    QCOMPARE(name(), QStringLiteral("100%1 (2).sarc"));
    fs::create_directory(temp.fsChild(QStringLiteral("100%1 (2).sarc")));
    QCOMPARE(name(), QStringLiteral("100%1 (3).sarc"));

    const QStringList set{QStringLiteral("C:/v.part2.rar"), QStringLiteral("C:/v.part1.rar"),
                          QStringLiteral("C:/w.part2.rar"), QStringLiteral("C:/z.zip")};
    QCOMPARE(withoutFollowingVolumes(set), (QStringList{set[1], set[2], set[3]}));
    // Without its first volume a set is still one archive; another folder's is another one.
    const QStringList later{QStringLiteral("C:/v.part3.rar"), QStringLiteral("C:/V.PART2.rar"),
                            QStringLiteral("C:/x/v.part2.rar"), QStringLiteral("C:/w.part2.rar")};
    QCOMPARE(withoutFollowingVolumes(later), (QStringList{later[0], later[2], later[3]}));
    QCOMPARE(withoutFollowingVolumes({later[1]}), QStringList{later[1]});
}

void GuiShellTests::compressSingleFileAndRename() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.filePath(QStringLiteral("一 二.txt"));
    QVERIFY(writeUtf8Text(toFsPath(file), "hello"));
    const QString first = file + QStringLiteral(".sarc");
    QVERIFY(writeUtf8Text(toFsPath(first), "taken"));

    Quick q(ShellAction::CompressQuick, {file}, temp);
    q.window->start();
    QVERIFY(q.waitClosed());
    QCOMPARE(q.window->exitCode(), 0);

    const QString second = temp.filePath(QStringLiteral("一 二.txt (2).sarc"));
    QVERIFY(QFile::exists(second));
    QCOMPARE(readBytes(toFsPath(first))->size(), std::size_t{5}); // never overwritten
    const QString out = temp.filePath(QStringLiteral("out"));
    QVERIFY(extractTo(second, out));
    QCOMPARE(readBytes(toFsPath(out) / toFsPath(QStringLiteral("一 二.txt"))),
             readBytes(toFsPath(file)));
    QCOMPARE(q.store.loadRecentArchives().size(), qsizetype{1});
}

void GuiShellTests::compressSeveralItemsIntoOneArchive() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const fs::path box = temp.fsChild(QStringLiteral("box"));
    QVERIFY(writeUtf8Text(box / "a.txt", "a"));
    QVERIFY(writeUtf8Text(box / "dir" / "b.txt", "b"));

    Quick q(ShellAction::CompressQuick,
            {temp.filePath(QStringLiteral("box/a.txt")), temp.filePath(QStringLiteral("box/dir"))},
            temp);
    q.window->start();
    QVERIFY(q.waitClosed());
    QCOMPARE(q.window->exitCode(), 0);
    // Out of the folder it was written into, which then is what was packed.
    const QString archive = temp.filePath(QStringLiteral("moved.sarc"));
    QVERIFY(QFile::rename(temp.filePath(QStringLiteral("box/box.sarc")), archive));
    const QString out = temp.filePath(QStringLiteral("out"));
    QVERIFY(extractTo(archive, out));
    QVERIFY(sameTree(toFsPath(out), box));
}

// The name is picked, then taken before the archive is published.
void GuiShellTests::compressTakesTheNextNameInARace() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.filePath(QStringLiteral("a.bin"));
    QVERIFY(writeBytes(toFsPath(file), makeDeterministicBytes(8U << 20U, 1)));
    Quick q(ShellAction::CompressQuick, {file}, temp);
    q.window->start();
    QVERIFY(writeUtf8Text(temp.fsChild(QStringLiteral("a.bin.sarc")), "taken"));
    QVERIFY(q.waitClosed());
    QCOMPARE(q.window->exitCode(), 0);
    QCOMPARE(readBytes(temp.fsChild(QStringLiteral("a.bin.sarc")))->size(), std::size_t{5});
    QVERIFY(QFile::exists(temp.filePath(QStringLiteral("a.bin (2).sarc"))));
    QVERIFY(!hasSeedarcTempLeftovers(temp.fsPath()));
}

// Two items of one name clash inside the archive: a failure, not a reason to rename the output.
void GuiShellTests::compressCollidingItemsFails() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(writeUtf8Text(temp.fsChild(QStringLiteral("p/a.txt")), "1"));
    QVERIFY(writeUtf8Text(temp.fsChild(QStringLiteral("q/a.txt")), "2"));
    Quick q(ShellAction::CompressQuick,
            {temp.filePath(QStringLiteral("p/a.txt")), temp.filePath(QStringLiteral("q/a.txt"))},
            temp);
    q.window->start();
    QVERIFY(!q.waitResult().isEmpty());
    shot(q.window.get(), "quick-failed");
    QCOMPARE(q.window->exitCode(), 1);
    QVERIFY(!QFile::exists(temp.filePath(QStringLiteral("p/p.sarc"))));
    QVERIFY(!hasSeedarcTempLeftovers(temp.fsChild(QStringLiteral("p"))));
}

void GuiShellTests::compressAsZipFromSettings() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.filePath(QStringLiteral("a.txt"));
    QVERIFY(writeUtf8Text(toFsPath(file), "zip me"));
    AppSettings settings;
    settings.shell.archiveFormat = QStringLiteral("zip");
    Quick q(ShellAction::CompressQuick, {file}, temp, settings);
    q.window->start();
    QVERIFY(q.waitClosed());
    QCOMPARE(q.window->exitCode(), 0);
    const auto listing =
        seedarc::experimental::list_foreign_archive(temp.fsChild(QStringLiteral("a.txt.zip")));
    QVERIFY(listing.has_value());
    QCOMPARE(listing->entries.size(), std::size_t{1});
}

void GuiShellTests::cancelLeavesNothing() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.filePath(QStringLiteral("a.bin"));
    QVERIFY(writeBytes(toFsPath(file), makeDeterministicBytes(48U << 20U, 1)));
    Quick q(ShellAction::CompressQuick, {file}, temp);
    // Once data is being encoded, so the temporary output exists.
    bool clicked = false;
    connect(q.runner, &OperationRunner::progressChanged, q.window.get(),
            [&](seedarc::experimental::ProgressPhase phase) {
                if (phase == seedarc::experimental::ProgressPhase::encoding && !clicked) {
                    clicked = true;
                    shot(q.window.get(), "quick-running");
                    button(*q.window, QStringLiteral("取消"))->click();
                }
            });
    q.window->start();
    QVERIFY(q.waitClosed());
    QVERIFY(clicked);
    QCOMPARE(q.window->exitCode(), 1);
    QVERIFY(!QFile::exists(file + QStringLiteral(".sarc")));
    QVERIFY(!hasSeedarcTempLeftovers(temp.fsPath()));
}

void GuiShellTests::detailsOfTheProgress() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.filePath(QStringLiteral("大文件.bin"));
    QVERIFY(writeBytes(toFsPath(file), makeDeterministicBytes(48U << 20U, 1)));
    AppSettings settings;
    settings.shell.recipeOrSeed = QStringLiteral("solid/lzma2-5-sdk/g1-r0/frame-whole/dedup");
    Quick q(ShellAction::CompressQuick, {file}, temp, settings);
    auto *details = q.window->findChild<ProgressDetails *>();
    QVERIFY(details->isHidden());
    // The real thing: the only frame reports from inside, and names the file.
    int inside = 0;
    QStringList named;
    connect(q.runner, &OperationRunner::progressDetailed, q.window.get(),
            [&](const OperationProgress &p) {
                if (p.phase != seedarc::experimental::ProgressPhase::encoding) {
                    return;
                }
                inside += p.done != 0 && p.done != p.total ? 1 : 0;
                if (inside == 12) {
                    shot(q.window.get(), "quick-details");
                }
                for (const auto &f : p.files) {
                    named += f.path;
                }
            });
    q.window->start();
    const int before = q.window->height();
    button(*q.window, QStringLiteral("详细信息"))->click();
    QVERIFY(details->isVisible());
    QVERIFY(q.window->height() > before);
    QVERIFY(q.store.loadProgressDetails()); // the next window opens with them
    QVERIFY(q.waitClosed());
    QVERIFY(inside >= 4);
    named.removeDuplicates();
    QCOMPARE(named, QStringList{QStringLiteral("大文件.bin")});

    // Several files at once, as they look.
    ProgressDetails alone;
    alone.resize(460, alone.sizeHint().height());
    alone.show();
    OperationProgress p;
    p.phase = seedarc::experimental::ProgressPhase::encoding;
    p.done = quint64{900} << 20;
    p.total = quint64{2000} << 20;
    p.filesDone = 12;
    p.filesTotal = 340;
    p.files = {{QStringLiteral("视频/很长的名字/2026-12-20 家里的录像.mp4"), quint64{300} << 20,
                quint64{800} << 20},
               {QStringLiteral("视频/很长的名字/2026-12-20 家里的录像.mp4"), quint64{400} << 20,
                quint64{800} << 20}, // another thread in the same file
               {QStringLiteral("a.txt"), 10, 2048}};
    alone.setProgress(p);
    const auto texts = [&alone]() {
        QStringList out;
        for (const auto *label : alone.findChildren<QLabel *>()) {
            if (label->isVisible()) {
                out += label->text();
            }
        }
        return out;
    };
    QTRY_VERIFY(texts().contains(QStringLiteral("已完成 12 / 340 个文件")));
    QVERIFY(texts().contains(QStringLiteral("50%"))); // one line, the furthest
    QVERIFY(texts().contains(QStringLiteral("a.txt")));
    const auto bars = [&alone]() {
        return std::ranges::count_if(alone.findChildren<QProgressBar *>(),
                                     [](const QProgressBar *b) { return b->isVisible(); });
    };
    QCOMPARE(bars(), 1); // none for the small file
    p.files.clear();
    for (int i = 0; i < 7; ++i) {
        p.files.append({QStringLiteral("f%1").arg(i), 0, 5});
    }
    alone.setProgress(p);
    QTRY_VERIFY(texts().contains(QStringLiteral("另外还有 3 个文件同时在处理")));
    QCOMPARE(bars(), 0);
}

void GuiShellTests::remainingTimeIsRough() {
    QCOMPARE(remainingText(3), QStringLiteral("马上就好"));
    QCOMPARE(remainingText(31), QStringLiteral("大约还剩 40 秒"));
    QCOMPARE(remainingText(60), QStringLiteral("大约还剩 1 分钟"));
    QCOMPARE(remainingText(200), QStringLiteral("大约还剩 4 分钟"));
    QCOMPARE(remainingText(3600), QStringLiteral("大约还剩 1 小时"));
    QCOMPARE(remainingText(5000), QStringLiteral("大约还剩 1 小时 20 分钟"));
    RateMeter rate;
    rate.add(0, 0);
    rate.add(500, 1000);
    QVERIFY(!rate.rate()); // too early
    rate.add(4000, 8000);
    QCOMPARE(rate.rate(), std::optional<double>(2000.0));
    for (int s = 5; s <= 60; ++s) { // slower from here: the early speed is forgotten
        rate.add(s * 1000, 8000 + static_cast<quint64>(s) * 100);
    }
    QCOMPARE(rate.rate(), std::optional<double>(100.0));
}

void GuiShellTests::closingAsksThenCancels() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.filePath(QStringLiteral("a.bin"));
    QVERIFY(writeBytes(toFsPath(file), makeDeterministicBytes(48U << 20U, 1)));
    Quick q(ShellAction::CompressQuick, {file}, temp);
    q.window->start();
    q.window->close();
    QVERIFY(q.window->isVisible()); // asks first
    auto *box = q.window->findChild<QMessageBox *>();
    QVERIFY(box != nullptr);
    button(*box, QStringLiteral("取消并关闭"))->click();
    QVERIFY(q.waitClosed());
    QVERIFY(!q.runner->isRunning());
    QVERIFY(!QFile::exists(file + QStringLiteral(".sarc")));
    QVERIFY(!hasSeedarcTempLeftovers(temp.fsPath()));
}

void GuiShellTests::compressDialogRenamesAndStarts() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.filePath(QStringLiteral("a.txt"));
    QVERIFY(writeUtf8Text(toFsPath(file), "dialog"));
    QVERIFY(writeUtf8Text(temp.fsChild(QStringLiteral("b.7z")), "taken"));
    {
        Quick q(ShellAction::CompressDialog, {file}, temp);
        q.window->start();
        CompressDialog *dialog = compressDialog();
        QVERIFY(dialog != nullptr);
        QVERIFY(!q.runner->isRunning() && !q.window->isVisible()); // waits for the user
        auto *name = named<QLineEdit>(*dialog, QStringLiteral("名称"));
        QCOMPARE(name->text(), QStringLiteral("a.txt"));
        name->selectAll();
        QTest::keyClicks(name, QStringLiteral("b.7z")); // picks 7z; the name is taken
        button(*dialog, QStringLiteral("开始压缩"))->click();
        QVERIFY(q.window->isVisible());
        QVERIFY(q.waitClosed());
        QCOMPARE(q.window->exitCode(), 0);
        QVERIFY(
            seedarc::experimental::list_foreign_archive(temp.fsChild(QStringLiteral("b (2).7z")))
                .has_value());
    }
    // What was added in the dialog is compressed too.
    {
        const QString more = temp.filePath(QStringLiteral("more"));
        QVERIFY(QDir().mkpath(more));
        QVERIFY(writeUtf8Text(toFsPath(more) / "c.txt", "added"));
        Quick q(ShellAction::CompressDialog, {file}, temp);
        q.window->start();
        CompressDialog *dialog = compressDialog();
        QVERIFY(dialog != nullptr);
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(more)});
        QDragEnterEvent entered(QPointF(20, 20), Qt::CopyAction, &mime, Qt::LeftButton,
                                Qt::NoModifier);
        QCoreApplication::sendEvent(dialog, &entered);
        QDropEvent dropped(QPointF(20, 20), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(dialog, &dropped);
        auto *list = dialog->findChild<QListWidget *>();
        QTRY_COMPARE(list->count(), 2);
        auto *name = named<QLineEdit>(*dialog, QStringLiteral("名称"));
        name->selectAll();
        QTest::keyClicks(name, QStringLiteral("both.zip"));
        button(*dialog, QStringLiteral("开始压缩"))->click();
        QVERIFY(q.waitClosed());
        const auto made =
            seedarc::experimental::list_foreign_archive(temp.fsChild(QStringLiteral("both.zip")));
        QVERIFY(made.has_value());
        QVERIFY(std::ranges::any_of(made->entries,
                                    [](const auto &entry) { return entry.path == "more/c.txt"; }));
        QVERIFY(std::ranges::any_of(made->entries,
                                    [](const auto &entry) { return entry.path == "a.txt"; }));
    }
    // Giving up writes nothing and shows no other window.
    Quick q(ShellAction::CompressDialog, {file}, temp);
    q.window->start();
    CompressDialog *dialog = compressDialog();
    QVERIFY(dialog != nullptr);
    dialog->close();
    QVERIFY(q.waitClosed());
    QCOMPARE(q.window->exitCode(), 1);
    QVERIFY(!QFile::exists(temp.filePath(QStringLiteral("a.txt.sarc"))));
}

// The format and the Seed of the right-click commands, which 直接压缩 uses unasked.
void GuiShellTests::compressDialogStartsFromTheSettings() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.filePath(QStringLiteral("a.txt"));
    QVERIFY(writeUtf8Text(toFsPath(file), "dialog"));
    AppSettings settings;
    settings.shell.archiveFormat = QStringLiteral("zip");
    {
        Quick q(ShellAction::CompressDialog, {file}, temp, settings);
        q.window->start();
        CompressDialog *dialog = compressDialog();
        QVERIFY(dialog != nullptr);
        QCOMPARE(named<QComboBox>(*dialog, QStringLiteral("格式"))->currentText(),
                 QStringLiteral(".zip"));
    } // the dialog goes with the window
    for (const QWidget *w : QApplication::topLevelWidgets()) {
        QVERIFY(qobject_cast<const CompressDialog *>(w) == nullptr);
    }

    settings.shell.archiveFormat = QStringLiteral("sarc");
    settings.shell.recipeOrSeed = QStringLiteral("0x00048565");
    Quick q(ShellAction::CompressDialog, {file}, temp, settings);
    q.window->start();
    CompressDialog *dialog = compressDialog();
    QVERIFY(dialog != nullptr);
    QCOMPARE(named<QLineEdit>(*dialog, QStringLiteral("Seed 或配方"))->text(),
             QStringLiteral("0x00048565"));
}

void GuiShellTests::driveRootAsksForAPlace() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    Quick one(ShellAction::CompressQuick, {QStringLiteral("C:/")}, temp);
    one.window->start();
    QVERIFY(!one.runner->isRunning());
    CompressDialog *dialog = compressDialog();
    QVERIFY(dialog != nullptr);
    shot(dialog, "quick-drive");
    dialog->close();
    QVERIFY(one.waitClosed());
    QCOMPARE(one.window->exitCode(), 1);

    Quick several(ShellAction::CompressQuick, {QStringLiteral("C:/"), QStringLiteral("D:/")}, temp);
    several.window->start();
    QVERIFY(!several.waitResult().isEmpty());
}

void GuiShellTests::extractRoundTripAndRename() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const fs::path source = temp.fsChild(QStringLiteral("src"));
    QVERIFY(writeUtf8Text(source / "a.txt", "a"));
    QVERIFY(writeUtf8Text(source / "sub" / "b.txt", "b"));
    Quick pack(ShellAction::CompressQuick, {fromFsPath(source)}, temp);
    pack.window->start();
    QVERIFY(pack.waitClosed());

    Quick q(ShellAction::ExtractQuick, {temp.filePath(QStringLiteral("src.sarc"))}, temp);
    q.window->start();
    QVERIFY(q.waitClosed());
    QCOMPARE(q.window->exitCode(), 0);
    // "src" is the source itself.
    QVERIFY(sameTree(temp.fsChild(QStringLiteral("src (2)")), source));
}

void GuiShellTests::extractSeveralKeepsGoingAfterAFailure() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString bad = temp.filePath(QStringLiteral("bad.zip"));
    QVERIFY(writeUtf8Text(toFsPath(bad), "not an archive"));
    const QString good = temp.filePath(QStringLiteral("tree.tar.gz"));
    QVERIFY(QFile::copy(fixture("tree.tar.gz"), good));
    Quick q(ShellAction::ExtractQuick, {bad, good}, temp);
    q.window->start();
    const QString result = q.waitResult();
    QVERIFY(result.contains(QStringLiteral("bad.zip：这个文件不是压缩包，或者已经损坏。")));
    QVERIFY(result.contains(QStringLiteral("详细信息：")));
    QCOMPARE(q.window->exitCode(), 1);
    QVERIFY(QFile::exists(temp.filePath(QStringLiteral("tree/a.txt"))));
    QVERIFY(!QFile::exists(temp.filePath(QStringLiteral("bad"))));
}

void GuiShellTests::extractSeveralShowsTheWhole() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    QStringList archives;
    for (int i = 0; i < 2; ++i) {
        const QString file = temp.filePath(QStringLiteral("f%1.bin").arg(i));
        QVERIFY(writeBytes(toFsPath(file), makeDeterministicBytes(20U << 20U, 1U + i)));
        Quick pack(ShellAction::CompressQuick, {file}, temp);
        QVERIFY(pack.window->findChildren<QProgressBar *>().size() > 0);
        pack.window->start();
        QVERIFY(pack.waitClosed());
        archives += file + QStringLiteral(".sarc");
    }
    Quick q(ShellAction::ExtractQuick, archives, temp);
    QProgressBar *whole = nullptr;
    for (auto *bar : q.window->findChildren<QProgressBar *>()) {
        whole = bar->accessibleName() == QStringLiteral("总进度") ? bar : whole;
    }
    QVERIFY(whole != nullptr);
    q.store.recordProgressDetails(true);
    QList<int> seen;
    connect(q.runner, &OperationRunner::progressChanged, q.window.get(), [&]() {
        seen += whole->value();
        if (seen.size() == 3) {
            shot(q.window.get(), "quick-several");
        }
    });
    q.window->start();
    QVERIFY(q.waitClosed());
    QVERIFY(std::ranges::is_sorted(seen));
    QVERIFY(std::ranges::any_of(seen, [](int v) { return v >= 450 && v <= 550; }));
    QCOMPARE(seen.last(), 1000);
}

void GuiShellTests::extractAsksForThePassword() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString archive = temp.filePath(QStringLiteral("e.zip"));
    QVERIFY(QFile::copy(fixture("enc-aes.zip"), archive));
    Quick q(ShellAction::ExtractQuick, {archive}, temp);
    int asked = 0;
    onDialog<QInputDialog>(q.window.get(), [&](QInputDialog *first) {
        ++asked;
        QCOMPARE(first->windowTitle(), QStringLiteral("需要密码"));
        onDialog<QInputDialog>(q.window.get(), [&asked, first](QInputDialog *second) {
            Q_UNUSED(first);
            ++asked;
            QCOMPARE(second->windowTitle(), QStringLiteral("密码不正确"));
            second->setTextValue(QStringLiteral("pw"));
            second->accept();
        });
        first->setTextValue(QStringLiteral("nope"));
        first->accept();
    });
    q.window->start();
    QVERIFY(q.waitClosed());
    QCOMPARE(asked, 2);
    QCOMPARE(q.window->exitCode(), 0);
    QVERIFY(fs::is_directory(temp.fsChild(QStringLiteral("e"))));

    // Giving up says so and leaves nothing.
    Quick no(ShellAction::ExtractQuick, {archive}, temp);
    onDialog<QInputDialog>(no.window.get(), [](QInputDialog *dialog) { dialog->reject(); });
    no.window->start();
    QVERIFY(no.waitResult().contains(QStringLiteral("需要密码")));
    QVERIFY(!QFile::exists(temp.filePath(QStringLiteral("e (2)"))));
}

void GuiShellTests::extractAnswersTheExpansionWarning() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.filePath(QStringLiteral("a.txt"));
    QVERIFY(writeUtf8Text(toFsPath(file), "small"));
    Quick pack(ShellAction::CompressQuick, {file}, temp);
    pack.window->start();
    QVERIFY(pack.waitClosed());

    const auto run = [&temp](const QString &answer) {
        Quick q(ShellAction::ExtractQuick, {temp.filePath(QStringLiteral("a.txt.sarc"))}, temp);
        q.runner->setExpansionPredicate([](std::uint64_t, std::uint64_t) { return true; });
        onDialog<QMessageBox>(q.window.get(),
                              [answer](QMessageBox *box) { button(*box, answer)->click(); });
        q.window->start();
        return q.waitClosed() ? q.window->exitCode() : -1;
    };
    const QString out = temp.filePath(QStringLiteral("a.txt (2)"));
    QCOMPARE(run(QStringLiteral("取消解压")), 1);
    QVERIFY(!QFile::exists(out));
    QCOMPARE(run(QStringLiteral("继续解压")), 0);
    QVERIFY(QFile::exists(out + QStringLiteral("/a.txt")));
    QVERIFY(!hasSeedarcTempLeftovers(temp.fsPath()));
}

void GuiShellTests::settingsStoreTheFormat() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const SettingsStore store(temp.filePath(QStringLiteral("s.ini")));
    SettingsDialog dialog(store.load());
    QComboBox *combo = nullptr;
    for (QComboBox *c : dialog.findChildren<QComboBox *>()) {
        if (c->accessibleName() == QStringLiteral("右键“直接压缩”存成")) {
            combo = c;
        }
    }
    QVERIFY(combo != nullptr);
    QCOMPARE(combo->currentData().toString(), QStringLiteral("sarc"));
    combo->setCurrentIndex(combo->findData(QStringLiteral("7z")));
    store.save(dialog.settings());
    QCOMPARE(store.load().shell.archiveFormat, QStringLiteral("7z"));

    AppSettings bad;
    bad.shell.archiveFormat = QStringLiteral("rar");
    store.save(bad);
    QCOMPARE(store.load().shell.archiveFormat, QStringLiteral("sarc"));
}

void GuiShellTests::extractDialogAsksWhereTo() {
    QCOMPARE(parseShellAction(QStringLiteral("extract-dialog")), ShellAction::ExtractDialog);
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const QString archive = temp.filePath(QStringLiteral("tree.zip"));
    QVERIFY(QFile::copy(fixture("tree.zip"), archive));
    fs::create_directory(temp.fsChild(QStringLiteral("tree")));
    fs::create_directory(temp.fsChild(QStringLiteral("elsewhere")));

    // One archive: its folder can be moved and renamed.
    {
        Quick q(ShellAction::ExtractDialog, {archive}, temp);
        onDialog<QDialog>(q.window.get(), [&temp](QDialog *dialog) {
            for (QLineEdit *edit : dialog->findChildren<QLineEdit *>()) {
                if (edit->accessibleName() == QStringLiteral("保存到")) {
                    edit->setText(temp.filePath(QStringLiteral("elsewhere")));
                } else {
                    QCOMPARE(edit->text(), QStringLiteral("tree (2)"));
                    edit->setText(QStringLiteral("新"));
                }
            }
            button(*dialog, QStringLiteral("开始解压"))->click();
        });
        q.window->start();
        QVERIFY(q.waitClosed());
        QCOMPARE(q.window->exitCode(), 0);
        QVERIFY(QFile::exists(temp.filePath(QStringLiteral("elsewhere/新/a.txt"))));
    }
    // Giving up extracts nothing.
    {
        Quick q(ShellAction::ExtractDialog, {archive}, temp);
        onDialog<QDialog>(q.window.get(), [](QDialog *dialog) { dialog->reject(); });
        q.window->start();
        QVERIFY(q.waitClosed());
        QCOMPARE(q.window->exitCode(), 1);
        QVERIFY(!QFile::exists(temp.filePath(QStringLiteral("tree (2)"))));
    }
    // Several: one folder for all, a folder of its name for each.
    {
        const QString other = temp.filePath(QStringLiteral("b.zip"));
        QVERIFY(QFile::copy(fixture("tree.zip"), other));
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        Quick q(ShellAction::ExtractDialog, {archive, other}, temp);
        onDialog<QFileDialog>(q.window.get(), [&temp](QFileDialog *dialog) {
            dialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"))
                ->setText(temp.filePath(QStringLiteral("elsewhere")));
            QMetaObject::invokeMethod(dialog, "accept");
        });
        q.window->start();
        QVERIFY2(q.waitClosed(),
                 qPrintable(q.window->findChild<QPlainTextEdit *>()->toPlainText()));
        QCOMPARE(q.window->exitCode(), 0);
        QVERIFY(QFile::exists(temp.filePath(QStringLiteral("elsewhere/tree/a.txt"))));
        QVERIFY(QFile::exists(temp.filePath(QStringLiteral("elsewhere/b/a.txt"))));
    }
}

void GuiShellTests::extractDialogExplains() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    fs::create_directory(temp.fsChild(QStringLiteral("有了")));
    ExtractTargetDialog dialog(QStringLiteral("解压“照片.zip”"), temp.path(),
                               QStringLiteral("照片"));
    dialog.show();
    QPushButton *go = button(dialog, QStringLiteral("开始解压"));
    auto *name = named<QLineEdit>(dialog, QStringLiteral("文件夹名称"));
    auto *folder = named<QLineEdit>(dialog, QStringLiteral("保存到"));
    QVERIFY(go->isEnabled());
    shot(&dialog, "extract-dialog");
    for (const char *bad : {"", "a/b", "..", "CON", "x."}) {
        name->setText(QString::fromUtf8(bad));
        QVERIFY2(!go->isEnabled(), bad);
        dialog.accept();
        QVERIFY2(dialog.isVisible(), bad);
        QCoreApplication::processEvents(); // the explanation squeezes nothing
        QVERIFY2(folder->height() >= folder->sizeHint().height(), bad);
        QVERIFY2(folder->parentWidget()->height() >= folder->height(), bad);
    }
    shot(&dialog, "extract-dialog-wrong");
    // A taken name is stepped over, never written into.
    name->setText(QStringLiteral("有了"));
    QVERIFY(go->isEnabled());
    QCOMPARE(dialog.targetDirectory(),
             QDir::toNativeSeparators(temp.filePath(QStringLiteral("有了 (2)"))));
    folder->setText(temp.filePath(QStringLiteral("没有")));
    QVERIFY(!go->isEnabled());
    folder->setText(QStringLiteral("not absolute"));
    QVERIFY(!go->isEnabled());
}

// The Seed set for 直接压缩 is what the archive records, not the default tier's.
void GuiShellTests::quickCompressUsesItsOwnSeed() {
    ScopedTempDir temp;
    QVERIFY(temp.isValid());
    const auto own = resolveCompressionConfig({.tierName = QStringLiteral("smaller")});
    const auto fallback = resolveCompressionConfig({.tierName = QStringLiteral("fastest")});
    QVERIFY(own.valid && own.canonicalSeed && own.canonicalSeed != fallback.canonicalSeed);

    // Set in the settings; an invalid Seed is not taken over.
    const SettingsStore store(temp.filePath(QStringLiteral("s.ini")));
    SettingsDialog dialog(store.load());
    QLineEdit *edit = nullptr;
    for (QLineEdit *e : dialog.findChildren<QLineEdit *>()) {
        if (e->accessibleName() == QStringLiteral("右键“直接压缩”使用")) {
            edit = e;
        }
    }
    QVERIFY(edit != nullptr);
    for (const QString &text : {formatSeedHex(*own.canonicalSeed), QStringLiteral("nonsense")}) {
        edit->setText(text);
        emit edit->editingFinished();
    }
    store.save(dialog.settings());
    AppSettings settings = store.load();
    QCOMPARE(settings.shell.recipeOrSeed, formatSeedHex(*own.canonicalSeed));
    QVERIFY(settings.compression == SettingsStore::factoryDefaults().compression);

    const QString file = temp.filePath(QStringLiteral("a.txt"));
    QVERIFY(writeUtf8Text(toFsPath(file), "seeded"));
    const auto seedOf = [&](const AppSettings &with, const char *name) {
        Quick q(ShellAction::CompressQuick, {file}, temp, with);
        q.window->start();
        QVERIFY(q.waitClosed());
        const auto description =
            seedarc::experimental::describe_archive(temp.fsChild(QString::fromUtf8(name)));
        QVERIFY(description.has_value());
        gotRecipe_ = fromArchivePath(description->generations.front().recipe);
    };
    seedOf(settings, "a.txt.sarc");
    QCOMPARE(gotRecipe_, own.effectiveRecipe);
    settings.shell.recipeOrSeed.clear();
    seedOf(settings, "a.txt (2).sarc");
    QCOMPARE(gotRecipe_, fallback.effectiveRecipe);

    // zip has no Seed: neither this one nor a custom default stands in its way.
    settings.shell.archiveFormat = QStringLiteral("zip");
    settings.shell.recipeOrSeed = own.effectiveRecipe;
    settings.compression.customRecipeOrSeed = own.effectiveRecipe;
    QVERIFY(shellCompression(settings).customRecipeOrSeed.isEmpty());
}

QTEST_MAIN(GuiShellTests)
#include "gui_shell_tests.moc"
