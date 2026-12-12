// SPDX-License-Identifier: GPL-3.0-or-later
#include "main_window.hpp"

#include <QApplication>
#include <QString>
#include <QStyleFactory>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    if (QStyleFactory::keys().contains(QStringLiteral("Fusion"), Qt::CaseInsensitive)) {
        app.setStyle(QStringLiteral("Fusion"));
    }
    app.setApplicationName(QStringLiteral("SeedArc"));
    app.setOrganizationName(QStringLiteral("SeedArc"));

    seedarc::gui::MainWindow window;
    window.show();
    return app.exec();
}
