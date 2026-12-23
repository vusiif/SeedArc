// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QPalette>
#include <QString>

#include <cstdint>

class QApplication;
class QCheckBox;
class QComboBox;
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

#ifdef _WIN32
inline constexpr int kCaptionControlsWidth = 144;
#else
inline constexpr int kCaptionControlsWidth = 0;
#endif
} // namespace metrics

// Type scale: three tiers for text (page title, group title, body) and one for monospace
// data. Captions and hints differ from body text by colour only, never by size.
namespace typescale {
inline constexpr qreal kGroupTitle = 10.5;
inline constexpr qreal kBody = 9.5;
inline constexpr qreal kData = 9.0; // monospace values, tables of hashes and recipes
} // namespace typescale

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
    Pack,
    Settings,
    File,
    Folder,
    Close,
    Plus,
    ArrowLeft,
    Archive,
    Info,
    Check,
    WindowMinimize,
    WindowMaximize,
    WindowRestore,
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

[[nodiscard]] ThemeTokens themeTokens(bool darkMode);
[[nodiscard]] QString toCssRgba(const QColor &color);
[[nodiscard]] QPalette buildApplicationPalette(const ThemeTokens &tokens);
[[nodiscard]] QString buildApplicationStyleSheet(const ThemeTokens &tokens);
void applyAppTheme(QApplication &app, bool darkMode);
// What the system is set to.
[[nodiscard]] bool systemIsDark();

// Shared storage for custom painted widgets (combo chevrons, checkbox ticks, hover delegate).
[[nodiscard]] const ThemeTokens &activeThemeTokens() noexcept;
void setActiveThemeTokens(const ThemeTokens &tokens) noexcept;

[[nodiscard]] QFont uiFont(qreal pointSize = typescale::kBody);
[[nodiscard]] QComboBox *makeComboBox(QWidget *parent = nullptr);
[[nodiscard]] QCheckBox *makeCheckBox(const QString &text, QWidget *parent = nullptr);

[[nodiscard]] QIcon makeIcon(IconKind kind, const QColor &color, int sizePx = 16);
[[nodiscard]] QIcon makeRotatedChevronIcon(qreal progress01, const QColor &color, int sizePx = 12);
[[nodiscard]] QIcon makeAppIcon();

} // namespace seedarc::gui
