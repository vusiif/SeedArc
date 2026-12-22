// SPDX-License-Identifier: GPL-3.0-or-later
// GUI-006 step zero: can a squarified treemap of one folder with 100 000 files be laid out and
// painted fast enough? Prints milliseconds per step; draws all items, then only the largest.
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numeric>
#include <random>
#include <vector>

struct Cell {
    QRectF box;
    int item;
};

// Squarified layout (Bruls, Huizing, van Wijk 2000); `area` sorted from largest, sum = w * h.
static std::vector<Cell> squarify(const std::vector<double> &area, QRectF free) {
    std::vector<Cell> out;
    out.reserve(area.size());
    std::size_t first = 0;
    while (first < area.size()) {
        const double side = std::min(free.width(), free.height());
        if (side <= 0) {
            break;
        }
        double sum = 0, worst = HUGE_VAL;
        std::size_t last = first;
        for (; last < area.size(); ++last) {
            const double next = sum + area[last];
            const double w = std::max(side * side * area[first] / (next * next),
                                      next * next / (side * side * area[last]));
            if (w > worst) {
                break;
            }
            worst = w;
            sum = next;
        }
        const double depth = sum / side;
        double at = 0;
        const bool wide = free.width() >= free.height();
        for (std::size_t i = first; i < last; ++i) {
            const double length = area[i] / depth;
            out.push_back({wide ? QRectF(free.x(), free.y() + at, depth, length)
                                : QRectF(free.x() + at, free.y(), length, depth),
                           static_cast<int>(i)});
            at += length;
        }
        if (wide) {
            free.setLeft(free.left() + depth);
        } else {
            free.setTop(free.top() + depth);
        }
        first = last;
    }
    return out;
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    const QSize view(1100, 560);
    const qreal dpr = 1.5;
    std::mt19937_64 random(20261222);
    std::printf("| items | drawn | sort ms | layout ms | paint ms | smaller than 3x3 px |\n"
                "| ---: | ---: | ---: | ---: | ---: | ---: |\n");
    for (const int count : {1'000, 10'000, 100'000, 1'000'000}) {
        std::vector<double> sizes(static_cast<std::size_t>(count));
        // Log-normal by hand, so that every standard library gives the same numbers.
        for (double &s : sizes) {
            double n = -6;
            for (int k = 0; k < 12; ++k) {
                n += static_cast<double>(random() >> 11) * 0x1p-53;
            }
            s = std::exp(9.0 + 2.5 * n);
        }
        for (const int limit : {count, 2'000, 500}) {
            if (limit > count) {
                continue;
            }
            std::vector<double> best(3, HUGE_VAL);
            std::size_t tiny = 0, drawn = 0;
            for (int run = 0; run < 5; ++run) {
                QElapsedTimer clock;
                clock.start();
                std::vector<double> area = sizes;
                std::sort(area.begin(), area.end(), std::greater<>());
                if (limit < count) {
                    const double rest = std::accumulate(area.begin() + limit, area.end(), 0.0);
                    area.resize(static_cast<std::size_t>(limit));
                    area.insert(std::upper_bound(area.begin(), area.end(), rest, std::greater<>()),
                                rest);
                }
                const double total = std::accumulate(area.begin(), area.end(), 0.0);
                for (double &a : area) {
                    a *= view.width() * view.height() / total;
                }
                best[0] = std::min(best[0], clock.nsecsElapsed() / 1e6);
                clock.restart();
                const std::vector<Cell> cells = squarify(area, QRectF(QPointF(), QSizeF(view)));
                best[1] = std::min(best[1], clock.nsecsElapsed() / 1e6);
                QImage image(view * dpr, QImage::Format_ARGB32_Premultiplied);
                image.setDevicePixelRatio(dpr);
                image.fill(Qt::white);
                clock.restart();
                {
                    QPainter painter(&image);
                    painter.setRenderHint(QPainter::Antialiasing);
                    painter.setPen(Qt::NoPen);
                    for (const Cell &cell : cells) {
                        painter.setBrush(QColor::fromHsv(cell.item * 47 % 360, 120, 140));
                        const QRectF box = cell.box.adjusted(1, 1, -1, -1);
                        if (box.width() > 1 && box.height() > 1) {
                            painter.drawRoundedRect(box, 4, 4);
                        }
                    }
                    painter.setPen(Qt::white);
                    for (const Cell &cell : cells) {
                        if (cell.box.width() > 60 && cell.box.height() > 24) {
                            painter.drawText(cell.box.adjusted(8, 4, -4, -4),
                                             QStringLiteral("file %1.txt").arg(cell.item));
                        }
                    }
                }
                best[2] = std::min(best[2], clock.nsecsElapsed() / 1e6);
                drawn = cells.size();
                tiny = static_cast<std::size_t>(
                    std::count_if(cells.begin(), cells.end(), [](const Cell &c) {
                        return c.box.width() < 3 || c.box.height() < 3;
                    }));
            }
            std::printf("| %d | %zu | %.2f | %.2f | %.2f | %zu |\n", count, drawn, best[0], best[1],
                        best[2], tiny);
            std::fflush(stdout);
        }
    }
    return 0;
}
