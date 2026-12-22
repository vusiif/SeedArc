// SPDX-License-Identifier: GPL-3.0-or-later
#include "app_window.hpp"
#include "main_window.hpp"
#include "quick_window.hpp"
#include "settings_store.hpp"
#include "shell_request.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"
#include "window_frame.hpp"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QPushButton>
#include <QString>
#include <QStyleFactory>

#include <optional>

namespace {

// Explorer's right-click commands (SHELL-001): a small window of its own, no main window.
int runShellAction(QApplication &app, const QString &actionName, const QString &listFile,
                   std::optional<bool> darkOverride) {
    using namespace seedarc::gui;
    const SettingsStore store;
    const AppSettings settings = store.load();
    const AppearanceConfig &look = settings.appearance;
    applyAppTheme(app, darkOverride.value_or(look.followSystem ? systemIsDark() : look.darkMode));
    themeTitleBars(app);

    const auto action = parseShellAction(actionName);
    const ShellList list =
        action ? readShellList(listFile)
               : ShellList{{}, QStringLiteral("不认识的右键操作：%1").arg(actionName.left(100))};
    if (!list.error.isEmpty()) {
        QMessageBox box(QMessageBox::Warning, QStringLiteral("SeedArc"), list.error);
        box.setTextFormat(Qt::PlainText);
        styleThemedMessageBox(&box, box.addButton(QStringLiteral("确定"), QMessageBox::AcceptRole));
        box.exec();
        return 2;
    }

    QuickWindow window(*action, list.paths, settings, store);
    // Not when the last window closes: between the dialog and the progress there may be none.
    QApplication::setQuitOnLastWindowClosed(false);
    QObject::connect(&window, &QuickWindow::closed, &app, &QCoreApplication::quit,
                     Qt::QueuedConnection);
    window.start();
    app.exec();
    return window.exitCode();
}

} // namespace

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    if (QStyleFactory::keys().contains(QStringLiteral("Fusion"), Qt::CaseInsensitive)) {
        app.setStyle(QStringLiteral("Fusion"));
    }
    app.setApplicationName(QStringLiteral("SeedArc"));
    app.setOrganizationName(QStringLiteral("SeedArc"));
    app.setFont(seedarc::gui::uiFont());
    app.setWindowIcon(seedarc::gui::makeAppIcon());

    QCommandLineParser parser;
    const QCommandLineOption paletteOpt(
        QStringLiteral("palette"), QStringLiteral("Preview palette key"), QStringLiteral("key"));
    const QCommandLineOption themeOpt(QStringLiteral("theme"),
                                      QStringLiteral("Preview theme mode (dark|light)"),
                                      QStringLiteral("mode"));
    const QCommandLineOption pageOpt(
        QStringLiteral("page"),
        QStringLiteral("Initial page (browse|pack|append|consolidate|splice|settings)"),
        QStringLiteral("name"));
    const QCommandLineOption openOpt(QStringLiteral("open"),
                                     QStringLiteral("Open an archive in Browse page"),
                                     QStringLiteral("path"));
    const QCommandLineOption shellOpt(
        QStringLiteral("shell"),
        QStringLiteral(
            "Explorer command (compress-quick|compress-dialog|extract-quick|extract-dialog)"),
        QStringLiteral("action"));
    const QCommandLineOption listOpt(
        QStringLiteral("list"),
        QStringLiteral("File in %TEMP%\\SeedArc with the selected paths (read once, then deleted)"),
        QStringLiteral("file"));
    // Hidden from users until the new window can do everything the old one does (GUI-006).
    const QCommandLineOption newUiOpt(QStringLiteral("new-ui"),
                                      QStringLiteral("Start the redesigned window"));
    parser.addOption(newUiOpt);
    parser.addOption(paletteOpt);
    parser.addOption(themeOpt);
    parser.addOption(pageOpt);
    parser.addOption(openOpt);
    parser.addOption(shellOpt);
    parser.addOption(listOpt);
    parser.parse(app.arguments());

    const QString paletteKey = parser.value(paletteOpt).trimmed();
    const QString themeStr = parser.value(themeOpt).trimmed().toLower();
    std::optional<bool> darkOverride;
    if (themeStr == QStringLiteral("dark")) {
        darkOverride = true;
    } else if (themeStr == QStringLiteral("light")) {
        darkOverride = false;
    }
    if (parser.isSet(shellOpt)) {
        return runShellAction(app, parser.value(shellOpt), parser.value(listOpt), darkOverride);
    }

    if (parser.isSet(newUiOpt)) {
        seedarc::gui::themeTitleBars(app);
        seedarc::gui::AppWindow window{seedarc::gui::SettingsStore{}, darkOverride};
        window.show();
        const QString path = parser.value(openOpt).trimmed();
        if (!path.isEmpty()) {
            window.openArchive(path);
        }
        return app.exec();
    }

    seedarc::gui::MainWindow window;
    if (!paletteKey.isEmpty() || darkOverride.has_value()) {
        window.applyStartupThemeOverride(paletteKey, darkOverride);
    }

    const QString pageStr = parser.value(pageOpt).trimmed().toLower();
    if (pageStr == QStringLiteral("browse")) {
        window.selectModule(seedarc::gui::MainWindow::ModuleIndex::Browse);
    } else if (pageStr == QStringLiteral("pack")) {
        window.selectModule(seedarc::gui::MainWindow::ModuleIndex::Pack);
    } else if (pageStr == QStringLiteral("append")) {
        window.selectModule(seedarc::gui::MainWindow::ModuleIndex::Append);
    } else if (pageStr == QStringLiteral("consolidate")) {
        window.selectModule(seedarc::gui::MainWindow::ModuleIndex::Consolidate);
    } else if (pageStr == QStringLiteral("splice")) {
        window.selectModule(seedarc::gui::MainWindow::ModuleIndex::Splice);
    } else if (pageStr == QStringLiteral("settings")) {
        window.selectModule(seedarc::gui::MainWindow::ModuleIndex::Settings);
    }

    const QString openPath = parser.value(openOpt).trimmed();
    if (!openPath.isEmpty()) {
        window.openArchiveInBrowse(openPath);
    }

    window.show();
    return app.exec();
}
