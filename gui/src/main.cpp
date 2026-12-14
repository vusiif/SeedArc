// SPDX-License-Identifier: GPL-3.0-or-later
#include "main_window.hpp"
#include "theme.hpp"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QString>
#include <QStyleFactory>

#include <optional>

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
    parser.addOption(paletteOpt);
    parser.addOption(themeOpt);
    parser.addOption(pageOpt);
    parser.addOption(openOpt);
    parser.parse(app.arguments());

    seedarc::gui::MainWindow window;

    const QString paletteKey = parser.value(paletteOpt).trimmed();
    const QString themeStr = parser.value(themeOpt).trimmed().toLower();
    std::optional<bool> darkOverride;
    if (themeStr == QStringLiteral("dark")) {
        darkOverride = true;
    } else if (themeStr == QStringLiteral("light")) {
        darkOverride = false;
    }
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
