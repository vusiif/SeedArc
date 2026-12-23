// SPDX-License-Identifier: GPL-3.0-or-later
// thumbs <archive>...: opens each in the real window, as tiles, and tells when pictures appear.
// It is linked against seedarc_gui_widgets; settings go to a temporary file.
#include "app_window.hpp"
#include "archive_browser_model.hpp"
#include "thumbnail_loader.hpp"
#include "tile_view.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

#include <cstdio>
#include <memory>
#include <psapi.h>

using namespace seedarc::gui;

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    const QTemporaryDir temp;
    const SettingsStore store(temp.filePath("s.ini"));
    AppSettings settings;
    settings.appearance.fileView = FileView::Tiles;
    store.save(settings);
    std::FILE *out = std::fopen("thumbs.md", "wb");
    std::fputs(
        "| archive | visible | first s | visible s | batch s | pictures | held MiB | peak MiB "
        "| leaving s |\n| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n",
        out);
    const QStringList archives = app.arguments().sliced(1);
    for (const QString &archive : archives) {
        for (const bool anyway : {false, true}) {
            auto window = std::make_unique<AppWindow>(store, false);
            window->show();
            window->openArchive(archive);
            auto *loader = window->findChild<ThumbnailLoader *>();
            auto *tiles = window->findChild<TileView *>();
            (void)QTest::qWaitFor([&] { return !window->isBusy() && tiles->isVisible(); }, 60'000);
            QTest::qWait(150);
            QElapsedTimer timer;
            timer.start();
            const std::uint64_t held = loader->heldBack();
            if (anyway) {
                if (held == 0) {
                    continue;
                }
                loader->loadAnyway();
            }
            int pictures = 0;
            double first = 0;
            double seen = 0;
            QObject::connect(loader, &ThumbnailLoader::loaded, loader, [&] {
                first = pictures++ == 0 ? timer.elapsed() / 1000.0 : first;
                if (pictures == tiles->visibleRows().size()) {
                    seen = timer.elapsed() / 1000.0;
                }
            });
            (void)QTest::qWaitFor([&] { return !loader->isWorking(); }, 120'000);
            const double all = timer.elapsed() / 1000.0;
            PROCESS_MEMORY_COUNTERS memory{};
            GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof memory);
            const auto visible = tiles->visibleRows().size();
            // Again, and close the window half a second later.
            loader->forgetArchive();
            window.reset();
            window = std::make_unique<AppWindow>(store, false);
            window->show();
            window->openArchive(archive);
            loader = window->findChild<ThumbnailLoader *>();
            tiles = window->findChild<TileView *>();
            (void)QTest::qWaitFor([&] { return !window->isBusy() && tiles->isVisible(); }, 60'000);
            QTest::qWait(150);
            if (anyway) {
                loader->loadAnyway();
            }
            QTest::qWait(500);
            const bool working = loader->isWorking();
            timer.restart();
            window.reset();
            std::fprintf(out, "| %s%s | %lld | %.2f | %.2f | %.2f | %d | %llu | %llu | %s%.2f |\n",
                         qPrintable(archive.section('/', -1).section('\\', -1)),
                         anyway ? " (asked)" : "", static_cast<long long>(visible), first, seen,
                         all, pictures, static_cast<unsigned long long>(held >> 20),
                         static_cast<unsigned long long>(memory.PeakWorkingSetSize >> 20),
                         working ? "" : "idle ", timer.elapsed() / 1000.0);
            std::fflush(out);
        }
    }
    std::fclose(out);
}
