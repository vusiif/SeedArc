// SPDX-License-Identifier: GPL-3.0-or-later
// The redesigned window (GUI-006) driven as a user would: open, look around, extract. Its settings
// live in a temporary file, never in the user's own.
//
// With SEEDARC_GUI_SHOTS set to a directory, every state worth looking at is saved there as an
// image; run it with QT_QPA_PLATFORM=windows for the real fonts. Nothing moves in these tests but
// the one about that, unless SEEDARC_GUI_NO_ANIMATIONS is set to 0.
#include "app_window.hpp"
#include "archive_browser_model.hpp"
#include "archive_info_dialog.hpp"
#include "archive_view.hpp"
#include "compress_dialog.hpp"
#include "compression_axis.hpp"
#include "drag_out.hpp"
#include "form_fields.hpp"
#include "history_strip.hpp"
#include "home_view.hpp"
#include "level_field.hpp"
#include "merge_window.hpp"
#include "motion.hpp"
#include "operation_runner.hpp"
#include "preview_pane.hpp"
#include "recompress_dialog.hpp"
#include "seedarc/foreign_archive.hpp"
#include "settings_dialog.hpp"
#include "space_map.hpp"
#include "step_cells.hpp"
#include "task_banner.hpp"
#include "test_support.hpp"
#include "theme.hpp"
#include "thumbnail_loader.hpp"
#include "tile_view.hpp"
#include "tool_window.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSlider>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QtTest/QtTest>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <vector>

using namespace seedarc::gui;
using namespace seedarc::gui::test_support;

namespace {

template <typename T> T *named(const QWidget &root, const QString &name) {
    QCoreApplication::processEvents(); // a layout shows new widgets only then
    for (T *w : root.findChildren<T *>()) {
        if (w->accessibleName() == name && !w->isHidden()) {
            return w;
        }
    }
    return nullptr;
}

QPushButton *button(const QWidget &root, const QString &text) {
    QCoreApplication::processEvents();
    for (QPushButton *b : root.findChildren<QPushButton *>()) {
        if (b->text() == text && b->isVisible()) {
            return b;
        }
    }
    return nullptr;
}

QString foreignFixture(const char *name) {
    return QDir(QString::fromUtf8(SEEDARC_FOREIGN_FIXTURES_DIR)).filePath(QString::fromUtf8(name));
}

// Where a point is on the time axis. By name: with another point the numbers would be others.
int placeNamed(const char *point) {
    return static_cast<int>(axisIndex(QString::fromLatin1(point)));
}

// WCAG 2 contrast of two opaque colours.
double contrast(const QColor &a, const QColor &b) {
    const auto luminance = [](const QColor &c) {
        const auto linear = [](double v) {
            return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
    };
    const double x = luminance(a) + 0.05;
    const double y = luminance(b) + 0.05;
    return x > y ? x / y : y / x;
}

} // namespace

void dropOn(QWidget &target, const QStringList &paths) {
    QMimeData mime;
    QList<QUrl> urls;
    for (const QString &path : paths) {
        urls += QUrl::fromLocalFile(path);
    }
    mime.setUrls(urls);
    QDragEnterEvent enter(QPointF(20, 20), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&target, &enter);
    QDropEvent drop(QPointF(20, 20), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&target, &drop);
}

bool hasLabel(const QWidget &parent, const QString &part) {
    return std::ranges::any_of(parent.findChildren<QLabel *>(), [&part](const QLabel *label) {
        return label->isVisible() && label->text().contains(part);
    });
}

class GuiAppWindowTests final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanup();

    void homeListsRecentArchives();
    void looksAroundAnArchive();
    void searchesAndClears();
    void extractsAllAndSelected();
    void failedOpenKeepsTheArchive();
    void damageIsExplained();
    void otherProgramsArchive();
    void encryptedArchiveAsksForPassword();
    void droppedArchiveOpens();
    void cancelLeavesNothing();
    void closingWhileRunningAsks();
    void infoShowsSeed();
    void everyFormatExtracts();
    void testReportsTheResult();
    void droppedFilesAreCompressed();
    void compressesIntoOtherFormats();
    void compressWindowKeepsItsHeight();
    void axisMarksSlide();
    void compressDialogStartsByHabit();
    void compressDialogExplains();
    void compressDialogTakesMore();
    void compressCanBeCancelled();
    void selectedFilesArePreviewed();
    void spaceMapShowsTheSameFiles();
    void spaceMapOfManyFiles();
    void spaceMapByKeyboard();
    void spaceMapListsTheRest();
    void searchIsAlwaysAList();
    void tilesShowPictures();
    void tilesHoldBackWhatIsCostly();
    void tilesOfManyFiles();
    void filesOpenOutsideTheArchive();
    void encryptedFileAsksWhenOpened();
    void innerArchivesOpenInPlace();
    void innerArchiveThatDoesNotOpen();
    void innerArchivesEndSomewhere();
    void nothingIsCutOff();
    void appearanceIsRemembered();
    void settingsAreTakenAndExplained();
    void settingsCanBeReset();
    void historyStepsAreCounted();
    void historyShowsEarlierStates();
    void historyExtractsEarlierStates();
    void historyOfOneAddition();
    void historyOfManyFiles();
    void toolsAreForOwnArchivesOnly();
    void recompressesTheOpenArchive();
    void recompressedNoSmallerAsks();
    void recompressesIntoAnother();
    void mergesInItsOwnWindow();
    void splitsInItsOwnWindow();
    void toolThatRunsAsksBeforeClosing();
    void changesAreShownSmoothly();
    void paletteIsReadable();

  private:
    void open(const QString &path);
    void waitIdle();
    [[nodiscard]] CompressDialog *drop(const QStringList &paths); // onto the home view
    void shot(const char *name, QWidget *widget = nullptr);
    [[nodiscard]] QTableView *table() const;
    [[nodiscard]] QStringList names() const;
    void enter(const QString &folder);
    // From the 更多 menu; nullptr when it does not offer that.
    [[nodiscard]] QAction *offered(const QString &name) const;
    [[nodiscard]] ToolWindow *tool(const QString &name);
    [[nodiscard]] RecompressDialog *recompressDialog();
    // The real replacement, with a file of the test in place of the recycle bin.
    [[nodiscard]] ChangeSystem ownBin() const;
    // Three generations: a.txt, b.txt, c.txt.
    [[nodiscard]] QString grownArchive(const QString &name);
    // Three additions into the same folder, in work/历史.sarc, and what each of them held.
    [[nodiscard]] QString layeredArchive();
    [[nodiscard]] static std::vector<QStringList> layers();

    std::unique_ptr<ScopedTempDir> shared_; // the archives, built once
    QString sarc_;
    QString encrypted_;
    std::unique_ptr<ScopedTempDir> temp_; // one test's own files
    std::unique_ptr<AppWindow> window_;
};

void GuiAppWindowTests::initTestCase() {
    if (!qEnvironmentVariableIsSet("SEEDARC_GUI_NO_ANIMATIONS")) {
        qputenv("SEEDARC_GUI_NO_ANIMATIONS", "1");
    }
    shared_ = std::make_unique<ScopedTempDir>();
    QVERIFY(shared_->isValid());
    const fs::path src = shared_->fsChild(QStringLiteral("src"));
    for (const char *name :
         {"说明.txt", "照片/海边.jpg", "照片/2025/夏天/一.png", "音乐/歌.mp3",
          "很长很长的名字，用来看列表里放不下的时候怎么省略，还有更长更长的后半段.pdf",
          "a/b/c/d/e/f/深.txt"}) {
        QVERIFY(writeUtf8Text(src / fs::path(reinterpret_cast<const char8_t *>(name)), name));
    }
    {
        QImage image(1200, 800, QImage::Format_RGB32);
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                image.setPixelColor(x, y, QColor(60 + x / 8, 110 + y / 8, 200 - x / 12));
            }
        }
        QVERIFY(image.save(fromFsPath(src / u8"音乐" / u8"封面.png")));
    }
    QVERIFY(writeUtf8Text(src / u8"音乐" / "setup.exe", "no program at all"));
    QVERIFY(writeBytes(src / "big.bin", makeDeterministicBytes(3 * 1024 * 1024, 7)));
    sarc_ = shared_->filePath(QStringLiteral("照片备份.sarc"));
    OperationRunner runner;
    OperationWaiter waiter(runner);
    QVERIFY(runner.startPack(
        makePackReq(shared_->filePath(QStringLiteral("src")), sarc_, QStringLiteral("fastest"))));
    QVERIFY(waiter.wait());

    encrypted_ = shared_->filePath(QStringLiteral("locked.7z"));
    seedarc::experimental::ForeignCreateOptions options;
    options.format = {seedarc::experimental::ForeignFormat::seven_zip, std::nullopt};
    options.tier = "fastest";
    options.password = "open sesame";
    options.encrypt_names = true;
    const std::array inputs{src / "big.bin"};
    QVERIFY(seedarc::experimental::create_foreign_archive(inputs, toFsPath(encrypted_), options)
                .has_value());
}

void GuiAppWindowTests::init() {
    temp_ = std::make_unique<ScopedTempDir>();
    QVERIFY(temp_->isValid());
    window_ = std::make_unique<AppWindow>(
        SettingsStore(temp_->filePath(QStringLiteral("settings.ini"))), false);
    window_->show();
    QVERIFY(QTest::qWaitForWindowExposed(window_.get()));
}

void GuiAppWindowTests::cleanup() {
    window_.reset();
    temp_.reset();
}

void GuiAppWindowTests::waitIdle() {
    QTRY_VERIFY_WITH_TIMEOUT(!window_->isBusy(), 60'000);
    QCoreApplication::processEvents();
}

void GuiAppWindowTests::open(const QString &path) {
    window_->openArchive(path);
    waitIdle();
    QCOMPARE(window_->openedArchive(), path);
}

void GuiAppWindowTests::shot(const char *name, QWidget *widget) {
    const QString directory = qEnvironmentVariable("SEEDARC_GUI_SHOTS");
    if (!directory.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY((widget != nullptr ? widget : window_.get())
                    ->grab()
                    .save(QDir(directory).filePath(QString::fromUtf8(name) + ".png")));
    }
}

QTableView *GuiAppWindowTests::table() const {
    return window_->findChild<QTableView *>(QStringLiteral("FileList"));
}

QStringList GuiAppWindowTests::names() const {
    QStringList out;
    for (int row = 0; row < table()->model()->rowCount(); ++row) {
        out += table()->model()->index(row, 0).data().toString();
    }
    return out;
}

void GuiAppWindowTests::enter(const QString &folder) {
    const qsizetype row = names().indexOf(folder);
    QVERIFY(row >= 0);
    emit table() -> activated(table()->model()->index(static_cast<int>(row), 0));
}

void GuiAppWindowTests::homeListsRecentArchives() {
    QVERIFY(button(*window_, QStringLiteral("打开压缩包")) != nullptr);
    shot("home-empty");
    open(sarc_);
    named<QPushButton>(*window_, QStringLiteral("返回首页"))->click();
    QVERIFY(window_->openedArchive().isEmpty());
    auto *recent = named<QPushButton>(*window_, QStringLiteral("打开 照片备份.sarc"));
    QVERIFY(recent != nullptr);
    shot("home");
    recent->click();
    waitIdle();
    QCOMPARE(window_->openedArchive(), sarc_);

    // The records go, the archive stays.
    named<QPushButton>(*window_, QStringLiteral("返回首页"))->click();
    auto *clear = named<QPushButton>(*window_, QStringLiteral("清空最近打开的记录"));
    QVERIFY(clear != nullptr);
    clear->click();
    QVERIFY(named<QPushButton>(*window_, QStringLiteral("打开 照片备份.sarc")) == nullptr);
    QVERIFY(!clear->isVisible());
    const SettingsStore store(temp_->filePath(QStringLiteral("settings.ini")));
    QVERIFY(store.loadRecentArchives().isEmpty());
    QVERIFY(QFile::exists(sarc_));
}

void GuiAppWindowTests::looksAroundAnArchive() {
    open(sarc_);
    // Folders first, no ".." row, no columns about generations, frames or duplicates.
    QVERIFY(!names().contains(QStringLiteral("..")));
    QCOMPARE(names().first(3).size(), 3);
    QVERIFY(names().first(3).contains(QStringLiteral("照片")));
    int shown = 0;
    for (int column = 0; column < table()->model()->columnCount(); ++column) {
        shown += table()->isColumnHidden(column) ? 0 : 1;
    }
    QCOMPARE(shown, 3);
    shot("archive");

    enter(QStringLiteral("照片"));
    QCOMPARE(names(), (QStringList{QStringLiteral("2025"), QStringLiteral("海边.jpg")}));
    enter(QStringLiteral("2025"));
    enter(QStringLiteral("夏天"));
    QCOMPARE(names(), QStringList{QStringLiteral("一.png")});
    shot("archive-folder");
    // Up, to the folder just left.
    QTest::keyClick(table(), Qt::Key_Backspace);
    QCOMPARE(names(), QStringList{QStringLiteral("夏天")});
    QVERIFY(table()->selectionModel()->isRowSelected(0, {}));
    // The path leads back to the top.
    named<QPushButton>(*window_, QStringLiteral("全部文件"))->click();
    QVERIFY(names().contains(QStringLiteral("说明.txt")));

    // A deep path folds its middle.
    for (const char *folder : {"a", "b", "c", "d", "e", "f"}) {
        enter(QString::fromUtf8(folder));
    }
    QVERIFY(named<QPushButton>(*window_, QStringLiteral("中间的文件夹")) != nullptr);
    QVERIFY(button(*window_, QStringLiteral("f")) != nullptr);
    shot("archive-deep");
}

void GuiAppWindowTests::searchesAndClears() {
    open(sarc_);
    auto *search = window_->findChild<QLineEdit *>(QStringLiteral("SearchEdit"));
    search->setText(QStringLiteral("一.png"));
    QTRY_COMPARE(names(), QStringList{QStringLiteral("照片/2025/夏天/一.png")});
    shot("search");
    search->setText(QStringLiteral("没有这个"));
    QTRY_COMPARE(names(), QStringList{});
    shot("search-none");
    QTest::keyClick(search, Qt::Key_Escape);
    QTRY_VERIFY(names().contains(QStringLiteral("说明.txt")));
}

void GuiAppWindowTests::extractsAllAndSelected() {
    const QString archive = temp_->filePath(QStringLiteral("照片备份.sarc"));
    fs::copy_file(toFsPath(sarc_), toFsPath(archive));
    open(archive);
    auto *banner = window_->findChild<TaskBanner *>();
    const auto source = snapshotTree(shared_->fsChild(QStringLiteral("src")));
    QVERIFY(source.has_value());

    button(*window_, QStringLiteral("全部解压"))->click();
    waitIdle();
    QVERIFY(banner->isVisible());
    QVERIFY(banner->text().contains(QStringLiteral("9 个文件已解压到“照片备份”")));
    shot("extracted");
    const auto all = snapshotTree(temp_->fsChild(QStringLiteral("照片备份")));
    QVERIFY(all.has_value());
    QVERIFY(all->files == source->files);

    // The name is taken now; one folder and one file this time.
    table()->selectionModel()->select(
        table()->model()->index(static_cast<int>(names().indexOf(QStringLiteral("照片"))), 0),
        QItemSelectionModel::Select | QItemSelectionModel::Rows);
    table()->selectionModel()->select(
        table()->model()->index(static_cast<int>(names().indexOf(QStringLiteral("说明.txt"))), 0),
        QItemSelectionModel::Select | QItemSelectionModel::Rows);
    shot("selected");
    // The selected row is one rounded shape: its corner shows the window behind it.
    const QImage row = table()->viewport()->grab().toImage();
    const int top =
        table()->rowViewportPosition(static_cast<int>(names().indexOf(QStringLiteral("照片"))));
    const auto at = [&row](int x, int y) {
        const double scale = row.devicePixelRatio();
        return row.pixelColor(static_cast<int>(x * scale), static_cast<int>(y * scale));
    };
    QCOMPARE(at(1, top + 2), activeThemeTokens().bgWindow);
    QCOMPARE(at(6, top + 19), activeThemeTokens().bgSelected);
    button(*window_, QStringLiteral("解压所选"))->click();
    waitIdle();
    const auto some = snapshotTree(temp_->fsChild(QStringLiteral("照片备份 (2)")));
    QVERIFY(some.has_value());
    QCOMPARE(some->files.size(), std::size_t{3});

    // Elsewhere.
    QVERIFY(fs::create_directory(temp_->fsChild(QStringLiteral("别处"))));
    window_->extract({}, temp_->filePath(QStringLiteral("别处")));
    waitIdle();
    QVERIFY(fs::is_directory(temp_->fsChild(QStringLiteral("别处/照片备份"))));
    QVERIFY(!hasSeedarcTempLeftovers(temp_->fsPath()));
}

void GuiAppWindowTests::failedOpenKeepsTheArchive() {
    open(sarc_);
    const QString broken = temp_->filePath(QStringLiteral("坏.sarc"));
    QVERIFY(writeUtf8Text(toFsPath(broken), "this is not an archive"));
    window_->openArchive(broken);
    waitIdle();
    auto *box = window_->findChild<QMessageBox *>();
    QVERIFY(box != nullptr);
    QVERIFY(box->isVisible());
    QCOMPARE(box->windowTitle(), QStringLiteral("打不开这个压缩包"));
    QCOMPARE(box->text(), QStringLiteral("这个文件不是压缩包，或者已经损坏。"));
    QVERIFY(box->detailedText().contains(QStringLiteral("solid archive")));
    shot("open-failed", box);
    const auto labels = [box]() {
        QStringList out;
        for (const QAbstractButton *b : box->buttons()) {
            out += b->text();
        }
        out.sort();
        return out;
    };
    QStringList chinese{QStringLiteral("知道了"), QStringLiteral("详细信息")};
    chinese.sort();
    QCOMPARE(labels(), chinese);
    QPushButton *details = button(*box, QStringLiteral("详细信息"));
    QVERIFY(details != nullptr);
    for (int i = 0; i < 2; ++i) { // shown, hidden
        details->click();
        QCoreApplication::processEvents();
        QVERIFY(box->isVisible());
        QCOMPARE(labels(), chinese);
        if (i == 0) {
            shot("open-failed-details", box);
        }
    }
    box->close();
    QCOMPARE(window_->openedArchive(), sarc_);
    QVERIFY(names().contains(QStringLiteral("说明.txt")));
}

// The list is whole, the files are not.
void GuiAppWindowTests::damageIsExplained() {
    const QString archive = temp_->filePath(QStringLiteral("伤.sarc"));
    QVERIFY(QFile::copy(sarc_, archive));
    {
        QFile file(archive);
        QVERIFY(file.open(QIODevice::ReadWrite));
        constexpr qint64 inside = 100; // in the first frame
        QVERIFY(file.seek(inside));
        const QByteArray was = file.read(1);
        QVERIFY(file.seek(inside));
        QCOMPARE(file.write(QByteArray(1, static_cast<char>(was[0] ^ 0x55))), 1);
    }
    open(archive);
    const auto explained = [this](const QString &title) {
        QMessageBox *box = nullptr;
        const bool came = QTest::qWaitFor(
            [&]() { return (box = window_->findChild<QMessageBox *>()) != nullptr; }, 60'000);
        const bool right = came && box->windowTitle() == title &&
                           box->text().startsWith(QStringLiteral("压缩包没有通过检查")) &&
                           !box->detailedText().isEmpty() &&
                           !box->text().contains(box->detailedText());
        delete box;
        return right;
    };
    emit window_->findChild<ArchiveView *>()->verifyRequested();
    QVERIFY(explained(QStringLiteral("压缩包有问题")));
    waitIdle();
    window_->extract({});
    QVERIFY(explained(QStringLiteral("没有解压")));
    waitIdle();
    QVERIFY(!QFile::exists(temp_->filePath(QStringLiteral("伤"))));
    window_->openOutside(QStringLiteral("说明.txt"));
    QVERIFY(explained(QStringLiteral("取不出这个文件")));
}

void GuiAppWindowTests::otherProgramsArchive() {
    const QString archive = temp_->filePath(QStringLiteral("gbk.zip"));
    QVERIFY(QFile::copy(foreignFixture("gbk.zip"), archive));
    open(archive);
    auto *encoding = named<QComboBox>(*window_, QStringLiteral("文件名编码"));
    QVERIFY(encoding != nullptr);
    QVERIFY(encoding->isVisible());
    QCOMPARE(encoding->currentText(), QStringLiteral("自动：简体中文（GBK）"));
    shot("zip-encoding");
    const QStringList guessed = names();

    // Another encoding reads other names; a failed open of something else does not forget it.
    encoding->setCurrentIndex(encoding->findText(QStringLiteral("繁体中文（Big5）")));
    emit encoding->activated(encoding->currentIndex());
    waitIdle();
    QVERIFY(names() != guessed);
    QCOMPARE(encoding->currentText(), QStringLiteral("繁体中文（Big5）"));
    encoding->setCurrentIndex(0);
    emit encoding->activated(0);
    waitIdle();
    QCOMPARE(names(), guessed);

    // One file by the name it is listed under.
    table()->selectRow(static_cast<int>(names().indexOf(QStringLiteral("报告.txt"))));
    button(*window_, QStringLiteral("解压所选"))->click();
    waitIdle();
    const auto one = snapshotTree(temp_->fsChild(QStringLiteral("gbk")));
    QVERIFY(one.has_value());
    QCOMPARE(one->files.size(), std::size_t{1});

    // A .sarc afterwards hides the choice again.
    open(sarc_);
    QVERIFY(!encoding->isVisible());
}

void GuiAppWindowTests::encryptedArchiveAsksForPassword() {
    const QString archive = temp_->filePath(QStringLiteral("locked.7z"));
    QVERIFY(QFile::copy(encrypted_, archive));
    QStringList asked;
    QTimer typist;
    connect(&typist, &QTimer::timeout, this, [&asked]() {
        if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
            asked += dialog->windowTitle();
            dialog->setTextValue(asked.size() == 1 ? QStringLiteral("wrong")
                                                   : QStringLiteral("open sesame"));
            dialog->accept();
        }
    });
    typist.start(20);
    window_->openArchive(archive);
    QTRY_COMPARE_WITH_TIMEOUT(window_->openedArchive(), archive, 60'000);
    QCOMPARE(asked, (QStringList{QStringLiteral("需要密码"), QStringLiteral("密码不正确")}));
    QCOMPARE(names(), QStringList{QStringLiteral("big.bin")});

    // Extracting does not ask again.
    button(*window_, QStringLiteral("全部解压"))->click();
    waitIdle();
    QCOMPARE(asked.size(), 2);
    QVERIFY(readBytes(temp_->fsChild(QStringLiteral("locked/big.bin"))) ==
            readBytes(shared_->fsChild(QStringLiteral("src/big.bin"))));

    // Cancelled: back where it was, no error.
    typist.stop();
    open(sarc_);
    typist.disconnect();
    connect(&typist, &QTimer::timeout, this, []() {
        if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
            dialog->reject();
        }
    });
    typist.start(20);
    window_->openArchive(archive);
    waitIdle();
    QTest::qWait(200);
    QCOMPARE(window_->openedArchive(), sarc_);
    QVERIFY(window_->findChild<QMessageBox *>() == nullptr);
}

void GuiAppWindowTests::droppedArchiveOpens() {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(sarc_)});
    QDragEnterEvent enterEvent(QPointF(300, 300), Qt::CopyAction, &mime, Qt::LeftButton,
                               Qt::NoModifier);
    QCoreApplication::sendEvent(window_.get(), &enterEvent);
    QVERIFY(enterEvent.isAccepted());
    shot("home-drag");
    QDropEvent dropEvent(QPointF(300, 300), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window_.get(), &dropEvent);
    QTRY_COMPARE_WITH_TIMEOUT(window_->openedArchive(), sarc_, 60'000);
}

void GuiAppWindowTests::cancelLeavesNothing() {
    const QString archive = temp_->filePath(QStringLiteral("x.sarc"));
    fs::copy_file(toFsPath(sarc_), toFsPath(archive));
    auto *home = window_->findChild<HomeView *>();
    auto *settings = named<QPushButton>(*home, QStringLiteral("设置"));
    QVERIFY(settings->isEnabled());
    window_->openArchive(archive); // a task started from the first page
    QVERIFY(window_->isBusy());
    QVERIFY(!settings->isEnabled());
    waitIdle();
    QVERIFY(settings->isEnabled());
    window_->extract({});
    QVERIFY(window_->isBusy());
    // The banner is still waiting to show itself; its button works all the same.
    auto *banner = window_->findChild<TaskBanner *>();
    emit banner->cancelRequested();
    waitIdle();
    QVERIFY(!fs::exists(temp_->fsChild(QStringLiteral("x"))));
    QVERIFY(!hasSeedarcTempLeftovers(temp_->fsPath()));
    QVERIFY(banner->text().startsWith(QStringLiteral("已取消")));
    // And how a running task looks.
    banner->startTask(QStringLiteral("正在解压 照片备份.sarc"));
    banner->setProgress(QStringLiteral("解压"), 42, 100);
    QTRY_VERIFY(banner->isVisible());
    shot("running");
    OperationProgress p;
    p.phase = seedarc::experimental::ProgressPhase::encoding;
    p.done = quint64{900} << 20;
    p.total = quint64{2000} << 20;
    p.filesDone = 12;
    p.filesTotal = 340;
    p.files = {
        {QStringLiteral("视频/2026-12-20 家里的录像.mp4"), quint64{400} << 20, quint64{800} << 20},
        {QStringLiteral("文稿/说明.txt"), 0, 2048}};
    banner->setDetails(p);
    const int low = banner->height();
    button(*banner, QStringLiteral("详细信息"))->click();
    QTRY_VERIFY(banner->height() > low);
    QTRY_VERIFY(banner->geometry().bottom() < window_->height());
    QTest::qWait(400);
    shot("running-details");
    button(*banner, QStringLiteral("收起"))->click();
    QTRY_COMPARE(banner->height(), low);
    banner->dismiss();
}

void GuiAppWindowTests::closingWhileRunningAsks() {
    const QString archive = temp_->filePath(QStringLiteral("x.sarc"));
    fs::copy_file(toFsPath(sarc_), toFsPath(archive));
    open(archive);
    window_->extract({});
    QVERIFY(!window_->close());
    auto *box = window_->findChild<QMessageBox *>();
    QVERIFY(box != nullptr);
    button(*box, QStringLiteral("取消并退出"))->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window_->isVisible(), 60'000);
    QVERIFY(!hasSeedarcTempLeftovers(temp_->fsPath()));
}

void GuiAppWindowTests::infoShowsSeed() {
    const auto description = seedarc::experimental::describe_archive(toFsPath(sarc_));
    QVERIFY(description.has_value());
    const ArchiveInfo info = archiveInfo(*description);
    QCOMPARE(info.seed, formatSeedHex(description->recipe_seed));
    ArchiveInfoDialog dialog(sarc_, info);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QVERIFY(button(dialog, QStringLiteral("复制 Seed")) != nullptr);
    for (const QLabel *label : dialog.findChildren<QLabel *>()) {
        QVERIFY2(label->height() >= label->heightForWidth(label->width()),
                 qPrintable(label->text()));
    }
    shot("info", &dialog);
}

void GuiAppWindowTests::everyFormatExtracts() {
    for (const char *name : {"tree.zip", "tree.7z", "tree.rar", "tree.tar.gz"}) {
        const QString file = QString::fromUtf8(name);
        const QString archive = temp_->filePath(file);
        QVERIFY(QFile::copy(foreignFixture(name), archive));
        open(archive);
        QVERIFY2(names().contains(QStringLiteral("a.txt")), name);
        // Each into a directory of its own: the names without extensions are the same.
        const QString place = temp_->filePath(file + QStringLiteral("-out"));
        QVERIFY(fs::create_directory(toFsPath(place)));
        window_->extract({}, place);
        waitIdle();
        QVERIFY2(fs::is_regular_file(toFsPath(place) / "tree" / "a.txt"), name);
    }
}

void GuiAppWindowTests::testReportsTheResult() {
    const auto test = [this]() {
        for (QAction *action : window_->findChildren<QAction *>()) {
            if (action->text() == QStringLiteral("测试压缩包")) {
                action->trigger();
            }
        }
        waitIdle();
    };
    const QString archive = temp_->filePath(QStringLiteral("x.sarc"));
    fs::copy_file(toFsPath(sarc_), toFsPath(archive));
    open(archive);
    test();
    QCOMPARE(window_->findChild<TaskBanner *>()->text(),
             QStringLiteral("压缩包完好，9 个文件都检查过了"));

    // One byte of the data changed while the archive is on screen.
    auto bytes = readBytes(toFsPath(archive));
    QVERIFY(bytes.has_value());
    auto &middle = (*bytes)[bytes->size() / 2];
    middle = static_cast<std::uint8_t>(middle ^ 0xffU);
    QVERIFY(writeBytes(toFsPath(archive), *bytes));
    test();
    auto *box = window_->findChild<QMessageBox *>();
    QVERIFY(box != nullptr);
    QCOMPARE(box->windowTitle(), QStringLiteral("压缩包有问题"));
}

CompressDialog *GuiAppWindowTests::drop(const QStringList &paths) {
    QMimeData mime;
    QList<QUrl> urls;
    for (const QString &path : paths) {
        urls += QUrl::fromLocalFile(path);
    }
    mime.setUrls(urls);
    // Qt hands a drop only to the widget the drag has entered.
    QDragEnterEvent enterEvent(QPointF(300, 300), Qt::CopyAction, &mime, Qt::LeftButton,
                               Qt::NoModifier);
    QCoreApplication::sendEvent(window_.get(), &enterEvent);
    QDropEvent dropEvent(QPointF(300, 300), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window_.get(), &dropEvent);
    CompressDialog *dialog = nullptr;
    (void)QTest::qWaitFor([&]() {
        dialog = window_->findChild<CompressDialog *>();
        return dialog != nullptr && dialog->isVisible();
    });
    return dialog;
}

void GuiAppWindowTests::droppedFilesAreCompressed() {
    const fs::path src = temp_->fsChild(QStringLiteral("相册"));
    fs::copy(shared_->fsChild(QStringLiteral("src")), src, fs::copy_options::recursive);
    CompressDialog *dialog = drop({fromFsPath(src)});
    QVERIFY(dialog != nullptr);
    QVERIFY(window_->openedArchive().isEmpty());
    QTRY_VERIFY(std::ranges::any_of(dialog->findChildren<QLabel *>(), [](const QLabel *label) {
        return label->text().startsWith(QStringLiteral("9 个文件，共 "));
    }));
    // Two axes over the same points: one moves the other the opposite way.
    auto *time = named<QSlider>(*dialog, QStringLiteral("要等多久"));
    auto *size = named<QSlider>(*dialog, QStringLiteral("压缩包多大"));
    QVERIFY(time != nullptr && size != nullptr);
    QVERIFY(button(*dialog, QStringLiteral("均衡"))->isChecked());
    QCOMPARE(time->value() + size->value(), time->maximum());
    QTRY_VERIFY(size->accessibleDescription().endsWith(QLatin1Char('B'))); // the estimate is there
    shot("compress", dialog);
    time->setValue(placeNamed("lzma2-5")); // between two levels
    QCOMPARE(size->value(), size->maximum() - placeNamed("lzma2-5"));
    QVERIFY(!button(*dialog, QStringLiteral("均衡"))->isChecked());
    shot("compress-between", dialog);
    size->setValue(0);
    QVERIFY(button(*dialog, QStringLiteral("最小"))->isChecked());
    QVERIFY(size->accessibleDescription().startsWith(QStringLiteral("不超过约 ")));
    shot("compress-smallest", dialog);
    // The far right of the size axis is the largest and so the fastest one.
    size->setFocus();
    QTest::mouseClick(size, Qt::LeftButton, Qt::NoModifier, QPoint(size->width() - 2, 10));
    QCOMPARE(time->value(), 0);
    QTest::keyClick(size, Qt::Key_Left);
    QCOMPARE(time->value(), 1);
    button(*dialog, QStringLiteral("极速"))->click();
    QCOMPARE(time->value(), 0);
    // Other programs' formats know the five levels only.
    auto *format = named<QComboBox>(*dialog, QStringLiteral("格式"));
    QVERIFY(format != nullptr);
    time->setValue(placeNamed("lzma2-7"));
    format->setCurrentIndex(format->findData(QStringLiteral("zip")));
    QVERIFY(!time->isVisible() && button(*dialog, QStringLiteral("均衡"))->isChecked());
    shot("compress-zip", dialog);
    format->setCurrentIndex(format->findData(QStringLiteral("sarc")));
    QVERIFY(time->isVisible());
    QCOMPARE(time->value(), placeNamed("lzma2-7"));
    time->setValue(0);
    button(*dialog, QStringLiteral("更多选项"))->click();
    shot("compress-more", dialog);
    for (const QLabel *label : dialog->findChildren<QLabel *>()) {
        QVERIFY2(!label->isVisible() || label->wordWrap() ||
                     label->width() >= label->sizeHint().width(),
                 qPrintable(label->text()));
    }
    button(*dialog, QStringLiteral("开始压缩"))->click();
    waitIdle();
    auto *banner = window_->findChild<TaskBanner *>();
    QVERIFY2(banner->text().startsWith(QStringLiteral("已压缩成“相册.sarc”，")),
             qPrintable(banner->text()));
    shot("compressed");
    button(*banner, QStringLiteral("打开"))->click();
    waitIdle();
    QCOMPARE(window_->openedArchive(), temp_->filePath(QStringLiteral("相册.sarc")));
    button(*window_, QStringLiteral("全部解压"))->click();
    waitIdle();
    const auto before = snapshotTree(src);
    const auto after = snapshotTree(temp_->fsChild(QStringLiteral("相册 (2)")));
    QVERIFY(before.has_value() && after.has_value());
    QVERIFY(after->files == before->files);
    // The settings are only where it starts from.
    QCOMPARE(SettingsStore(temp_->filePath(QStringLiteral("settings.ini"))).load().compression,
             SettingsStore::factoryDefaults().compression);
}

void GuiAppWindowTests::compressesIntoOtherFormats() {
    const QString file = temp_->filePath(QStringLiteral("a.txt"));
    QVERIFY(writeUtf8Text(toFsPath(file), "some text"));
    const auto choose = [](CompressDialog *dialog, const char *format) {
        auto *combo = named<QComboBox>(*dialog, QStringLiteral("格式"));
        combo->setCurrentIndex(combo->findData(QString::fromUtf8(format)));
    };
    const auto start = [this](CompressDialog *dialog) {
        button(*dialog, QStringLiteral("开始压缩"))->click();
        waitIdle();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };

    // One file fits a plain .gz; several do not, so it is not offered then.
    CompressDialog *dialog = drop({file});
    QVERIFY(dialog != nullptr);
    choose(dialog, "gz");
    QVERIFY(button(*dialog, QStringLiteral("更多选项")) == nullptr);
    start(dialog);
    QVERIFY(QFileInfo(temp_->filePath(QStringLiteral("a.txt.gz"))).isFile());
    const QString other = temp_->filePath(QStringLiteral("b.txt"));
    QVERIFY(writeUtf8Text(toFsPath(other), "more text"));
    dialog = drop({file, other});
    QVERIFY(dialog != nullptr);
    auto *formats = named<QComboBox>(*dialog, QStringLiteral("格式"));
    QCOMPARE(formats->findData(QStringLiteral("gz")), -1);
    QCOMPARE(formats->findData(QStringLiteral("rar")), -1); // read, never written

    // An extension typed with the name picks the format.
    auto *name = named<QLineEdit>(*dialog, QStringLiteral("名称"));
    name->selectAll();
    QTest::keyClicks(name, QStringLiteral("two.tar.zst"));
    start(dialog);
    QVERIFY(QFileInfo(temp_->filePath(QStringLiteral("two.tar.zst"))).isFile());

    // 7z with a password: typed twice, and needed to open it. A Seed in the settings is SeedArc's
    // alone and no obstacle.
    const SettingsStore store(temp_->filePath(QStringLiteral("settings.ini")));
    AppSettings settings = store.load();
    settings.compression.customRecipeOrSeed = QStringLiteral("0x00048565");
    store.save(settings);
    window_ = std::make_unique<AppWindow>(store, false);
    window_->show();
    dialog = drop({file, other});
    QVERIFY(dialog != nullptr);
    QVERIFY(!dialog->findChild<QSlider *>()->isEnabled());
    choose(dialog, "7z");
    QVERIFY(dialog->findChild<QSlider *>()->isEnabled());
    named<QLineEdit>(*dialog, QStringLiteral("名称"))->setText(QStringLiteral("locked"));
    button(*dialog, QStringLiteral("更多选项"))->click();
    const auto tick = [dialog](const QString &text) {
        for (QCheckBox *check : dialog->findChildren<QCheckBox *>()) {
            if (check->text() == text) {
                check->setChecked(true);
            }
        }
    };
    tick(QStringLiteral("用密码加密"));
    tick(QStringLiteral("文件名也加密"));
    auto *go = button(*dialog, QStringLiteral("开始压缩"));
    QVERIFY(!go->isEnabled());
    named<QLineEdit>(*dialog, QStringLiteral("密码"))->setText(QStringLiteral("芝麻开门"));
    named<QLineEdit>(*dialog, QStringLiteral("再输一次"))->setText(QStringLiteral("芝麻"));
    QVERIFY(!go->isEnabled());
    named<QLineEdit>(*dialog, QStringLiteral("再输一次"))->setText(QStringLiteral("芝麻开门"));
    QVERIFY(go->isEnabled());
    shot("compress-7z", dialog);
    choose(dialog, "zip"); // which has no agreed encoding for these
    QVERIFY(!go->isEnabled());
    choose(dialog, "7z");
    start(dialog);
    const fs::path locked = temp_->fsChild(QStringLiteral("locked.7z"));
    const auto closed = seedarc::experimental::list_foreign_archive(locked);
    QVERIFY(!closed.has_value());
    QCOMPARE(closed.error().message, std::string(seedarc::experimental::foreign_password_needed));
}

// Files from several folders, one after another, into one archive.
void GuiAppWindowTests::compressDialogTakesMore() {
    const auto put = [this](const char *path) {
        const fs::path file = temp_->fsPath() / fs::path(reinterpret_cast<const char8_t *>(path));
        fs::create_directories(file.parent_path());
        return writeUtf8Text(file, path) ? fromFsPath(file) : QString();
    };
    const QString a = put("甲/a.txt");
    const QString b = put("乙/b.txt");
    const QString clash = put("丙/A.TXT");
    const QString folder = QFileInfo(put("丁/照片/c.txt")).path();
    CompressDialog *dialog = drop({a});
    QVERIFY(dialog != nullptr);
    auto *list = dialog->findChild<QListWidget *>();
    auto *name = named<QLineEdit>(*dialog, QStringLiteral("名称"));
    auto *place = named<QLineEdit>(*dialog, QStringLiteral("保存到"));
    auto *formats = named<QComboBox>(*dialog, QStringLiteral("格式"));
    auto *go = button(*dialog, QStringLiteral("开始压缩"));
    const auto says = [dialog](const QString &text) {
        return std::ranges::any_of(dialog->findChildren<QLabel *>(), [&](const QLabel *label) {
            return label->isVisible() && label->text().contains(text);
        });
    };
    QVERIFY(!list->isVisible());
    QCOMPARE(name->text(), QStringLiteral("a.txt"));
    formats->setCurrentIndex(formats->findData(QStringLiteral("gz")));

    QTest::qWait(300); // the axes are gone, and the window shrinks
    const int small = dialog->height();
    dropOn(*dialog, {b, folder});
    QTRY_COMPARE(list->count(), 3);
    QVERIFY(list->isVisible());
    QCOMPARE(formats->currentData().toString(), QStringLiteral("tar.gz")); // .gz holds one file
    QCOMPARE(name->text(), QStringLiteral("甲"));
    QVERIFY(says(QStringLiteral("压缩 3 个项目")));
    QTRY_VERIFY(says(QStringLiteral("3 个文件，共 ")));
    QTest::qWait(300); // the window grows
    QVERIFY(dialog->height() > small);
    QCOMPARE(dialog->findChild<QScrollArea *>()->verticalScrollBar()->maximum(), 0);
    shot("compress-several", dialog);

    // Again, and one that is not there: said, and nothing else happens.
    dropOn(*dialog, {b, temp_->filePath(QStringLiteral("没有.txt"))});
    QTRY_VERIFY(says(QStringLiteral("1 个已经在里面，1 个找不到")));
    QCOMPARE(list->count(), 3);
    QVERIFY(go->isEnabled());

    // Two of one name cannot be in one archive.
    dropOn(*dialog, {clash});
    QTRY_COMPARE(list->count(), 4);
    QVERIFY(!go->isEnabled());
    QVERIFY(says(QStringLiteral("放不进同一个包")));
    QVERIFY(!says(QStringLiteral("没有加进来的")));
    QTest::qWait(300);
    shot("compress-clash", dialog);
    list->item(3)->setSelected(true);
    button(*dialog, QStringLiteral("移除"))->click();
    QCOMPARE(list->count(), 3);
    QVERIFY(go->isEnabled());

    // Nor a drive with anything else.
    dropOn(*dialog, {QStringLiteral("C:/")});
    QTRY_COMPARE(list->count(), 4);
    QVERIFY(!go->isEnabled());
    QVERIFY(says(QStringLiteral("整个盘")));
    list->item(3)->setSelected(true);
    list->setFocus();
    QTest::keyClick(list, Qt::Key_Delete);
    QTRY_COMPARE(list->count(), 3);

    // A name the user has typed stays.
    name->setFocus();
    name->selectAll();
    QTest::keyClicks(name, QStringLiteral("all.zip"));
    list->setFocus(); // leaving the name takes the format out of it
    list->selectAll();
    button(*dialog, QStringLiteral("移除"))->click();
    QCOMPARE(list->count(), 0);
    QVERIFY(!go->isEnabled());
    QVERIFY(says(QStringLiteral("请添加要压缩的文件")));
    dropOn(*dialog, {b, a, folder});
    QTRY_COMPARE(list->count(), 3);
    QCOMPARE(name->text(), QStringLiteral("all"));
    QCOMPARE(formats->currentData().toString(), QStringLiteral("zip"));
    QCOMPARE(QDir::fromNativeSeparators(place->text()), QFileInfo(b).path());
    go->click();
    waitIdle();
    const auto made =
        seedarc::experimental::list_foreign_archive(toFsPath(QFileInfo(b).path()) / "all.zip");
    QVERIFY(made.has_value());
    QStringList names;
    for (const auto &entry : made->entries) {
        if (entry.kind == seedarc::experimental::ForeignEntryKind::file) {
            names += QString::fromStdString(entry.path);
        }
    }
    names.sort();
    QCOMPARE(names, QStringList({QStringLiteral("a.txt"), QStringLiteral("b.txt"),
                                 QStringLiteral("照片/c.txt")}));
}

// It must not grow by itself when the files are counted and tried.
void GuiAppWindowTests::compressWindowKeepsItsHeight() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QFile file(directory.filePath(QStringLiteral("a.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    for (int i = 0; i < 200'000; ++i) {
        file.write(QByteArray::number(i * 7919LL % 1'000'003) + '\n');
    }
    file.close();
    CompressDialog *dialog = drop({directory.path()});
    const int height = dialog->height();
    auto *size = named<QSlider>(*dialog, QStringLiteral("压缩包多大"));
    int tallest = height;
    QTRY_VERIFY_WITH_TIMEOUT((tallest = std::max(tallest, dialog->height()),
                              size->accessibleDescription().endsWith(QLatin1Char('B'))),
                             60'000);
    QTest::qWait(300);
    QCOMPARE(std::max(tallest, dialog->height()), height);
    QCOMPARE(dialog->height(), height);
    dialog->reject();
    QTRY_VERIFY(window_->findChild<CompressDialog *>() == nullptr);
}

// What moves by itself slides there; what the user takes hold of is there at once.
void GuiAppWindowTests::axisMarksSlide() {
    const QByteArray setting = qgetenv("SEEDARC_GUI_NO_ANIMATIONS");
    const auto restore = qScopeGuard([&]() { qputenv("SEEDARC_GUI_NO_ANIMATIONS", setting); });
    qputenv("SEEDARC_GUI_NO_ANIMATIONS", "0");
    if (!seedarc::gui::animationsEnabled()) {
        QSKIP("animations are off in Windows");
    }
    seedarc::gui::AxisTrack track(QStringLiteral("test"), nullptr);
    track.setFocusPolicy(Qt::NoFocus); // no ring around the knob
    std::vector<double> places(seedarc::gui::kAxisPointCount, 0.0);
    places.back() = 1.0;
    track.setPlaces(places);
    track.resize(300, 24);
    track.setValue(3);
    track.show();
    QVERIFY(QTest::qWaitForWindowExposed(&track));
    const auto same = [&track](const QImage &image) { return track.grab().toImage() == image; };
    const QImage before = track.grab().toImage();
    places[3] = 0.5;
    track.setPlaces(places);
    const QPoint middle(track.xOf(3), track.height() / 2);
    QVERIFY(same(before)); // it sets out from where it was
    QTest::qWait(500);
    const QImage after = track.grab().toImage();
    QVERIFY(!same(before));

    places[3] = 0.0;
    track.setPlaces(places);
    QTest::qWait(500);
    places[3] = 0.5;
    track.setPlaces(places);
    QTest::mousePress(&track, Qt::LeftButton, {}, middle);
    QVERIFY(same(after));
    QTest::mouseRelease(&track, Qt::LeftButton, {}, middle);
    QCOMPARE(track.value(), 3);
}

void GuiAppWindowTests::compressDialogStartsByHabit() {
    const SettingsStore store(temp_->filePath(QStringLiteral("settings.ini")));
    const fs::path notes = temp_->fsChild(QStringLiteral("笔记"));
    const fs::path photos = temp_->fsChild(QStringLiteral("照片"));
    fs::create_directories(notes);
    fs::create_directories(photos);
    std::string text;
    for (std::uint32_t i = 0, x = 1; i < 200'000; ++i) {
        x = x * 1'664'525U + 1'013'904'223U;
        text += "note " + std::to_string((x >> 8U) % 100'000) + "\n";
    }
    QVERIFY(writeUtf8Text(notes / "a.txt", text));
    QVERIFY(writeBytes(photos / "a.jpg", makeDeterministicBytes(3'000'000, 4)));
    const fs::path few = temp_->fsChild(QStringLiteral("便条"));
    fs::create_directories(few);
    QVERIFY(writeUtf8Text(few / "a.txt", text.substr(0, 9000)));
    const auto openFor = [this](const fs::path &folder) {
        CompressDialog *dialog = drop({fromFsPath(folder)});
        (void)QTest::qWaitFor([&]() {
            const auto labels = dialog->findChildren<QLabel *>();
            return std::ranges::any_of(labels, [](const QLabel *label) {
                return label->text().startsWith(QStringLiteral("1 个文件，共 "));
            });
        });
        return dialog;
    };
    const auto at = [](CompressDialog *dialog) {
        const int place = named<QSlider>(*dialog, QStringLiteral("要等多久"))->value();
        return fromArchivePath(axisPoints()[static_cast<std::size_t>(place)].name);
    };
    const auto says = [](CompressDialog *dialog, const QString &start) {
        const auto labels = dialog->findChildren<QLabel *>();
        return std::ranges::any_of(labels, [&](const QLabel *label) {
            return !label->isHidden() && label->text().startsWith(start);
        });
    };
    const auto finish = [this](CompressDialog *dialog, bool pack) {
        const QPointer<CompressDialog> watched(dialog);
        button(*dialog, pack ? QStringLiteral("开始压缩") : QStringLiteral("取消"))->click();
        QTRY_VERIFY_WITH_TIMEOUT(watched == nullptr, 30'000);
        waitIdle();
    };

    // Nothing learned: only what the files themselves say.
    CompressDialog *dialog = openFor(notes);
    QVERIFY(dialog != nullptr);
    QCOMPARE(at(dialog), QStringLiteral("medium"));
    QVERIFY(!says(dialog, QStringLiteral("已按这些文件")));
    // Closed without packing, nothing is learned.
    named<QSlider>(*dialog, QStringLiteral("要等多久"))->setValue(placeNamed("zstd-6"));
    finish(dialog, false);
    QVERIFY(!store.loadLevelHabit().has_value());

    dialog = openFor(photos);
    QCOMPARE(at(dialog), QStringLiteral("zstd-6"));
    QVERIFY(says(dialog, QStringLiteral("已按这些文件")));
    shot("compress-photos", dialog);
    // Another format has no such points and keeps the level of the settings.
    auto *format = named<QComboBox>(*dialog, QStringLiteral("格式"));
    format->setCurrentIndex(format->findData(QStringLiteral("zip")));
    QVERIFY(button(*dialog, QStringLiteral("均衡"))->isChecked());
    format->setCurrentIndex(format->findData(QStringLiteral("tar")));
    QVERIFY(says(dialog, QStringLiteral(".tar 只把文件")));
    format->setCurrentIndex(format->findData(QStringLiteral("sarc")));
    QCOMPARE(at(dialog), QStringLiteral("zstd-6"));
    finish(dialog, true); // left where it was
    QVERIFY(!store.loadLevelHabit().has_value());

    // Moved, and there again the next time; a file added later does not take it away.
    dialog = openFor(notes);
    named<QSlider>(*dialog, QStringLiteral("要等多久"))->setValue(placeNamed("zstd-9"));
    finish(dialog, true);
    QVERIFY(store.loadLevelHabit().has_value());
    dialog = openFor(notes);
    QCOMPARE(at(dialog), QStringLiteral("zstd-9"));
    QVERIFY(says(dialog, QStringLiteral("按你以前的选择")));
    shot("compress-habit", dialog);
    button(*dialog, QStringLiteral("均衡"))->click();
    QVERIFY(!says(dialog, QStringLiteral("按你以前的选择")));
    finish(dialog, false);

    // Everything is quick with a small file, so where it is moved to is not learned.
    const auto learned = store.loadLevelHabit();
    dialog = openFor(few);
    auto *time = named<QSlider>(*dialog, QStringLiteral("要等多久"));
    QTRY_COMPARE(time->accessibleDescription(), QStringLiteral("都很快"));
    QVERIFY(says(dialog, QStringLiteral("试过了")) || at(dialog) == QStringLiteral("medium"));
    QVERIFY(!says(dialog, QStringLiteral("往慢的一边挪")));
    shot("compress-few", dialog);
    time->setValue(placeNamed("smaller"));
    QCOMPARE(time->accessibleDescription(), QStringLiteral("都很快"));
    finish(dialog, true);
    QVERIFY(store.loadLevelHabit() == learned);

    // Switched off: the level of the settings.
    AppSettings fixed = store.load();
    fixed.levelByHabit = false;
    fixed.compression.tierName = QStringLiteral("faster");
    store.save(fixed);
    window_ = std::make_unique<AppWindow>(store, false);
    window_->show();
    dialog = openFor(photos);
    QCOMPARE(at(dialog), QStringLiteral("faster"));
    finish(dialog, false);
}

void GuiAppWindowTests::compressDialogExplains() {
    const QString file = temp_->filePath(QStringLiteral("a.zip.txt"));
    QVERIFY(writeUtf8Text(toFsPath(file), "some text"));
    QVERIFY(writeUtf8Text(temp_->fsChild(QStringLiteral("a.zip.txt.sarc")), "in the way"));
    CompressDialog *dialog = drop({file});
    QVERIFY(dialog != nullptr);
    auto *go = button(*dialog, QStringLiteral("开始压缩"));
    const auto says = [dialog](const QString &text) {
        QCoreApplication::processEvents();
        return std::ranges::any_of(dialog->findChildren<QLabel *>(), [&](const QLabel *label) {
            return label->isVisible() && label->text().contains(text);
        });
    };
    QVERIFY(says(QStringLiteral("会存成“a.zip.txt (2).sarc”")));
    QVERIFY(go->isEnabled());

    auto *name = named<QLineEdit>(*dialog, QStringLiteral("名称"));
    for (const char *bad : {"a/b", "a:b", "CON", "..\\up", "what?"}) {
        name->setText(QString::fromUtf8(bad));
        QVERIFY2(!go->isEnabled(), bad);
        QVERIFY2(says(QStringLiteral("这个名称不能用")), bad);
    }
    shot("compress-wrong", dialog);
    name->clear();
    QVERIFY(!go->isEnabled());
    name->setText(QStringLiteral("好"));
    QVERIFY(go->isEnabled());

    auto *folder = named<QLineEdit>(*dialog, QStringLiteral("保存到"));
    const QString good = folder->text();
    for (const QString &bad : {QStringLiteral("not absolute"), good + QStringLiteral("\\没有"),
                               QDir::toNativeSeparators(file), QString()}) {
        folder->setText(bad);
        QVERIFY2(!go->isEnabled(), qPrintable(bad));
    }
    folder->setText(good);
    QVERIFY(go->isEnabled());

    button(*dialog, QStringLiteral("更多选项"))->click();
    auto *seed = named<QLineEdit>(*dialog, QStringLiteral("Seed 或配方"));
    seed->setText(QStringLiteral("no such recipe"));
    QVERIFY(!go->isEnabled());
    seed->setText(QStringLiteral("0x00048565"));
    QVERIFY(go->isEnabled());
    QVERIFY(says(QStringLiteral("规范 Seed")));
    QVERIFY(!dialog->findChild<QSlider *>()->isEnabled());

    // While something else runs it waits.
    dialog->setBusy(true);
    QVERIFY(!go->isEnabled());
    dialog->setBusy(false);
    QVERIFY(go->isEnabled());

    // The name is taken between looking and starting: the next one, nothing replaced.
    QVERIFY(writeUtf8Text(temp_->fsChild(QStringLiteral("好.sarc")), "in the way"));
    go->click();
    waitIdle();
    QVERIFY(QFileInfo(temp_->filePath(QStringLiteral("好 (2).sarc"))).isFile());
    QCOMPARE(QFileInfo(temp_->filePath(QStringLiteral("好.sarc"))).size(), qint64{10});
}

void GuiAppWindowTests::compressCanBeCancelled() {
    const fs::path file = temp_->fsChild(QStringLiteral("big.bin"));
    QVERIFY(writeBytes(file, makeDeterministicBytes(48 * 1024 * 1024, 11)));
    window_ = std::make_unique<AppWindow>(
        SettingsStore(temp_->filePath(QStringLiteral("settings.ini"))), true);
    window_->show();
    CompressDialog *dialog = drop({fromFsPath(file)});
    QVERIFY(dialog != nullptr);
    shot("compress-dark", dialog);
    named<QSlider>(*dialog, QStringLiteral("要等多久"))->setValue(placeNamed("smallest"));
    button(*dialog, QStringLiteral("开始压缩"))->click();
    QVERIFY(window_->isBusy());
    auto *banner = window_->findChild<TaskBanner *>();
    QTRY_VERIFY_WITH_TIMEOUT(banner->isVisible(), 20'000);
    QVERIFY(banner->text().contains(QStringLiteral("big.bin.sarc")));
    emit banner->cancelRequested();
    waitIdle();
    QCOMPARE(banner->text(), QStringLiteral("已取消，没有留下文件"));
    QVERIFY(!fs::exists(temp_->fsChild(QStringLiteral("big.bin.sarc"))));
    QVERIFY(!hasSeedarcTempLeftovers(temp_->fsPath()));
}

void GuiAppWindowTests::selectedFilesArePreviewed() {
    open(sarc_);
    auto *pane = window_->findChild<PreviewPane *>();
    QVERIFY(pane->isVisible());
    const auto select = [this](const char *name) {
        table()->selectRow(static_cast<int>(names().indexOf(QString::fromUtf8(name))));
    };
    select("说明.txt");
    auto *text = pane->findChild<QPlainTextEdit *>();
    QTRY_VERIFY_WITH_TIMEOUT(text->isVisible(), 60'000);
    QCOMPARE(text->toPlainText(), QStringLiteral("说明.txt"));
    shot("preview-text");
    select("big.bin");
    QVERIFY(!text->isVisible());
    shot("preview-none");
    enter(QStringLiteral("音乐"));
    select("封面.png");
    // The middle of the pane takes on the colours of the picture.
    const auto middle = [pane]() {
        const QImage image = pane->grab().toImage();
        return image.pixelColor(image.width() / 2, image.height() / 3);
    };
    const QColor empty = middle();
    QTRY_VERIFY_WITH_TIMEOUT(middle() != empty, 60'000);
    shot("preview-image");

    // Off, and remembered.
    named<QPushButton>(*window_, QStringLiteral("预览栏"))->click();
    QVERIFY(!pane->isVisible());
    QVERIFY(!SettingsStore(temp_->filePath(QStringLiteral("settings.ini")))
                 .load()
                 .appearance.previewPane);
}

namespace {

QStringList selectedNames(const QTableView &table) {
    QStringList names;
    for (const QModelIndex &index : table.selectionModel()->selectedRows()) {
        names += index.data().toString();
    }
    names.sort();
    return names;
}

} // namespace

void GuiAppWindowTests::spaceMapShowsTheSameFiles() {
    open(sarc_);
    auto *map = window_->findChild<SpaceMap *>();
    auto *asMap = named<QPushButton>(*window_, QStringLiteral("空间图"));
    auto *asList = named<QPushButton>(*window_, QStringLiteral("列表"));
    const SettingsStore store(temp_->filePath(QStringLiteral("settings.ini")));
    const auto row = [this](const char *name) {
        return static_cast<int>(names().indexOf(QString::fromUtf8(name)));
    };
    QVERIFY(asList->isChecked() && !asMap->isChecked());
    QVERIFY(!map->isVisible());

    // What is selected stays so, both ways.
    table()->selectRow(row("big.bin"));
    asMap->click();
    QVERIFY(map->isVisible() && !table()->isVisible());
    QVERIFY(asMap->isChecked() && !asList->isChecked());
    QVERIFY(map->hasFocus());
    QCOMPARE(store.load().appearance.fileView, FileView::Map);
    QCOMPARE(selectedNames(*table()), QStringList{QStringLiteral("big.bin")});
    QVERIFY(map->blockOf(row("big.bin")).isValid());
    const auto legend = [this](const char *kind) {
        const auto *label = window_->findChild<QLabel *>(QStringLiteral("MapLegend"));
        return label->isVisible() && label->text().contains(QString::fromUtf8(kind));
    };
    const int line = window_->findChild<QFrame *>(QStringLiteral("StatusLine"))->height();
    QTRY_VERIFY(legend("其他文件") && !legend("图片"));
    shot("map");

    // Clicks: one, one more, one less.
    const auto click = [map](const QRect &at, Qt::KeyboardModifiers keys = Qt::NoModifier) {
        QVERIFY(at.isValid());
        QTest::mouseClick(map, Qt::LeftButton, keys, at.center());
    };
    click(map->blockOf(row("音乐")));
    QCOMPARE(selectedNames(*table()), QStringList{QStringLiteral("音乐")});
    QVERIFY(table()->currentIndex().row() == row("音乐"));
    click(map->blockOf(row("big.bin")), Qt::ControlModifier);
    QCOMPARE(selectedNames(*table()).size(), 2);
    click(map->blockOf(row("big.bin")), Qt::ControlModifier);
    QCOMPARE(selectedNames(*table()), QStringList{QStringLiteral("音乐")});

    // Into a folder and back, still as a map.
    const QPoint folder = map->blockOf(row("音乐")).center();
    QTest::mouseDClick(map, Qt::LeftButton, Qt::NoModifier, folder);
    QVERIFY(names().contains(QStringLiteral("封面.png")));
    QVERIFY(map->isVisible());
    QVERIFY(map->blockOf(row("封面.png")).isValid());
    QTRY_VERIFY(legend("图片"));
    shot("map-folder");
    QTest::mouseClick(map, Qt::BackButton);
    QVERIFY(names().contains(QStringLiteral("big.bin")));

    // The menu is that of the list.
    bool menu = false;
    QTimer::singleShot(0, this, [&menu]() {
        if (auto *shown = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
            menu = !shown->actions().isEmpty() &&
                   shown->actions().constFirst()->text() == QStringLiteral("打开");
            shown->close();
        }
    });
    const QPoint at = map->blockOf(row("big.bin")).center();
    QTest::mousePress(map, Qt::RightButton, Qt::NoModifier, at);
    QContextMenuEvent asked(QContextMenuEvent::Mouse, at, map->mapToGlobal(at));
    QCoreApplication::sendEvent(map, &asked);
    QVERIFY(menu);
    QCOMPARE(selectedNames(*table()), QStringList{QStringLiteral("big.bin")});

    window_->activateWindow(); // offscreen, the menu leaves no window active
    QVERIFY(QTest::qWaitForWindowActive(window_.get()));
    asList->click();
    QVERIFY(table()->isVisible() && table()->hasFocus());
    QCoreApplication::processEvents(); // the legend takes no room of its own
    QCOMPARE(window_->findChild<QFrame *>(QStringLiteral("StatusLine"))->height(), line);
    QCOMPARE(selectedNames(*table()), QStringList{QStringLiteral("big.bin")});
    QCOMPARE(store.load().appearance.fileView, FileView::List);

    // Remembered; and dark.
    AppSettings settings = store.load();
    settings.appearance.fileView = FileView::Map;
    settings.appearance.followSystem = false;
    settings.appearance.darkMode = true;
    const SettingsStore other(temp_->filePath(QStringLiteral("map.ini")));
    other.save(settings);
    AppWindow dark(other);
    dark.show();
    dark.openArchive(sarc_);
    QTRY_VERIFY_WITH_TIMEOUT(!dark.isBusy() && dark.findChild<SpaceMap *>()->isVisible(), 60'000);
    QVERIFY(activeThemeTokens().darkMode);
    dark.findChild<QTableView *>(QStringLiteral("FileList"))->selectRow(0);
    shot("map-dark", &dark);
}

void GuiAppWindowTests::spaceMapOfManyFiles() {
    using seedarc::experimental::ArchiveListing;
    using seedarc::experimental::ListedFile;
    const auto add = [](ArchiveListing &listing, const QString &path, std::uint64_t size) {
        ListedFile file;
        file.path = path.toStdString();
        file.size = size;
        listing.files.push_back(std::move(file));
    };
    ArchiveBrowserModel model;
    ArchiveSortProxyModel rows;
    rows.setSourceModel(&model);
    QItemSelectionModel selection(&rows);
    SpaceMap map(&model, &rows, &selection);
    map.resize(1'000, 640);

    ArchiveListing usual;
    for (int i = 1; i < 60; ++i) {
        const auto large = std::uint64_t{900'000'000} / static_cast<std::uint64_t>(i * i);
        add(usual, QStringLiteral("旅行/照片/照片 %1.jpg").arg(i), large);
        add(usual, QStringLiteral("旅行/片段 %1.mp4").arg(i), large * 2);
        add(usual, QStringLiteral("录音 %1.flac").arg(i), large / 2);
        add(usual, QStringLiteral("合同 %1.pdf").arg(i), large / 3);
        add(usual, QStringLiteral("安装包 %1.exe").arg(i), large / 4);
        add(usual, QStringLiteral("封面 %1.png").arg(i), large / 5);
    }
    model.setListing(std::move(usual));
    map.show();
    QVERIFY(QTest::qWaitForWindowExposed(&map));
    QVERIFY(map.restBlock().isValid());
    QCOMPARE(std::ranges::count(map.kinds(), true), static_cast<std::ptrdiff_t>(kSpaceKinds));
    shot("map-many", &map);

    // Several selected: a drag takes them all, a mere click only the one under it.
    int folder = 0;
    while (!model.isDirectoryAt(rows.mapToSource(rows.index(folder, 0)).row())) {
        ++folder;
    }
    const int other = folder == 0 ? 1 : 0;
    const QPoint from = map.blockOf(folder).center();
    selection.select(rows.index(folder, 0),
                     QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    selection.select(rows.index(other, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    QSignalSpy drag(&map, &SpaceMap::dragRequested);
    QTest::mousePress(&map, Qt::LeftButton, Qt::NoModifier, from);
    const QPointF to = from + QPointF(QApplication::startDragDistance() + 5, 0);
    QMouseEvent move(QEvent::MouseMove, to, map.mapToGlobal(to), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QCoreApplication::sendEvent(&map, &move);
    QCOMPARE(drag.size(), 1);
    QTest::mouseRelease(&map, Qt::LeftButton, Qt::NoModifier, to.toPoint());
    QCOMPARE(selection.selectedRows().size(), 2);
    QTest::mouseClick(&map, Qt::LeftButton, Qt::NoModifier, from);
    QCOMPARE(drag.size(), 1);
    QCOMPARE(selection.selectedRows().size(), 1);

    // As many files as a folder may have: read, laid out and painted.
    ArchiveListing full;
    for (int i = 0; i < 100'000; ++i) {
        add(full, QStringLiteral("f%1").arg(i), static_cast<std::uint64_t>(i) * 7'919 % 100'003);
    }
    model.setListing(std::move(full));
    QElapsedTimer timer;
    timer.start();
    const QPixmap first = map.grab();
    const qint64 ms = timer.elapsed();
    qInfo("100000 files, first look: %lld ms", static_cast<long long>(ms));
    QVERIFY(!first.isNull());
    QVERIFY(ms < 3'000);

    // An archive that does not tell the sizes: one block for all, and nothing to divide by.
    ArchiveListing unknown;
    add(unknown, QStringLiteral("a"), 0);
    add(unknown, QStringLiteral("b"), 0);
    map.setSizesMayBeMissing(true);
    model.setListing(std::move(unknown));
    QCOMPARE(map.restBlock(), map.contentsRect());
    QVERIFY(!map.blockOf(0).isValid());
    QTest::keyClick(&map, Qt::Key_Right);
    QVERIFY(map.accessibleDescription().contains(QStringLiteral("不知道大小")));
    QSignalSpy list(&map, &SpaceMap::restActivated);
    QTest::keyClick(&map, Qt::Key_Return);
    QCOMPARE(list.size(), 1);
    shot("map-unknown", &map);
}

void GuiAppWindowTests::spaceMapByKeyboard() {
    open(sarc_);
    auto *map = window_->findChild<SpaceMap *>();
    named<QPushButton>(*window_, QStringLiteral("空间图"))->click();
    // From the first block, every block can be reached with the arrows.
    QTest::keyClick(map, Qt::Key_Home);
    const int first = table()->currentIndex().row();
    QVERIFY(first >= 0);
    std::vector<int> blocks;
    for (int row = 0; row < table()->model()->rowCount(); ++row) {
        if (map->blockOf(row).isValid()) {
            blocks.push_back(row);
        }
    }
    QVERIFY(blocks.size() >= 2);
    std::vector<int> reached{first};
    for (std::size_t i = 0; i < reached.size(); ++i) {
        for (const Qt::Key key : {Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Down}) {
            table()->selectRow(reached[i]);
            QTest::keyClick(map, key);
            const int row = table()->currentIndex().row();
            if (std::ranges::find(reached, row) == reached.end()) {
                reached.push_back(row);
            }
        }
    }
    std::ranges::sort(reached);
    QVERIFY(reached == blocks);
    QVERIFY(!map->accessibleName().isEmpty());

    table()->selectRow(static_cast<int>(names().indexOf(QStringLiteral("big.bin"))));
    QVERIFY(map->accessibleDescription().startsWith(QStringLiteral("big.bin")));
    QTest::keyClick(map, Qt::Key_A, Qt::ControlModifier);
    QCOMPARE(table()->selectionModel()->selectedRows().size(),
             static_cast<qsizetype>(table()->model()->rowCount()));
    table()->selectRow(static_cast<int>(names().indexOf(QStringLiteral("音乐"))));
    QTest::keyClick(map, Qt::Key_Return);
    QVERIFY(names().contains(QStringLiteral("封面.png")));
    QTest::keyClick(map, Qt::Key_Backspace);
    QVERIFY(names().contains(QStringLiteral("big.bin")));
}

void GuiAppWindowTests::spaceMapListsTheRest() {
    open(sarc_);
    auto *map = window_->findChild<SpaceMap *>();
    named<QPushButton>(*window_, QStringLiteral("空间图"))->click();
    // Beside 3 MiB, a file of a few bytes is no block of its own.
    QVERIFY(!map->blockOf(static_cast<int>(names().indexOf(QStringLiteral("说明.txt")))).isValid());
    const QRect rest = map->restBlock();
    QVERIFY(rest.isValid());
    QTest::mouseClick(map, Qt::LeftButton, Qt::NoModifier, rest.center());
    QVERIFY(table()->isVisible() && !map->isVisible());
    QCOMPARE(table()->horizontalHeader()->sortIndicatorSection(),
             static_cast<int>(ArchiveBrowserModel::ColumnSize));
    QCOMPARE(table()->horizontalHeader()->sortIndicatorOrder(), Qt::DescendingOrder);
    // The map was what was chosen.
    QCOMPARE(
        SettingsStore(temp_->filePath(QStringLiteral("settings.ini"))).load().appearance.fileView,
        FileView::Map);
}

void GuiAppWindowTests::searchIsAlwaysAList() {
    open(sarc_);
    auto *map = window_->findChild<SpaceMap *>();
    auto *asMap = named<QPushButton>(*window_, QStringLiteral("空间图"));
    asMap->click();
    QLineEdit *search = nullptr;
    for (QLineEdit *edit : window_->findChild<ArchiveView *>()->findChildren<QLineEdit *>()) {
        if (edit->isVisible()) {
            search = edit;
        }
    }
    QVERIFY(search != nullptr);
    search->setText(QStringLiteral("png"));
    QTRY_VERIFY(table()->isVisible());
    QVERIFY(!map->isVisible());
    QVERIFY(!asMap->isEnabled() && !asMap->isChecked());
    search->clear();
    QTRY_VERIFY(map->isVisible());
    QVERIFY(asMap->isEnabled() && asMap->isChecked());
}

void GuiAppWindowTests::tilesShowPictures() {
    open(sarc_);
    auto *tiles = window_->findChild<TileView *>();
    auto *loader = window_->findChild<ThumbnailLoader *>();
    const auto row = [this](const char *name) {
        return static_cast<int>(names().indexOf(QString::fromUtf8(name)));
    };
    const auto middle = [tiles](int at) {
        const QRect tile = tiles->visualRect(tiles->model()->index(at, 0));
        return QPoint(tile.center().x(), tile.top() + tile.height() / 3);
    };
    table()->selectRow(row("音乐"));
    named<QPushButton>(*window_, QStringLiteral("缩略图"))->click();
    QVERIFY(tiles->isVisible() && !table()->isVisible() && tiles->hasFocus());
    QCOMPARE(selectedNames(*table()), QStringList{QStringLiteral("音乐")});
    QCOMPARE(tiles->currentIndex().row(), row("音乐"));
    QCOMPARE(
        SettingsStore(temp_->filePath(QStringLiteral("settings.ini"))).load().appearance.fileView,
        FileView::Tiles);
    shot("tiles");

    // Whole rows are selected, or the buttons would not know of them.
    QTest::mouseClick(tiles->viewport(), Qt::LeftButton, Qt::NoModifier, middle(row("big.bin")));
    QCOMPARE(selectedNames(*table()), QStringList{QStringLiteral("big.bin")});
    QTest::mouseClick(tiles->viewport(), Qt::LeftButton, Qt::ControlModifier,
                      middle(row("说明.txt")));
    QCOMPARE(selectedNames(*table()).size(), 2);
    QTest::keyClick(tiles, Qt::Key_A, Qt::ControlModifier);
    QCOMPARE(selectedNames(*table()).size(), table()->model()->rowCount());
    QTest::keyClick(tiles, Qt::Key_Home);
    QCOMPARE(table()->currentIndex().row(), 0);
    QTest::keyClick(tiles, Qt::Key_Right);
    QCOMPARE(table()->currentIndex().row(), 1);
    QCOMPARE(selectedNames(*table()).size(), 1);

    // Into a folder: the picture appears there, and a file that is none keeps its icon.
    table()->selectRow(row("音乐"));
    QTest::keyClick(tiles, Qt::Key_Return);
    QVERIFY(names().contains(QStringLiteral("封面.png")));
    QVERIFY(tiles->isVisible());
    const QString cover = QStringLiteral("音乐/封面.png");
    QTRY_VERIFY_WITH_TIMEOUT(loader->image(cover) != nullptr, 60'000);
    QCOMPARE(loader->image(cover)->width(), tiles->pictureSide());
    QCoreApplication::processEvents();
    const QImage painted = tiles->viewport()->grab().toImage();
    const QColor there = painted.pixelColor(middle(row("封面.png")) * tiles->devicePixelRatioF());
    // Of the middle column of the cover (initTestCase).
    QVERIFY2(std::abs(there.red() - 135) < 10 && std::abs(there.blue() - 150) < 10,
             qPrintable(there.name()));
    shot("tiles-pictures");

    // While something else runs, nothing is taken out; and the archive can be left at any time.
    QTest::mouseClick(tiles->viewport(), Qt::BackButton);
    QVERIFY(names().contains(QStringLiteral("big.bin")));
    QTest::keyClick(tiles, Qt::Key_Home);
    QTest::keyClick(tiles, Qt::Key_Backspace); // nowhere to go up to
    QVERIFY(names().contains(QStringLiteral("big.bin")));

    // Found files are shown as tiles too, by their own names.
    QLineEdit *search = nullptr;
    for (QLineEdit *edit : window_->findChild<ArchiveView *>()->findChildren<QLineEdit *>()) {
        search = edit->isVisible() ? edit : search;
    }
    QVERIFY(search != nullptr);
    search->setText(QStringLiteral("封面"));
    QTRY_COMPARE(tiles->model()->rowCount(), 1);
    QVERIFY(tiles->isVisible() && loader->image(cover) != nullptr);
    search->clear();

    named<QPushButton>(*window_, QStringLiteral("列表"))->click();
    QVERIFY(table()->isVisible() && !tiles->isVisible());
    QVERIFY(tiles->model() == nullptr);

    AppSettings settings;
    settings.appearance.fileView = FileView::Tiles;
    settings.appearance.followSystem = false;
    const SettingsStore other(temp_->filePath(QStringLiteral("tiles.ini")));
    other.save(settings);
    AppWindow dark(other);
    dark.show();
    QVERIFY(activeThemeTokens().darkMode);
    dark.openArchive(sarc_);
    QTRY_VERIFY_WITH_TIMEOUT(!dark.isBusy() && dark.findChild<TileView *>()->isVisible(), 60'000);
    shot("tiles-dark", &dark);
}

void GuiAppWindowTests::tilesHoldBackWhatIsCostly() {
    auto *loader = window_->findChild<ThumbnailLoader *>();
    loader->setBudget(10);
    open(sarc_);
    named<QPushButton>(*window_, QStringLiteral("缩略图"))->click();
    enter(QStringLiteral("音乐"));
    QTRY_VERIFY(button(*window_, QStringLiteral("显示缩略图")) != nullptr);
    QVERIFY(!loader->isWorking());
    shot("tiles-held");
    button(*window_, QStringLiteral("显示缩略图"))->click();
    QTRY_VERIFY_WITH_TIMEOUT(loader->image(QStringLiteral("音乐/封面.png")) != nullptr, 60'000);
    QVERIFY(button(*window_, QStringLiteral("显示缩略图")) == nullptr);
    QVERIFY(window_->findChild<TileView *>()->hasFocus());
}

void GuiAppWindowTests::tilesOfManyFiles() {
    ArchiveBrowserModel model;
    ArchiveSortProxyModel rows;
    rows.setSourceModel(&model);
    QItemSelectionModel selection(&rows);
    TileView tiles(&rows, &selection, [](int) { return nullptr; });
    tiles.resize(1'000, 640);
    tiles.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tiles));
    seedarc::experimental::ArchiveListing full;
    for (int i = 0; i < 100'000; ++i) {
        seedarc::experimental::ListedFile file;
        file.path = "f" + std::to_string(i) + ".jpg";
        file.size = 1'000;
        full.files.push_back(std::move(file));
    }
    model.setListing(std::move(full));
    QElapsedTimer timer;
    timer.start();
    tiles.setActive(true);
    const QPixmap first = tiles.grab();
    const qint64 ms = timer.elapsed();
    qInfo("100000 tiles, first look: %lld ms", static_cast<long long>(ms));
    QVERIFY(!first.isNull());
    QVERIFY(ms < 3'000);

    // What it takes for visible is what is on screen, at the top and further down.
    const auto matches = [&tiles, &rows]() {
        const QList<int> visible = tiles.visibleRows();
        for (const int row : {visible.first(), visible.last()}) {
            const QRect at = tiles.visualRect(rows.index(row, 0));
            if (at.bottom() < -tiles.gridSize().height() ||
                at.top() > tiles.viewport()->height() + tiles.gridSize().height()) {
                return false;
            }
        }
        const int middle = tiles.indexAt(QPoint(20, tiles.viewport()->height() / 2)).row();
        return middle >= 0 && visible.contains(middle) && visible.size() < 100;
    };
    QVERIFY(matches());
    timer.restart();
    tiles.scrollTo(rows.index(77'777, 0));
    QVERIFY(matches());
    QVERIFY(tiles.visibleRows().contains(77'777));
    for (const int width : {330, 517, 799, 1'201}) {
        tiles.resize(width, 640);
        QCoreApplication::processEvents();
        QVERIFY2(matches(), qPrintable(QString::number(width)));
        // Only the last few pixels may be left over.
        const int columns = (tiles.viewport()->width() - 1) / tiles.gridSize().width();
        QCOMPARE(tiles.visualRect(rows.index(columns - 1, 0)).top(),
                 tiles.visualRect(rows.index(0, 0)).top());
        QVERIFY(tiles.visualRect(rows.index(columns, 0)).top() >
                tiles.visualRect(rows.index(0, 0)).top());
    }
    qInfo("scrolled and resized four times: %lld ms", static_cast<long long>(timer.elapsed()));
}

void GuiAppWindowTests::filesOpenOutsideTheArchive() {
    QStringList opened;
    window_->setOpener([&opened](const QString &file) {
        opened += file;
        return true;
    });
    open(sarc_);
    // As a double click does it: the selection starts a preview of the same file.
    table()->selectRow(static_cast<int>(names().indexOf(QStringLiteral("说明.txt"))));
    enter(QStringLiteral("说明.txt"));
    QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 60'000);
    QCOMPARE(QFileInfo(opened[0]).fileName(), QStringLiteral("说明.txt"));
    QVERIFY(!QFileInfo(opened[0]).isWritable());
    QTRY_VERIFY_WITH_TIMEOUT(
        window_->findChild<PreviewPane *>()->findChild<QPlainTextEdit *>()->isVisible(), 60'000);
    shot("opened");

    // A program: asked first, and not opened unless told to.
    enter(QStringLiteral("音乐"));
    for (const char *answer : {"不打开", "仍然打开"}) {
        enter(QStringLiteral("setup.exe"));
        QMessageBox *box = nullptr;
        for (QMessageBox *b : window_->findChildren<QMessageBox *>()) {
            box = b->isVisible() ? b : box;
        }
        QVERIFY(box != nullptr);
        QCOMPARE(opened.size(), 1);
        shot("open-program", box);
        button(*box, QString::fromUtf8(answer))->click();
        QTest::qWait(200);
    }
    QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 2, 60'000);
    QVERIFY(opened[1].endsWith(QStringLiteral("/setup.exe")));

    // Of other programs' archives too.
    const QString zip = temp_->filePath(QStringLiteral("tree.zip"));
    QVERIFY(QFile::copy(foreignFixture("tree.zip"), zip));
    open(zip);
    table()->selectRow(static_cast<int>(names().indexOf(QStringLiteral("a.txt"))));
    auto *text = window_->findChild<PreviewPane *>()->findChild<QPlainTextEdit *>();
    QTRY_VERIFY_WITH_TIMEOUT(text->isVisible(), 60'000);
    QCOMPARE(text->toPlainText(), QStringLiteral("hello\n"));
    shot("preview-zip");
    enter(QStringLiteral("a.txt"));
    QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 3, 60'000);
}

void GuiAppWindowTests::encryptedFileAsksWhenOpened() {
    QStringList opened;
    window_->setOpener([&opened](const QString &file) {
        opened += file;
        return true;
    });
    // Listed without a password: only its contents are encrypted.
    const QString archive = temp_->filePath(QStringLiteral("enc.zip"));
    {
        seedarc::experimental::ForeignCreateOptions options;
        options.tier = "fastest";
        options.password = "open sesame";
        const std::array inputs{shared_->fsChild(QStringLiteral("src/说明.txt"))};
        QVERIFY(seedarc::experimental::create_foreign_archive(inputs, toFsPath(archive), options)
                    .has_value());
    }
    int asked = 0;
    QTimer typist;
    connect(&typist, &QTimer::timeout, this, [&asked]() {
        if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
            dialog->setTextValue(++asked == 1 ? QStringLiteral("wrong")
                                              : QStringLiteral("open sesame"));
            dialog->accept();
        }
    });
    typist.start(20);
    open(archive);
    table()->selectRow(0);
    auto *pane = window_->findChild<PreviewPane *>();
    const auto says = [pane](const QString &what) {
        return std::ranges::any_of(pane->findChildren<QLabel *>(), [&what](const QLabel *label) {
            return label->isVisible() && label->text().contains(what);
        });
    };
    QTRY_VERIFY_WITH_TIMEOUT(says(QStringLiteral("打开时会问密码")), 60'000);
    QCOMPARE(asked, 0); // looking at it does not ask
    shot("preview-locked");
    enter(QStringLiteral("说明.txt"));
    QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 60'000);
    QCOMPARE(asked, 2);
    // And now it can be shown.
    QTRY_VERIFY_WITH_TIMEOUT(pane->findChild<QPlainTextEdit *>()->isVisible(), 60'000);
    QCOMPARE(asked, 2);
}

void GuiAppWindowTests::innerArchivesOpenInPlace() {
    // 外.zip (its contents encrypted) > 包/中.sarc > 里.7z (its names encrypted) > big.bin
    const auto make = [this](const QString &name, const fs::path &input, const char *password,
                             bool names) {
        const QString path = temp_->filePath(name);
        seedarc::experimental::ForeignCreateOptions options;
        options.format = *seedarc::experimental::foreign_format_for_name(toFsPath(path));
        options.tier = "fastest";
        options.password = password;
        options.encrypt_names = names;
        const std::array inputs{input};
        return seedarc::experimental::create_foreign_archive(inputs, toFsPath(path), options)
            .has_value();
    };
    const fs::path middle = temp_->fsChild(QStringLiteral("中"));
    const fs::path folder = temp_->fsChild(QStringLiteral("包"));
    fs::create_directories(middle);
    fs::create_directories(folder);
    QVERIFY(writeUtf8Text(middle / "b.txt", "middle"));
    QVERIFY(writeUtf8Text(folder / "a.txt", "outer"));
    QVERIFY(make(QStringLiteral("里.7z"), shared_->fsChild(QStringLiteral("src/big.bin")), "deep",
                 true));
    fs::rename(temp_->fsChild(QStringLiteral("里.7z")), middle / u8"里.7z");
    {
        OperationRunner runner;
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(makePackReq(fromFsPath(middle), fromFsPath(folder / u8"中.sarc"),
                                             QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
    }
    QVERIFY(make(QStringLiteral("外.zip"), folder, "wide", false));
    fs::remove_all(middle);
    fs::remove_all(folder);
    const QString outer = temp_->filePath(QStringLiteral("外.zip"));

    QStringList asked; // the title of each question
    QTimer typist;
    connect(&typist, &QTimer::timeout, this, [&asked]() {
        if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
            const bool deep = dialog->labelText().contains(QStringLiteral("里.7z"));
            asked += dialog->labelText();
            dialog->setTextValue(deep ? QStringLiteral("deep") : QStringLiteral("wide"));
            dialog->accept();
        }
    });
    typist.start(20);
    const auto enterArchive = [this](const QString &name) {
        enter(name);
        QTRY_COMPARE_WITH_TIMEOUT(QFileInfo(window_->openedArchive()).fileName(), name, 60'000);
        waitIdle();
    };
    const auto text = [this](const QString &file) {
        const auto rows = names().indexOf(file);
        table()->selectRow(static_cast<int>(rows));
        auto *pane = window_->findChild<PreviewPane *>()->findChild<QPlainTextEdit *>();
        (void)QTest::qWaitFor([&]() { return pane->isVisible(); }, 60'000);
        return pane->toPlainText();
    };

    open(outer);
    const QStringList top = names();
    if (top.contains(QStringLiteral("包"))) {
        enter(QStringLiteral("包"));
    }
    const QStringList outerNames = names();
    enterArchive(QStringLiteral("中.sarc"));
    QCOMPARE(asked.size(), 1);
    const QString middleFile = window_->openedArchive();
    QVERIFY(button(*window_, QStringLiteral("外.zip")) != nullptr);
    QVERIFY(button(*window_, QStringLiteral("中.sarc")) != nullptr);
    // Nothing that would change it, though it is a .sarc.
    QVERIFY(button(*window_, QStringLiteral("添加")) == nullptr);
    QVERIFY(button(*window_, QStringLiteral("删除")) == nullptr);
    if (names().contains(QStringLiteral("中"))) {
        enter(QStringLiteral("中"));
    }
    QCOMPARE(text(QStringLiteral("b.txt")), QStringLiteral("middle"));
    shot("inner");

    enterArchive(QStringLiteral("里.7z"));
    QCOMPARE(asked.size(), 2);
    const QString innerFile = window_->openedArchive();
    QCOMPARE(names(), QStringList{QStringLiteral("big.bin")});
    shot("inner-deep");
    // Beside the file the user opened, not among the temporary ones.
    button(*window_, QStringLiteral("全部解压"))->click();
    waitIdle();
    QFile got(temp_->filePath(QStringLiteral("里/big.bin")));
    QFile was(shared_->filePath(QStringLiteral("src/big.bin")));
    QVERIFY(got.open(QIODevice::ReadOnly) && was.open(QIODevice::ReadOnly));
    QVERIFY(got.readAll() == was.readAll());

    // Back up: where it was left, and what was taken out is gone.
    window_->activateWindow(); // offscreen, the password dialog leaves no window active
    QVERIFY(QTest::qWaitForWindowActive(window_.get()));
    QTest::keyClick(table(), Qt::Key_Backspace);
    QCOMPARE(window_->openedArchive(), middleFile);
    QCOMPARE(table()->selectionModel()->selectedRows().size(), 1);
    QCOMPARE(table()->selectionModel()->selectedRows().first().data().toString(),
             QStringLiteral("里.7z"));
    QVERIFY(!QFile::exists(innerFile));
    QCOMPARE(text(QStringLiteral("b.txt")), QStringLiteral("middle"));

    // Two at once, by the path.
    enterArchive(QStringLiteral("里.7z"));
    QCOMPARE(asked.size(), 3); // it was closed, so its password is forgotten
    button(*window_, QStringLiteral("外.zip"))->click();
    QCOMPARE(window_->openedArchive(), outer);
    QCOMPARE(names(), outerNames);
    QVERIFY(!QFile::exists(middleFile));
    // The outer one's password is still known.
    QCOMPARE(text(QStringLiteral("a.txt")), QStringLiteral("outer"));
    QCOMPARE(asked.size(), 3);

    // Only the file of the user's own is remembered; leaving for good leaves nothing.
    enterArchive(QStringLiteral("中.sarc"));
    const QString last = window_->openedArchive();
    const QString other = temp_->filePath(QStringLiteral("tree.zip"));
    QVERIFY(QFile::copy(foreignFixture("tree.zip"), other));
    open(other);
    QVERIFY(!QFile::exists(last));
    QVERIFY(button(*window_, QStringLiteral("外.zip")) == nullptr);
    const SettingsStore store(temp_->filePath(QStringLiteral("settings.ini")));
    const QStringList recent = store.loadRecentArchives();
    QCOMPARE(recent.size(), 2);
    QCOMPARE(QFileInfo(recent[1]).fileName(), QStringLiteral("外.zip"));
}

void GuiAppWindowTests::innerArchiveThatDoesNotOpen() {
    const fs::path folder = temp_->fsChild(QStringLiteral("d"));
    fs::create_directories(folder);
    QVERIFY(writeUtf8Text(folder / "bad.zip", "no archive at all"));
    const QString archive = temp_->filePath(QStringLiteral("d.sarc"));
    {
        OperationRunner runner;
        OperationWaiter waiter(runner);
        QVERIFY(
            runner.startPack(makePackReq(fromFsPath(folder), archive, QStringLiteral("fastest"))));
        QVERIFY(waiter.wait());
    }
    QStringList opened;
    window_->setOpener([&opened](const QString &file) {
        opened += file;
        return true;
    });
    open(archive);
    if (names().contains(QStringLiteral("d"))) {
        enter(QStringLiteral("d"));
    }
    enter(QStringLiteral("bad.zip"));
    QMessageBox *box = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((box = window_->findChild<QMessageBox *>()) != nullptr, 60'000);
    QVERIFY(box->informativeText().contains(QStringLiteral("用默认程序打开")) ||
            box->text().contains(QStringLiteral("用默认程序打开")));
    QVERIFY(box->text().startsWith(QStringLiteral("这个文件不是压缩包")));
    QVERIFY(!box->detailedText().isEmpty());
    shot("inner-bad", box);
    button(*box, QStringLiteral("知道了"))->click();
    waitIdle();
    // Still where it was, and everything goes on.
    QCOMPARE(window_->openedArchive(), archive);
    QCOMPARE(names(), QStringList{QStringLiteral("bad.zip")});
    QVERIFY(button(*window_, QStringLiteral("添加")) != nullptr);
    QVERIFY(opened.isEmpty());
    emit window_->findChild<ArchiveView *>()->openOutsideRequested(
        window_->findChild<ArchiveView *>()->currentFolder().isEmpty()
            ? QStringLiteral("bad.zip")
            : QStringLiteral("d/bad.zip"));
    QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 60'000);
}

void GuiAppWindowTests::innerArchivesEndSomewhere() {
    constexpr int layers = 10;
    fs::path inside = shared_->fsChild(QStringLiteral("src/说明.txt"));
    for (int i = layers; i > 0; --i) {
        const fs::path next = temp_->fsChild(QStringLiteral("%1.zip").arg(i));
        seedarc::experimental::ForeignCreateOptions options;
        options.tier = "fastest";
        const std::array inputs{inside};
        QVERIFY(seedarc::experimental::create_foreign_archive(inputs, next, options).has_value());
        inside = next;
    }
    open(temp_->filePath(QStringLiteral("1.zip")));
    for (int i = 2; i <= 9; ++i) {
        const QString name = QStringLiteral("%1.zip").arg(i);
        enter(name);
        QTRY_COMPARE_WITH_TIMEOUT(QFileInfo(window_->openedArchive()).fileName(), name, 60'000);
        waitIdle();
    }
    shot("inner-many");
    enter(QStringLiteral("10.zip"));
    auto *box = window_->findChild<QMessageBox *>();
    QVERIFY(box != nullptr);
    button(*box, QStringLiteral("知道了"))->click();
    QCOMPARE(QFileInfo(window_->openedArchive()).fileName(), QStringLiteral("9.zip"));
    button(*window_, QStringLiteral("1.zip"))->click();
    QCOMPARE(names(), QStringList{QStringLiteral("2.zip")});
    named<QPushButton>(*window_, QStringLiteral("返回首页"))->click();
    QVERIFY(window_->openedArchive().isEmpty());
}

// Every button and label has the room its text needs, also in the smallest window.
void GuiAppWindowTests::nothingIsCutOff() {
    const auto check = [this](const char *where) {
        QCoreApplication::processEvents();
        for (const QPushButton *b : window_->findChildren<QPushButton *>()) {
            if (b->isVisible() && !b->text().isEmpty()) {
                QVERIFY2(b->width() >= b->fontMetrics().horizontalAdvance(b->text()),
                         qPrintable(QString::fromUtf8(where) + b->text()));
            }
        }
        for (const QLabel *label : window_->findChildren<QLabel *>()) {
            if (label->isVisible() && !label->wordWrap() &&
                label->sizePolicy().horizontalPolicy() != QSizePolicy::Ignored) {
                QVERIFY2(label->width() >= label->sizeHint().width(),
                         qPrintable(QString::fromUtf8(where) + label->text()));
            }
            if (label->isVisible() && label->wordWrap()) {
                QVERIFY2(label->height() >= label->heightForWidth(label->width()),
                         qPrintable(QString::fromUtf8(where) + label->text()));
            }
        }
    };
    window_->resize(window_->minimumSize());
    check("home ");
    shot("home-small");
    open(sarc_);
    check("archive ");
    table()->selectAll();
    check("selected ");
    shot("archive-small");
    {
        const QString layered = layeredArchive();
        QVERIFY(!layered.isEmpty());
        open(layered);
        named<QPushButton>(*window_, QStringLiteral("历史"))->click();
        check("history ");
        window_->findChild<HistoryStrip *>()->findChild<QListWidget *>()->setCurrentRow(1);
        check("history past ");
        shot("history-small");
        QCOMPARE(window_->size(), window_->minimumSize());
        open(sarc_);
        check("history of one ");
    }
    for (const int column :
         {ArchiveBrowserModel::ColumnSize, ArchiveBrowserModel::ColumnModified}) {
        QStyleOptionViewItem option;
        option.initFrom(table());
        for (int row = 0; row < table()->model()->rowCount(); ++row) {
            const QModelIndex index = table()->model()->index(row, column);
            QVERIFY(table()->itemDelegate()->sizeHint(option, index).width() <=
                    table()->columnWidth(column));
        }
    }
}

void GuiAppWindowTests::appearanceIsRemembered() {
    const QString ini = temp_->filePath(QStringLiteral("look.ini"));
    const SettingsStore store(ini);
    QVERIFY(store.load().appearance.followSystem); // nothing chosen yet
    {
        QSettings raw(ini, QSettings::IniFormat);
        raw.setValue(QStringLiteral("appearance/darkMode"), true);
    }
    QVERIFY(!store.load().appearance.followSystem); // from an older version: a choice was made

    AppWindow dark(store);
    dark.show();
    QVERIFY(activeThemeTokens().darkMode);
    dark.openArchive(sarc_);
    QTRY_VERIFY_WITH_TIMEOUT(!dark.isBusy(), 60'000);
    dark.findChild<QTableView *>(QStringLiteral("FileList"))->selectRow(1);
    shot("archive-dark", &dark);
    named<QPushButton>(dark, QStringLiteral("返回首页"))->click();
    shot("home-dark", &dark);
    named<QPushButton>(dark, QStringLiteral("设置"))->click();
    auto *settings = dark.findChild<SettingsDialog *>();
    QVERIFY(settings != nullptr);
    QVERIFY(QTest::qWaitForWindowExposed(settings));
    shot("settings-dark", settings);
    auto *look = named<QComboBox>(*settings, QStringLiteral("颜色"));
    look->setCurrentIndex(look->findText(QStringLiteral("浅色")));
    QVERIFY(!activeThemeTokens().darkMode);
    QVERIFY(!store.load().appearance.darkMode);
    look->setCurrentIndex(look->findText(QStringLiteral("跟随系统")));
    QVERIFY(store.load().appearance.followSystem);
    settings->close();
}

void GuiAppWindowTests::settingsAreTakenAndExplained() {
    const SettingsStore store(temp_->filePath(QStringLiteral("own.ini")));
    AppSettings start = SettingsStore::factoryDefaults();
    start.compression.maxPackMemory = 3ULL << 30; // not among the choices
    store.save(start);
    start = store.load();
    AppWindow window(store, false);
    window.show();
    named<QPushButton>(window, QStringLiteral("设置"))->click();
    auto *dialog = window.findChild<SettingsDialog *>();
    QVERIFY(dialog != nullptr);
    QVERIFY(QTest::qWaitForWindowExposed(dialog));
    QVERIFY(store.load() == start); // looking changes nothing
    shot("settings", dialog);
    QPushButton *more = nullptr;
    QPushButton *finish = nullptr;
    for (QPushButton *b : dialog->findChildren<QPushButton *>()) {
        more = b->text() == QStringLiteral("更多选项") ? b : more;
        finish = b->text() == QStringLiteral("完成") ? b : finish;
    }
    QVERIFY(more != nullptr && finish != nullptr);
    // On a small screen its buttons stay on it, wherever it was.
    QCOMPARE(tallestForm(1040, 31), 720);
    QCOMPARE(tallestForm(680, 31), 649);
    const QRect screen = dialog->screen()->availableGeometry();
    dialog->move(dialog->x(), screen.bottom() - dialog->frameGeometry().height() + 1);
    more->click();
    QTRY_COMPARE(dialog->height(), finalHeight(dialog));
    QVERIFY(dialog->frameGeometry().top() >= screen.top());
    QVERIFY(dialog->frameGeometry().bottom() <= screen.bottom());
    shot("settings-more", dialog);
    for (const QLabel *label : dialog->findChildren<QLabel *>()) {
        QVERIFY2(!label->isVisible() || label->wordWrap() ||
                     label->width() >= label->sizeHint().width(),
                 qPrintable(label->text()));
    }
    for (const QComboBox *combo : dialog->findChildren<QComboBox *>()) {
        QVERIFY2(!combo->accessibleName().isEmpty(), qPrintable(combo->currentText()));
    }

    // Every field reaches the file.
    const auto pick = [dialog, this](const QString &name, const QString &text) {
        auto *combo = named<QComboBox>(*dialog, name);
        combo->setCurrentIndex(combo->findText(text));
    };
    const auto type = [dialog, this](const QString &name, const QString &text) {
        auto *edit = named<QLineEdit>(*dialog, name);
        edit->setText(text);
        emit edit->editingFinished();
    };
    const auto tick = [dialog](const QString &start) {
        for (QCheckBox *check : dialog->findChildren<QCheckBox *>()) {
            if (check->text().startsWith(start)) {
                check->toggle();
            }
        }
    };
    pick(QStringLiteral("压缩线程"), QStringLiteral("2 线程"));
    pick(QStringLiteral("解压线程"), QStringLiteral("4 线程"));
    named<QComboBox>(*dialog, QStringLiteral("最多用多少内存"))->setCurrentIndex(1);
    pick(QStringLiteral("右键“直接压缩”存成"), QStringLiteral(".zip"));
    QVERIFY(!named<QLineEdit>(*dialog, QStringLiteral("右键“直接压缩”使用"))->isEnabled());
    named<QSlider>(*dialog, QStringLiteral("要等多久"))->setValue(placeNamed("smaller"));
    QCOMPARE(store.load().compression.tierName, QStringLiteral("smaller"));
    named<QSlider>(*dialog, QStringLiteral("要等多久"))->setValue(placeNamed("lzma2-9e-128"));
    QVERIFY(!store.load().levelByHabit); // a level chosen by hand is a fixed one
    tick(QStringLiteral("压缩窗口按文件"));
    QVERIFY(store.load().levelByHabit);
    tick(QStringLiteral("修改时间按 UTC"));
    tick(QStringLiteral("解压后再读"));
    tick(QStringLiteral("修改时间保留"));
    type(QStringLiteral("一次最多处理多少个文件"), QStringLiteral("1234"));
    type(QStringLiteral("一次最多解压出多少"), QStringLiteral("4 GiB"));
    AppSettings now = store.load();
    QCOMPARE(now.runtime.packJobs, std::optional<unsigned>(2));
    QCOMPARE(now.runtime.extractJobs, std::optional<std::size_t>(4));
    QVERIFY(now.runtime.memoryBudgetBytes.has_value());
    QCOMPARE(now.shell.archiveFormat, QStringLiteral("zip"));
    QCOMPARE(now.compression.tierName, QStringLiteral("lzma2-9e-128")); // between two levels
    QVERIFY(now.appearance.utcTimes && !now.runtime.recheckContents && now.compression.exactTimes);
    QCOMPARE(now.runtime.maxFiles, std::uint64_t{1234});
    QCOMPARE(now.runtime.maxOutputBytes, std::optional<std::uint64_t>(4ULL << 30));
    QCOMPARE(now.compression.maxPackMemory, start.compression.maxPackMemory);

    // Typing alone takes nothing; leaving the field does. A Seed takes the place of the tier.
    auto *seed = named<QLineEdit>(*dialog, QStringLiteral("默认使用"));
    seed->setText(QStringLiteral("0x00048565"));
    QVERIFY(store.load().compression.customRecipeOrSeed.isEmpty());
    emit seed->editingFinished();
    QCOMPARE(store.load().compression.customRecipeOrSeed, QStringLiteral("0x00048565"));
    QVERIFY(!dialog->findChild<QSlider *>()->isEnabled());

    // What cannot be used is explained, not taken, and 完成 leads back to it.
    now = store.load();
    type(QStringLiteral("默认使用"), QStringLiteral("no such recipe"));
    type(QStringLiteral("一次最多处理多少个文件"), QStringLiteral("0"));
    type(QStringLiteral("一次最多解压出多少"), QStringLiteral("lots"));
    QVERIFY(store.load() == now);
    shot("settings-wrong", dialog);
    finish->click();
    QVERIFY(dialog->isVisible());
    type(QStringLiteral("默认使用"), QString());
    type(QStringLiteral("一次最多处理多少个文件"), QStringLiteral("99"));
    named<QLineEdit>(*dialog, QStringLiteral("一次最多解压出多少"))->clear();
    finish->click(); // the field was not left before
    QVERIFY(!dialog->isVisible());
    now = store.load();
    QVERIFY(now.compression.customRecipeOrSeed.isEmpty());
    QCOMPARE(now.runtime.maxFiles, std::uint64_t{99});
    QVERIFY(!now.runtime.maxOutputBytes.has_value());
}

void GuiAppWindowTests::settingsCanBeReset() {
    const SettingsStore store(temp_->filePath(QStringLiteral("reset.ini")));
    AppSettings changed = SettingsStore::factoryDefaults();
    changed.runtime.maxFiles = 5;
    changed.appearance.previewPane = false;
    changed.appearance.fileView = FileView::Map;
    store.save(changed);
    AppWindow window(store, false);
    window.show();
    named<QPushButton>(window, QStringLiteral("设置"))->click();
    auto *dialog = window.findChild<SettingsDialog *>();
    QVERIFY(dialog != nullptr);
    const auto reset = [this, dialog](const QString &answer) {
        QTimer::singleShot(0, dialog, [dialog, answer]() {
            for (QMessageBox *box : dialog->findChildren<QMessageBox *>()) {
                for (QAbstractButton *b : box->buttons()) {
                    if (b->text() == answer) {
                        b->click();
                        return;
                    }
                }
            }
        });
        for (QPushButton *b : dialog->findChildren<QPushButton *>()) {
            if (b->text() == QStringLiteral("恢复默认…")) {
                b->click();
                return;
            }
        }
    };
    reset(QStringLiteral("取消"));
    QVERIFY(store.load() == changed);
    reset(QStringLiteral("恢复默认"));
    QVERIFY(store.load() == SettingsStore::factoryDefaults());
    QVERIFY(dialog->settings() == SettingsStore::factoryDefaults());
    dialog->close();
    QVERIFY(store.load() == SettingsStore::factoryDefaults());
}

QAction *GuiAppWindowTests::offered(const QString &name) const {
    for (const QMenu *menu : window_->findChildren<QMenu *>()) {
        for (QAction *action : menu->actions()) {
            if (action->text().startsWith(name) && action->isVisible() && action->isEnabled()) {
                return action;
            }
        }
    }
    return nullptr;
}

ToolWindow *GuiAppWindowTests::tool(const QString &name) {
    if (QAction *action = offered(name)) {
        action->trigger();
    }
    for (ToolWindow *w : window_->findChildren<ToolWindow *>()) {
        if (w->isVisible() && w->windowTitle() == name) {
            return w;
        }
    }
    return nullptr;
}

RecompressDialog *GuiAppWindowTests::recompressDialog() {
    if (QAction *action = offered(QStringLiteral("重新压缩"))) {
        action->trigger();
    }
    return window_->findChild<RecompressDialog *>();
}

ChangeSystem GuiAppWindowTests::ownBin() const {
    ChangeSystem s = windowsChangeSystem();
    s.recycle = [this](const QString &path) -> std::optional<QString> {
        const QString to = temp_->filePath(QStringLiteral("bin.sarc"));
        return windowsChangeSystem().move(path, to) ? std::optional(to) : std::nullopt;
    };
    s.recycles = [](const QString &, std::uint64_t) { return true; };
    return s;
}

QString GuiAppWindowTests::grownArchive(const QString &name) {
    QString last;
    for (const char *letter : {"a", "b", "c"}) {
        const QString file = temp_->filePath(name + QString::fromUtf8(letter) + ".txt");
        const QString next = temp_->filePath(name + QString::fromUtf8(letter) + ".sarc");
        if (!writeUtf8Text(toFsPath(file), letter)) {
            return {};
        }
        OperationRunner runner;
        OperationWaiter waiter(runner);
        const bool started = last.isEmpty() ? runner.startPack(makePackReq(file, next, "fastest"))
                                            : runner.startAppend(makeAppendReq(last, {file}, next));
        if (!started || !waiter.wait() || !fs::exists(toFsPath(next))) {
            return {};
        }
        last = next;
    }
    return last;
}

std::vector<QStringList> GuiAppWindowTests::layers() {
    return {{QStringLiteral("共用/a.txt"), QStringLiteral("说明.txt")},
            {QStringLiteral("共用/b.txt"), QStringLiteral("共用/深/c.txt")},
            {QStringLiteral("共用/d.txt"), QStringLiteral("后来/e.txt")}};
}

QString GuiAppWindowTests::layeredArchive() {
    QString last;
    for (std::size_t i = 0; i < layers().size(); ++i) {
        const QString src = temp_->filePath(QStringLiteral("in%1").arg(i));
        for (const QString &name : layers()[i]) {
            if (!writeUtf8Text(toFsPath(src + QLatin1Char('/') + name),
                               name.toUtf8().toStdString())) {
                return {};
            }
        }
        const QString next =
            temp_->filePath(i + 1 < layers().size() ? QStringLiteral("step%1.sarc").arg(i)
                                                    : QStringLiteral("历史.sarc"));
        OperationRunner runner;
        OperationWaiter waiter(runner);
        const bool started = last.isEmpty() ? runner.startPack(makePackReq(src, next, "fastest"))
                                            : runner.startAppend(makeAppendReq(last, {src}, next));
        if (!started || !waiter.wait() || !fs::exists(toFsPath(next))) {
            return {};
        }
        last = next;
    }
    return last;
}

void GuiAppWindowTests::historyStepsAreCounted() {
    QCOMPARE(historySteps({}).size(), std::size_t{1});
    std::vector<seedarc::experimental::ListedFile> files(4);
    files[0].size = 5;
    files[0].modified = -7;
    files[1].size = UINT64_MAX;
    files[1].modified = -9;
    files[2].generation = 2; // nothing is left of 1
    files[2].modified = 3;
    files[3].generation = 2;
    files[3].modified = 4;
    const auto steps = historySteps(files);
    QCOMPARE(steps.size(), std::size_t{3});
    QCOMPARE(steps[0].files, std::uint64_t{2});
    QCOMPARE(steps[0].bytes, UINT64_MAX);
    QCOMPARE(steps[0].latest, std::int64_t{-7});
    QCOMPARE(steps[1].files, std::uint64_t{0});
    QCOMPARE(steps[2].latest, std::int64_t{4});
}

void GuiAppWindowTests::historyShowsEarlierStates() {
    const QString archive = layeredArchive();
    QVERIFY(!archive.isEmpty());
    open(archive);
    auto *strip = window_->findChild<HistoryStrip *>();
    auto *cells = strip->findChild<QListWidget *>();
    auto *history = named<QPushButton>(*window_, QStringLiteral("历史"));
    QVERIFY(history != nullptr && !strip->isVisible());
    history->click();
    QVERIFY(strip->isVisible());
    QVERIFY(
        SettingsStore(temp_->filePath(QStringLiteral("settings.ini"))).load().appearance.history);
    QCOMPARE(cells->count(), 3);
    QCOMPARE(strip->step(), 2);
    QVERIFY(cells->item(1)->text().startsWith(QStringLiteral("第 2 次 · 2 个文件 · ")));
    QVERIFY(cells->item(1)->toolTip().contains(QStringLiteral("文件自己的时间")));
    QVERIFY(button(*window_, QStringLiteral("回到最新")) == nullptr);
    shot("history");

    enter(QStringLiteral("共用"));
    QCOMPARE(names().size(), 4);
    table()->selectRow(static_cast<int>(names().indexOf(QStringLiteral("a.txt"))));
    cells->setFocus();
    QCoreApplication::processEvents();
    const QPoint before = table()->mapTo(window_.get(), QPoint());
    cells->setCurrentRow(1);
    QCoreApplication::processEvents();
    QCOMPARE(table()->mapTo(window_.get(), QPoint()), before); // nothing jumps
    QVERIFY(names().contains(QStringLiteral("b.txt")) &&
            !names().contains(QStringLiteral("d.txt")));
    QCOMPARE(selectedNames(*table()), QStringList{QStringLiteral("a.txt")});
    QVERIFY(button(*window_, QStringLiteral("回到最新")) != nullptr);
    shot("history-past");

    // Nothing can be changed here, by button, menu, key or dropping.
    QVERIFY(!button(*window_, QStringLiteral("添加"))->isEnabled());
    QVERIFY(!button(*window_, QStringLiteral("删除"))->isEnabled());
    QTest::keyClick(table(), Qt::Key_Delete);
    QVERIFY(!window_->isBusy());
    for (const char *name : {"重新压缩", "合并压缩包", "拆分压缩包"}) {
        QVERIFY2(offered(QString::fromUtf8(name)) == nullptr, name);
    }
    QVERIFY(button(*window_, QStringLiteral("解压所选"))->isEnabled());

    // The folder stays as long as it is there; a search looks at that state only.
    enter(QStringLiteral("深"));
    cells->setCurrentRow(0);
    QCOMPARE(names(), QStringList{QStringLiteral("a.txt")});
    auto *search = named<QLineEdit>(*window_, QStringLiteral("在压缩包里查找"));
    search->setText(QStringLiteral(".txt"));
    QTRY_COMPARE(table()->model()->rowCount(), 2);
    cells->setCurrentRow(1);
    QCOMPARE(table()->model()->rowCount(), 4);
    search->clear();
    QTRY_COMPARE(table()->model()->rowCount(), 3);

    button(*window_, QStringLiteral("回到最新"))->click();
    QCOMPARE(strip->step(), 2);
    QCOMPARE(names().size(), 4);
    QVERIFY(button(*window_, QStringLiteral("添加"))->isEnabled());
    QVERIFY(offered(QStringLiteral("重新压缩")) != nullptr);

    // Closing the strip never leaves one in the past without a sign of it.
    cells->setCurrentRow(0);
    QCOMPARE(names().size(), 1);
    history->click();
    QVERIFY(!strip->isVisible());
    QCOMPARE(names().size(), 4);
    history->click();

    // Another archive starts at its latest; one of another format has no history.
    cells->setCurrentRow(0);
    open(sarc_);
    QCOMPARE(cells->count(), 1);
    QVERIFY(button(*window_, QStringLiteral("添加"))->isEnabled());
    open(foreignFixture("tree.zip"));
    QVERIFY(!strip->isVisible() && !history->isVisible());
    open(archive);
    QVERIFY(strip->isVisible());

    AppSettings settings;
    settings.appearance.history = true;
    settings.appearance.followSystem = false;
    const SettingsStore other(temp_->filePath(QStringLiteral("dark.ini")));
    other.save(settings);
    AppWindow dark(other);
    dark.show();
    dark.openArchive(archive);
    QTRY_VERIFY_WITH_TIMEOUT(!dark.isBusy() && dark.findChild<HistoryStrip *>()->isVisible(),
                             60'000);
    dark.findChild<HistoryStrip *>()->findChild<QListWidget *>()->setCurrentRow(1);
    shot("history-dark", &dark);
}

void GuiAppWindowTests::historyExtractsEarlierStates() {
    const QString archive = layeredArchive();
    QVERIFY(!archive.isEmpty());
    open(archive);
    named<QPushButton>(*window_, QStringLiteral("历史"))->click();
    auto *cells = window_->findChild<HistoryStrip *>()->findChild<QListWidget *>();
    const auto matches = [this](const QString &folder, const QStringList &want) {
        const auto got = snapshotTree(temp_->fsChild(folder));
        if (!got || got->files.size() != static_cast<std::size_t>(want.size())) {
            return false;
        }
        return std::ranges::all_of(want, [&](const QString &name) {
            QFile file(temp_->filePath(folder + QLatin1Char('/') + name));
            return file.open(QIODevice::ReadOnly) && file.readAll() == name.toUtf8();
        });
    };
    QStringList held;
    for (int step = 0; step < 3; ++step) {
        held += layers()[static_cast<std::size_t>(step)];
        cells->setCurrentRow(step);
        button(*window_, QStringLiteral("全部解压"))->click();
        waitIdle();
        const QString folder = step == 2 ? QStringLiteral("历史")
                                         : QStringLiteral("历史（第 %1 次添加后）").arg(step + 1);
        QVERIFY2(matches(folder, held), qPrintable(folder));
    }

    // A folder chosen in the past does not bring along what came later, dragged neither.
    cells->setCurrentRow(1);
    table()->selectRow(static_cast<int>(names().indexOf(QStringLiteral("共用"))));
    button(*window_, QStringLiteral("解压所选"))->click();
    waitIdle();
    const QStringList common{QStringLiteral("共用/a.txt"), QStringLiteral("共用/b.txt"),
                             QStringLiteral("共用/深/c.txt")};
    QVERIFY(matches(QStringLiteral("历史（第 2 次添加后） (2)"), common));
    std::shared_ptr<DragOut> drag;
    window_->setDragger([&drag](const std::shared_ptr<DragOut> &d) { drag = d; });
    window_->dragOut();
    QVERIFY(drag != nullptr);
    drag->drop();
    drag->start();
    QStringList dragged;
    for (std::size_t i = 0; i < drag->items().size(); ++i) {
        const SubtreeItem &item = drag->items()[i];
        if (!item.folder) {
            const auto local = drag->waitFor(i);
            QVERIFY(local.has_value());
            QFile file(*local);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), item.path.toUtf8());
            dragged += item.path;
        }
    }
    dragged.sort();
    QCOMPARE(dragged, common);
    drag->close();
}

void GuiAppWindowTests::historyOfOneAddition() {
    open(sarc_);
    named<QPushButton>(*window_, QStringLiteral("历史"))->click();
    auto *strip = window_->findChild<HistoryStrip *>();
    QCOMPARE(strip->lastStep(), 0);
    bool told = false;
    for (const QLabel *label : strip->findChildren<QLabel *>()) {
        told = told || label->text().startsWith(QStringLiteral("只添加过一次"));
    }
    QVERIFY(told);
    window_->resize(window_->minimumSize());
    QCoreApplication::processEvents();
    window_->resize(window_->minimumSize()); // the preview pane was still in the way before
    QCoreApplication::processEvents();
    QCOMPARE(window_->size(), window_->minimumSize());
    shot("history-one-small");
}

void GuiAppWindowTests::historyOfManyFiles() {
    seedarc::experimental::ArchiveListing full;
    for (int i = 0; i < 100'000; ++i) {
        seedarc::experimental::ListedFile file;
        file.path = "d" + std::to_string(i / 100) + "/f" + std::to_string(i) + ".jpg";
        file.size = 1'000;
        file.generation = static_cast<std::uint32_t>(i / 100); // 1,000 additions
        full.files.push_back(std::move(file));
    }
    ArchiveView view;
    view.resize(1'000, 640);
    view.setHistoryShown(true);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QElapsedTimer timer;
    timer.start();
    view.showArchive(QStringLiteral("x.sarc"), std::move(full));
    qInfo("1000 additions, 100000 files: %lld ms", static_cast<long long>(timer.restart()));
    auto *cells = view.findChild<HistoryStrip *>()->findChild<QListWidget *>();
    cells->setCurrentRow(899);
    const qint64 past = timer.restart();
    const QStringList files = view.pathsToExtract({});
    qInfo("an earlier state: %lld ms, its %lld paths: %lld ms", static_cast<long long>(past),
          static_cast<long long>(files.size()), static_cast<long long>(timer.elapsed()));
    QCOMPARE(files.size(), 90'000);
    QCOMPARE(view.pathsToExtract({QStringLiteral("d7")}).size(), 100);
    QCOMPARE(view.listing().files.size(), std::size_t{100'000}); // what is kept for coming back
    QVERIFY(past < 3'000);
}

void GuiAppWindowTests::toolsAreForOwnArchivesOnly() {
    open(foreignFixture("tree.zip"));
    for (const char *name : {"重新压缩", "合并压缩包", "拆分压缩包"}) {
        QVERIFY2(offered(QString::fromUtf8(name)) == nullptr, name);
    }
}

void GuiAppWindowTests::recompressesTheOpenArchive() {
    const QString archive = grownArchive(QStringLiteral("x"));
    QVERIFY(!archive.isEmpty());
    window_->setChangeSystem(ownBin());
    open(archive);
    const auto before = readBytes(toFsPath(archive));
    RecompressDialog *dialog = recompressDialog();
    QVERIFY(dialog != nullptr);
    auto *keep = dialog->findChild<QCheckBox *>();
    QCOMPARE(keep->text(),
             QStringLiteral("沿用原来的压缩方式：%1").arg(tierDisplayName("fastest")));
    auto *level = named<QSlider>(*dialog, QStringLiteral("要等多久"));
    QVERIFY(keep->isChecked() && !level->isEnabled());
    shot("recompress", dialog);
    applyAppTheme(*qApp, true);
    shot("recompress-dark", dialog);
    applyAppTheme(*qApp, false);
    keep->setChecked(false);
    QVERIFY(level->isEnabled());
    level->setValue(level->maximum());
    button(*dialog, QStringLiteral("更多选项"))->click();
    shot("recompress-more", dialog);
    button(*dialog, QStringLiteral("开始重新压缩"))->click();
    waitIdle();
    auto *banner = window_->findChild<TaskBanner *>();
    QTRY_VERIFY_WITH_TIMEOUT(banner->text().startsWith(QStringLiteral("重新压缩好了")), 30'000);
    waitIdle();
    shot("recompressed");
    QCOMPARE(window_->openedArchive(), archive);
    QCOMPARE(names().size(), 3);
    const auto description = seedarc::experimental::describe_archive(toFsPath(archive));
    QVERIFY(description.has_value());
    QCOMPARE(description->generations.size(), std::size_t{1});
    QCOMPARE(description->recipe, std::string(seedarc::experimental::tiers().front().recipe));

    button(*banner, QStringLiteral("撤销"))->click();
    waitIdle();
    QTRY_VERIFY_WITH_TIMEOUT(readBytes(toFsPath(archive)) == before, 30'000);
    waitIdle();
}

void GuiAppWindowTests::recompressedNoSmallerAsks() {
    // Packed once at that level already: the very same bytes again.
    const QString archive = temp_->filePath(QStringLiteral("x.sarc"));
    fs::copy_file(toFsPath(sarc_), toFsPath(archive));
    window_->setChangeSystem(ownBin());
    open(archive);
    const auto stamp = fileStamp(archive);
    const auto beside = [this]() {
        return QDir(temp_->fsPath()).entryList({QStringLiteral("*.sarc")}).size();
    };
    for (const bool replace : {false, true}) {
        RecompressDialog *dialog = recompressDialog();
        QVERIFY(dialog != nullptr);
        button(*dialog, QStringLiteral("开始重新压缩"))->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTRY_VERIFY_WITH_TIMEOUT(window_->findChild<QMessageBox *>() != nullptr, 60'000);
        auto *box = window_->findChild<QMessageBox *>();
        QVERIFY(box->text().contains(QStringLiteral("没有变小")));
        shot("recompress-no-smaller", box);
        QVERIFY(fileStamp(archive) == stamp);
        QCOMPARE(beside(), 2); // it waits there
        button(*box, replace ? QStringLiteral("换成新的") : QStringLiteral("保留原来的"))->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        waitIdle();
        if (!replace) {
            QVERIFY(fileStamp(archive) == stamp);
            QTRY_COMPARE(beside(), 1);
        }
    }
    auto *banner = window_->findChild<TaskBanner *>();
    QTRY_VERIFY_WITH_TIMEOUT(banner->text().startsWith(QStringLiteral("重新压缩好了")), 30'000);
    waitIdle();
    QVERIFY(fileStamp(archive) != stamp);
    QCOMPARE(beside(), 2); // the old one, in what stands for the bin
}

void GuiAppWindowTests::recompressesIntoAnother() {
    const QString archive = grownArchive(QStringLiteral("x"));
    QVERIFY(!archive.isEmpty());
    open(archive);
    const auto stamp = fileStamp(archive);
    RecompressDialog *dialog = recompressDialog();
    QVERIFY(dialog != nullptr);
    button(*dialog, QStringLiteral("更多选项"))->click();
    for (QCheckBox *box : dialog->findChildren<QCheckBox *>()) {
        if (box->text().startsWith(QStringLiteral("另存为新的包"))) {
            box->click();
        }
    }
    auto *name = named<QLineEdit>(*dialog, QStringLiteral("新压缩包的名称"));
    QVERIFY(name->isVisible());
    auto *start = button(*dialog, QStringLiteral("开始重新压缩"));
    name->setText(QStringLiteral("a:b"));
    QVERIFY(!start->isEnabled());
    name->setText(QStringLiteral("另一个.sarc")); // the extension is not doubled
    QVERIFY(start->isEnabled());
    shot("recompress-separate", dialog);
    start->click();
    const QString other = temp_->filePath(QStringLiteral("另一个.sarc"));
    QTRY_COMPARE_WITH_TIMEOUT(window_->openedArchive(), other, 30'000);
    waitIdle();
    QCOMPARE(names().size(), 3);
    QVERIFY(fileStamp(archive) == stamp);
}

void GuiAppWindowTests::mergesInItsOwnWindow() {
    const QString first = grownArchive(QStringLiteral("x"));
    const QString second = grownArchive(QStringLiteral("y"));
    QVERIFY(!first.isEmpty() && !second.isEmpty());
    // From the home view, without an open archive.
    button(*window_, QStringLiteral("合并压缩包"))->click();
    auto *tools = window_->findChild<MergeWindow *>();
    QVERIFY(tools != nullptr && tools->isVisible());
    auto *start = button(*tools, QStringLiteral("开始合并"));
    QVERIFY(start != nullptr && !start->isEnabled());
    shot("tool-merge-empty", tools);
    // Each archive it is opened for joins the list, once.
    open(first);
    QCOMPARE(tool(QStringLiteral("合并压缩包")), tools);
    QCOMPARE(tool(QStringLiteral("合并压缩包")), tools);
    QCOMPARE(tools->archives(), QStringList{first});
    QVERIFY(!start->isEnabled());

    // An earlier state of the same archive holds the same paths; a folder is passed over.
    const QString earlier = temp_->filePath(QStringLiteral("xb.sarc"));
    dropOn(*tools, {earlier, temp_->filePath({})});
    QCOMPARE(tools->archives(), (QStringList{first, earlier}));
    auto *issues = tools->findChild<QPlainTextEdit *>();
    QTRY_VERIFY_WITH_TIMEOUT(issues->isVisible(), 30'000);
    QVERIFY2(issues->toPlainText().contains(QStringLiteral("有 2 个文件")) &&
                 issues->toPlainText().contains(QStringLiteral("第 1 个和第 2 个里都有：xa.txt")),
             qPrintable(issues->toPlainText()));
    QVERIFY(!start->isEnabled());
    shot("tool-merge-conflict", tools);
    button(*tools, QStringLiteral("移除"))->click();
    QVERIFY(!issues->isVisible());
    // Not an archive at all.
    dropOn(*tools, {temp_->filePath(QStringLiteral("xa.txt"))});
    QTRY_VERIFY_WITH_TIMEOUT(issues->isVisible(), 30'000);
    QVERIFY2(issues->toPlainText().startsWith(QStringLiteral("“xa.txt”：")),
             qPrintable(issues->toPlainText()));
    button(*tools, QStringLiteral("移除"))->click();

    dropOn(*tools, {second});
    button(*tools, QStringLiteral("上移"))->click();
    QCOMPARE(tools->archives(), (QStringList{second, first}));
    QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), 30'000);
    // What dragging a row comes to: checked again, in the new order.
    auto *model = tools->findChild<QListWidget *>()->model();
    for (const QStringList &order : {QStringList{first, second}, QStringList{second, first}}) {
        QVERIFY(model->moveRow({}, 1, {}, 0));
        QCOMPARE(tools->archives(), order);
        QVERIFY(!start->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), 30'000);
    }
    named<QLineEdit>(*tools, QStringLiteral("新压缩包的名称"))->setText(QStringLiteral("合在一起"));
    QVERIFY(!start->isEnabled()); // until that is checked too
    QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), 30'000);
    shot("tool-merge", tools);
    applyAppTheme(*qApp, true);
    tools->applyColors();
    shot("tool-merge-dark", tools);
    applyAppTheme(*qApp, false);
    tools->applyColors();
    start->click();
    QTRY_VERIFY_WITH_TIMEOUT(!tools->isBusy(), 60'000);
    auto *banner = tools->findChild<TaskBanner *>();
    QVERIFY2(banner->text().startsWith(QStringLiteral("合并好了")), qPrintable(banner->text()));
    // The name is taken now; another one follows.
    QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), 30'000);
    QVERIFY(hasLabel(*tools, QStringLiteral("合在一起 (2).sarc")));
    shot("tool-merged", tools);
    button(*banner, QStringLiteral("打开"))->click();
    waitIdle();
    QCOMPARE(window_->openedArchive(), temp_->filePath(QStringLiteral("合在一起.sarc")));
    QCOMPARE(names().size(), 6);
    const auto listing = seedarc::experimental::list_archive(toFsPath(window_->openedArchive()));
    QVERIFY(listing.has_value());
    QCOMPARE(listing->files.front().path, std::string("ya.txt")); // in the order of the list
}

void GuiAppWindowTests::splitsInItsOwnWindow() {
    const QString archive = grownArchive(QStringLiteral("x"));
    QVERIFY(!archive.isEmpty());
    open(archive);
    ToolWindow *tools = tool(QStringLiteral("拆分压缩包"));
    QVERIFY(tools != nullptr);
    auto *cells = tools->findChild<StepCells *>();
    QTRY_COMPARE_WITH_TIMEOUT(cells->count(), 3, 30'000);
    auto *start = button(*tools, QStringLiteral("开始拆分"));
    QVERIFY(!start->isEnabled());
    // By a click anywhere on it, and by the space bar.
    const auto click = [cells](int cell) {
        QTest::mouseClick(cells->viewport(), Qt::LeftButton, {},
                          cells->visualItemRect(cells->item(cell)).center());
    };
    click(0);
    click(1);
    click(1);
    cells->setCurrentRow(2);
    cells->setFocus();
    QTest::keyClick(cells, Qt::Key_Space);
    QCOMPARE(cells->ticked(), (QList<std::uint32_t>{0, 2}));
    QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), 30'000);
    shot("tool-split", tools);
    applyAppTheme(*qApp, true);
    tools->applyColors();
    shot("tool-split-dark", tools);
    applyAppTheme(*qApp, false);
    tools->applyColors();
    for (const QLabel *label : tools->findChildren<QLabel *>()) {
        QVERIFY2(!label->isVisible() || label->height() >= label->heightForWidth(label->width()),
                 qPrintable(label->text()));
    }
    start->click();
    auto *banner = tools->findChild<TaskBanner *>();
    QTRY_VERIFY_WITH_TIMEOUT(banner->text().startsWith(QStringLiteral("拆分好了")), 60'000);
    shot("tool-split-done", tools);
    button(*banner, QStringLiteral("打开"))->click();
    waitIdle();
    QCOMPARE(names(), (QStringList{QStringLiteral("xa.txt"), QStringLiteral("xc.txt")}));

    // Opened for another one, it shows that one; one that is gone is explained.
    QCOMPARE(tool(QStringLiteral("拆分压缩包")), tools);
    QTRY_COMPARE_WITH_TIMEOUT(cells->count(), 2, 30'000);
    tools->takeArchive(temp_->filePath(QStringLiteral("nothing.sarc")));
    QTRY_VERIFY_WITH_TIMEOUT(hasLabel(*tools, QStringLiteral("读不了这个压缩包")), 30'000);
    QCOMPARE(cells->count(), 0);
    QVERIFY(!start->isEnabled());
}

void GuiAppWindowTests::toolThatRunsAsksBeforeClosing() {
    // Large enough to be still at it when the answer comes.
    QVERIFY(writeBytes(temp_->fsChild(QStringLiteral("big.bin")),
                       makeDeterministicBytes(64 * 1024 * 1024, 11)));
    const QString archive = temp_->filePath(QStringLiteral("x.sarc"));
    {
        OperationRunner runner;
        OperationWaiter waiter(runner);
        QVERIFY(runner.startPack(
            makePackReq(temp_->filePath(QStringLiteral("big.bin")), archive, "fastest")));
        QVERIFY(waiter.wait());
    }
    const QString other = grownArchive(QStringLiteral("y"));
    open(archive);
    QPointer<ToolWindow> tools = tool(QStringLiteral("合并压缩包"));
    QVERIFY(tools != nullptr);
    tools->takeArchive(other);
    auto *start = button(*tools, QStringLiteral("开始合并"));
    QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), 30'000);
    start->click();
    QVERIFY(tools->isBusy());
    // Closing the main window comes to the same question.
    QVERIFY(!window_->close());
    QVERIFY(window_->isVisible());
    auto *box = tools->findChild<QMessageBox *>();
    QVERIFY(box != nullptr);
    button(*box, QStringLiteral("取消并关闭"))->click();
    QTRY_VERIFY_WITH_TIMEOUT(tools == nullptr, 60'000);
    QVERIFY(!hasSeedarcTempLeftovers(temp_->fsPath()));
    QCOMPARE(QDir(temp_->fsPath()).entryList({QStringLiteral("*.sarc")}).size(), 4);
    QVERIFY(window_->close());
}

void GuiAppWindowTests::changesAreShownSmoothly() {
    const auto fading = [this]() {
        return window_->findChildren<QWidget *>(QStringLiteral("FadingPicture")).size();
    };
    const QByteArray before = qgetenv("SEEDARC_GUI_NO_ANIMATIONS");
    const auto restore = qScopeGuard([&before]() { qputenv("SEEDARC_GUI_NO_ANIMATIONS", before); });
    qputenv("SEEDARC_GUI_NO_ANIMATIONS", "1");
    open(sarc_);
    QCOMPARE(fading(), 0); // turned off, nothing moves
    const auto dialogHeights = [this](int &more, int &less) {
        auto *dialog = drop({shared_->filePath(QStringLiteral("src"))});
        button(*dialog, QStringLiteral("更多选项"))->click();
        QTest::qWait(400);
        more = dialog->height();
        shot("motion-compress", dialog);
        button(*dialog, QStringLiteral("收起更多选项"))->click();
        QTest::qWait(400);
        less = dialog->height();
        dialog->reject();
        QTRY_VERIFY_WITH_TIMEOUT(window_->findChild<CompressDialog *>() == nullptr, 5'000);
    };
    named<QPushButton>(*window_, QStringLiteral("返回首页"))->click();
    int more = 0;
    int less = 0;
    dialogHeights(more, less);
    QVERIFY(more > less);

    qputenv("SEEDARC_GUI_NO_ANIMATIONS", "0");
    if (!animationsEnabled()) {
        QSKIP("animations are turned off in Windows");
    }
    int moreMoved = 0;
    int lessMoved = 0;
    dialogHeights(moreMoved, lessMoved); // ends where it would without
    QCOMPARE(moreMoved, more);
    QCOMPARE(lessMoved, less);

    window_->openArchive(sarc_);
    QTRY_COMPARE_WITH_TIMEOUT(window_->openedArchive(), sarc_, 60'000);
    QCOMPARE(fading(), 1);
    QVERIFY(names().contains(QStringLiteral("a"))); // there from the start
    QTRY_COMPARE_WITH_TIMEOUT(fading(), 0, 5'000);

    // Faster than the fading: each step counts, the pictures do not pile up.
    for (const char *folder : {"a", "b", "c", "d"}) {
        enter(QString::fromUtf8(folder));
        QVERIFY(fading() <= 2); // the list and the preview
    }
    QCOMPARE(names(), QStringList{QStringLiteral("e")});
    QTest::qWait(40);
    shot("motion-folder");
    QTRY_COMPARE_WITH_TIMEOUT(fading(), 0, 5'000);

    // The banner rises into its place and fades from there.
    auto *banner = window_->findChild<TaskBanner *>();
    banner->showResult(QStringLiteral("好了"));
    const int low = banner->y();
    QVERIFY(low >= window_->height());
    QTest::qWait(60);
    shot("motion-banner");
    QTRY_VERIFY_WITH_TIMEOUT(banner->geometry().bottom() < window_->height() - 40, 5'000);
    banner->dismiss();
    QVERIFY(!banner->isVisible());
    QCOMPARE(fading(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(fading(), 0, 5'000);

    // Leaving in the middle of it.
    named<QPushButton>(*window_, QStringLiteral("返回首页"))->click();
    window_.reset();
}

void GuiAppWindowTests::paletteIsReadable() {
    for (const bool dark : {false, true}) {
        const ThemeTokens t = themeTokens(dark);
        for (const QColor &ink : {t.text, t.textSecondary, t.textMuted, t.accentFg}) {
            for (const QColor &under :
                 {t.bgWindow, t.bgRail, t.bgOverlay, t.bgHover, t.bgSelected, t.accentSoft}) {
                QVERIFY2(contrast(ink, under) >= 4.5, qPrintable(QStringLiteral("%1 on %2: %3")
                                                                     .arg(ink.name(), under.name())
                                                                     .arg(contrast(ink, under))));
            }
        }
        for (const QColor &under : {t.accent, t.accentHover, t.accentPressed}) {
            QVERIFY(contrast(t.accentText, under) >= 4.5);
        }
        QVERIFY(contrast(t.err, t.bgWindow) >= 4.5);
        for (const QColor &line : {t.border, t.iconMuted, t.scrollHandle}) {
            QVERIFY(contrast(line, t.bgWindow) >= 3.0);
        }
    }
    for (std::size_t i = 0; i < kSpaceKinds; ++i) {
        for (const bool inside : {false, true}) {
            QVERIFY(contrast(Qt::white, spaceColor(static_cast<SpaceKind>(i), inside)) >= 4.5);
        }
    }
}

QTEST_MAIN(GuiAppWindowTests)
#include "gui_app_window_tests.moc"
