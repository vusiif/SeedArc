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

// Shared geometric scale (4px modular steps; >= 25% spacing increments per Refactoring UI §3.2).
namespace metrics {
inline constexpr int kSpace1 = 4;
inline constexpr int kSpace2 = 8;
inline constexpr int kSpace3 = 12;
inline constexpr int kSpace4 = 16;
inline constexpr int kSpace6 = 24;
inline constexpr int kSpace8 = 32;

inline constexpr int kCtrlPaneWidth = 320;
inline constexpr int kTopBarMinHeight = 40;
inline constexpr int kPrimaryBtnHeight = 36;
#ifdef _WIN32
inline constexpr int kCaptionControlsWidth = 144;
#else
inline constexpr int kCaptionControlsWidth = 0;
#endif
} // namespace metrics

// Type scale: three tiers for text (page title, group title, body) and one for monospace
// data. Captions and hints differ from body text by colour only, never by size.
namespace typescale {
inline constexpr qreal kPageTitle = 13.0;
inline constexpr qreal kGroupTitle = 10.5;
inline constexpr qreal kBody = 9.5;
inline constexpr qreal kData = 9.0; // monospace values, tables of hashes and recipes
} // namespace typescale

enum class PaletteId : std::uint8_t {
    Cobalt,
    Pine,
    Amber,
    Ink,
    Nord,
    Plain, // the new window's only palette (GUI-006); not among allPalettes()
};

struct PaletteMeta {
    PaletteId id = PaletteId::Cobalt;
    QString key;
    QString displayName;
    QString description;
    QColor swatchColorDark;
    QColor swatchColorLight;
    QColor previewBgDark;
    QColor previewBgLight;
};

struct ThemeTokens {
    bool darkMode = true;

    // Monotonic surface-depth ladder:
    // Dark:  bgRail < bgSunken(bgInput) < bgWindow < bgSurface < bgRaised < bgOverlay < bgHover
    // Light: bgPressed < bgRail < bgSunken < bgWindow < bgSurface < bgRaised(#fff) == bgOverlay
    QColor bgWindow;
    QColor bgRail;
    QColor bgSunken;
    QColor bgSurface;
    QColor bgRaised;
    QColor bgOverlay;
    QColor bgInput;
    QColor bgHover;
    QColor bgPressed;
    QColor bgStripe;
    QColor bgSelected;
    QColor border;
    QColor borderSubtle;
    QColor scrollHandle;

    QColor text;
    QColor textSecondary;
    QColor textMuted;
    QColor iconMuted;

    QColor accent;
    QColor accentHover;
    QColor accentPressed;
    QColor accentText;
    QColor accentFg;
    QColor accentSoft;
    QColor primaryFocus;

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
    File,
    Folder,
    Copy,
    Close,
    Refresh,
    Plus,
    ArrowUp,
    ArrowDown,
    ArrowLeft,
    Archive,
    Warning,
    Info,
    Check,
    WindowMinimize,
    WindowMaximize,
    WindowRestore,
    Append,
    Consolidate,
    History,
    Splice,
    Split,
    Remove,
    Search,
    More,
    ExtractTo,
    Document,
    Image,
    Audio,
    Video,
    SidePane,
    List,
    Tiles,
    Blocks,
};

[[nodiscard]] const std::vector<PaletteMeta> &allPalettes();
[[nodiscard]] PaletteId paletteFromKey(const QString &key);
[[nodiscard]] QString paletteKey(PaletteId id);

[[nodiscard]] ThemeTokens themeTokens(PaletteId id, bool darkMode);
[[nodiscard]] QString toCssRgba(const QColor &color);
[[nodiscard]] QPalette buildApplicationPalette(const ThemeTokens &tokens);
[[nodiscard]] QString buildApplicationStyleSheet(const ThemeTokens &tokens);
void applyTheme(QApplication &app, PaletteId id, bool darkMode);
// PaletteId::Plain and the new window's own rules on top of the common style sheet.
void applyAppTheme(QApplication &app, bool darkMode);
// What the system is set to.
[[nodiscard]] bool systemIsDark();

// Shared storage for custom painted widgets (combo chevrons, checkbox ticks, hover delegate).
[[nodiscard]] const ThemeTokens &activeThemeTokens() noexcept;
void setActiveThemeTokens(const ThemeTokens &tokens) noexcept;

[[nodiscard]] QFont uiFont(qreal pointSize = typescale::kBody);
[[nodiscard]] QFont monoFont(qreal pointSize = typescale::kData);
void configureStableVerticalScrollBar(QScrollArea *area);
void installFullRowHover(QTableView *view);
[[nodiscard]] QComboBox *makeComboBox(QWidget *parent = nullptr);
[[nodiscard]] QCheckBox *makeCheckBox(const QString &text, QWidget *parent = nullptr);

[[nodiscard]] QIcon makeIcon(IconKind kind, const QColor &color, int sizePx = 16);
[[nodiscard]] QIcon makeRotatedChevronIcon(qreal progress01, const QColor &color, int sizePx = 12);
[[nodiscard]] QIcon makeAppIcon();

} // namespace seedarc::gui
