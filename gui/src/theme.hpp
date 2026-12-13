// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QPalette>
#include <QString>

#include <cstdint>
#include <vector>

class QApplication;
class QCheckBox;
class QComboBox;
class QScrollArea;
class QTableView;
class QWidget;

namespace seedarc::gui {

enum class PaletteId : std::uint8_t {
    Cobalt,
    Pine,
    Amber,
    Ink,
    Nord,
};

struct PaletteMeta {
    PaletteId id = PaletteId::Cobalt;
    QString key;
    QString displayName;
    QString description;
    QColor swatchColor;
};

struct ThemeTokens {
    bool darkMode = true;

    QColor bgWindow;
    QColor bgRail;
    QColor bgSurface;
    QColor bgSurface2;
    QColor bgElevated;
    QColor bgInput;
    QColor bgHover;
    QColor bgStripe;
    QColor bgSelected;
    QColor border;
    QColor borderSubtle;
    QColor scrollHandle;

    QColor text;
    QColor textSecondary;
    QColor textMuted;

    QColor accent;
    QColor accentHover;
    QColor accentText;
    QColor accentFg;
    QColor accentSoft;

    QColor ok;
    QColor okSoft;
    QColor warn;
    QColor warnSoft;
    QColor err;
    QColor errSoft;
};

enum class IconKind : std::uint8_t {
    Browse,
    Pack,
    Settings,
    Sun,
    Moon,
    File,
    Folder,
    Copy,
    ChevronDown,
    ChevronRight,
};

[[nodiscard]] const std::vector<PaletteMeta> &allPalettes();
[[nodiscard]] PaletteId paletteFromKey(const QString &key);
[[nodiscard]] QString paletteKey(PaletteId id);

[[nodiscard]] ThemeTokens themeTokens(PaletteId id, bool darkMode);
[[nodiscard]] QString toCssRgba(const QColor &color);
[[nodiscard]] QPalette buildApplicationPalette(const ThemeTokens &tokens);
[[nodiscard]] QString buildApplicationStyleSheet(const ThemeTokens &tokens);
void applyTheme(QApplication &app, PaletteId id, bool darkMode);

// Shared storage for custom painted widgets (combo chevrons, checkbox ticks, hover delegate).
[[nodiscard]] const ThemeTokens &activeThemeTokens() noexcept;
void setActiveThemeTokens(const ThemeTokens &tokens) noexcept;

[[nodiscard]] QFont uiFont(qreal pointSize = 9.5);
[[nodiscard]] QFont monoFont(qreal pointSize = 9.0);
void configureStableVerticalScrollBar(QScrollArea *area);
void installFullRowHover(QTableView *view);
[[nodiscard]] QComboBox *makeComboBox(QWidget *parent = nullptr);
[[nodiscard]] QCheckBox *makeCheckBox(const QString &text, QWidget *parent = nullptr);

[[nodiscard]] QIcon makeIcon(IconKind kind, const QColor &color, int sizePx = 16);

} // namespace seedarc::gui
