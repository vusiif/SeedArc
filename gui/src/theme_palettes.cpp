// SPDX-License-Identifier: GPL-3.0-or-later
#include "theme.hpp"

namespace seedarc::gui {

namespace {

ThemeTokens &activeThemeTokensStorage() noexcept {
    static ThemeTokens tokens = themeTokens(true);
    return tokens;
}

} // namespace

const ThemeTokens &activeThemeTokens() noexcept { return activeThemeTokensStorage(); }

void setActiveThemeTokens(const ThemeTokens &tokens) noexcept {
    activeThemeTokensStorage() = tokens;
}

// The contrasts are checked by gui.app_window (paletteIsReadable): WCAG 2.1 AA.
ThemeTokens themeTokens(bool darkMode) {
    ThemeTokens t;
    t.darkMode = darkMode;
    if (darkMode) {
        t.bgPressed = QColor(QStringLiteral("#1c212c"));
        t.bgRail = QColor(QStringLiteral("#1f2430"));
        t.bgSunken = QColor(QStringLiteral("#1f2430"));
        t.bgWindow = QColor(QStringLiteral("#181c25"));
        t.bgSurface = QColor(QStringLiteral("#181c25"));
        t.bgRaised = QColor(QStringLiteral("#222836"));
        t.bgOverlay = QColor(QStringLiteral("#222836"));
        t.bgInput = QColor(QStringLiteral("#1f2430"));
        t.bgHover = QColor(QStringLiteral("#2a3142"));
        t.bgStripe = QColor(QStringLiteral("#1b202a"));
        t.bgSelected = QColor(QStringLiteral("#2b3863"));
        t.border = QColor(QStringLiteral("#76819a"));
        t.borderSubtle = QColor(QStringLiteral("#303848"));
        t.scrollHandle = QColor(QStringLiteral("#76819a"));
        t.text = QColor(QStringLiteral("#e8ecf4"));
        t.textSecondary = QColor(QStringLiteral("#bcc5d6"));
        t.textMuted = QColor(QStringLiteral("#9aa5b8"));
        t.iconMuted = QColor(QStringLiteral("#8d98ad"));
        t.accent = QColor(QStringLiteral("#7f9cff"));
        t.accentHover = QColor(QStringLiteral("#96aeff"));
        t.accentPressed = QColor(QStringLiteral("#6b88ec"));
        t.accentText = QColor(QStringLiteral("#0e1530"));
        t.accentFg = QColor(QStringLiteral("#8ea8ff"));
        t.accentSoft = QColor(QStringLiteral("#28345c"));
        t.primaryFocus = QColor(QStringLiteral("#ffffff"));
        t.ok = QColor(QStringLiteral("#4ade80"));
        t.okSoft = QColor(QStringLiteral("#173326"));
        t.warn = QColor(QStringLiteral("#fbbf24"));
        t.warnSoft = QColor(QStringLiteral("#382c16"));
        t.err = QColor(QStringLiteral("#ff9a9f"));
        t.errSoft = QColor(QStringLiteral("#3d1e24"));
    } else {
        t.bgPressed = QColor(QStringLiteral("#e3e8f1"));
        t.bgRail = QColor(QStringLiteral("#f5f7fa"));
        t.bgSunken = QColor(QStringLiteral("#f5f7fa"));
        t.bgWindow = QColor(QStringLiteral("#ffffff"));
        t.bgSurface = QColor(QStringLiteral("#ffffff"));
        t.bgRaised = QColor(QStringLiteral("#ffffff"));
        t.bgOverlay = QColor(QStringLiteral("#ffffff"));
        t.bgInput = QColor(QStringLiteral("#f5f7fa"));
        t.bgHover = QColor(QStringLiteral("#eef2f8"));
        t.bgStripe = QColor(QStringLiteral("#fafbfd"));
        t.bgSelected = QColor(QStringLiteral("#e2e9fc"));
        t.border = QColor(QStringLiteral("#7f899b"));
        t.borderSubtle = QColor(QStringLiteral("#dfe4ec"));
        t.scrollHandle = QColor(QStringLiteral("#7c879b"));
        t.text = QColor(QStringLiteral("#1b2230"));
        t.textSecondary = QColor(QStringLiteral("#414b5c"));
        t.textMuted = QColor(QStringLiteral("#5b6578"));
        t.iconMuted = QColor(QStringLiteral("#667085"));
        t.accent = QColor(QStringLiteral("#3056d3"));
        t.accentHover = QColor(QStringLiteral("#2849bb"));
        t.accentPressed = QColor(QStringLiteral("#213d9e"));
        t.accentText = QColor(QStringLiteral("#ffffff"));
        t.accentFg = QColor(QStringLiteral("#3056d3"));
        t.accentSoft = QColor(QStringLiteral("#e8edfc"));
        t.primaryFocus = QColor(QStringLiteral("#b9c8fb"));
        t.ok = QColor(QStringLiteral("#116b33"));
        t.okSoft = QColor(QStringLiteral("#e2f3e8"));
        t.warn = QColor(QStringLiteral("#9a3412"));
        t.warnSoft = QColor(QStringLiteral("#fae9d8"));
        t.err = QColor(QStringLiteral("#b4232f"));
        t.errSoft = QColor(QStringLiteral("#fbe4e4"));
    }
    return t;
}

QString toCssRgba(const QColor &color) {
    if (color.alpha() >= 255) {
        return color.name(QColor::HexRgb);
    }
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(color.red())
        .arg(color.green())
        .arg(color.blue())
        .arg(color.alpha());
}

} // namespace seedarc::gui
