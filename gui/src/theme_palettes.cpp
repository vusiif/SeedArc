// SPDX-License-Identifier: GPL-3.0-or-later
#include "theme.hpp"

namespace seedarc::gui {

namespace {

ThemeTokens &activeThemeTokensStorage() noexcept {
    static ThemeTokens tokens = themeTokens(PaletteId::Cobalt, true);
    return tokens;
}

} // namespace

const ThemeTokens &activeThemeTokens() noexcept { return activeThemeTokensStorage(); }

void setActiveThemeTokens(const ThemeTokens &tokens) noexcept {
    activeThemeTokensStorage() = tokens;
}

const std::vector<PaletteMeta> &allPalettes() {
    static const std::vector<PaletteMeta> kPalettes{
        PaletteMeta{
            .id = PaletteId::Cobalt,
            .key = QStringLiteral("cobalt"),
            .displayName = QStringLiteral("曜石蓝"),
            .description = QStringLiteral("冷中性灰 + 克制钴蓝"),
            .swatchColorDark = QColor(QStringLiteral("#6baeff")),
            .swatchColorLight = QColor(QStringLiteral("#1d4ed8")),
            .previewBgDark = QColor(QStringLiteral("#20252e")),
            .previewBgLight = QColor(QStringLiteral("#f2f4f8")),
        },
        PaletteMeta{
            .id = PaletteId::Pine,
            .key = QStringLiteral("pine"),
            .displayName = QStringLiteral("森林松青"),
            .description = QStringLiteral("炭灰/素纸 + 松青强调"),
            .swatchColorDark = QColor(QStringLiteral("#3dd9a0")),
            .swatchColorLight = QColor(QStringLiteral("#0b7a53")),
            .previewBgDark = QColor(QStringLiteral("#1e2521")),
            .previewBgLight = QColor(QStringLiteral("#f2f6f3")),
        },
        PaletteMeta{
            .id = PaletteId::Amber,
            .key = QStringLiteral("amber"),
            .displayName = QStringLiteral("暖岩琥珀"),
            .description = QStringLiteral("温润石墨/米纸 + 琥珀金"),
            .swatchColorDark = QColor(QStringLiteral("#f59e3d")),
            .swatchColorLight = QColor(QStringLiteral("#b34a0a")),
            .previewBgDark = QColor(QStringLiteral("#24221e")),
            .previewBgLight = QColor(QStringLiteral("#f5f2ec")),
        },
        PaletteMeta{
            .id = PaletteId::Ink,
            .key = QStringLiteral("ink"),
            .displayName = QStringLiteral("极简水墨"),
            .description = QStringLiteral("零彩度黑白灰高对比"),
            .swatchColorDark = QColor(QStringLiteral("#ebebeb")),
            .swatchColorLight = QColor(QStringLiteral("#18181b")),
            .previewBgDark = QColor(QStringLiteral("#1e1e1e")),
            .previewBgLight = QColor(QStringLiteral("#f3f3f5")),
        },
        PaletteMeta{
            .id = PaletteId::Nord,
            .key = QStringLiteral("nord"),
            .displayName = QStringLiteral("深海青蓝"),
            .description = QStringLiteral("北欧低眩光灰蓝 + 青碧"),
            .swatchColorDark = QColor(QStringLiteral("#6bd5e4")),
            .swatchColorLight = QColor(QStringLiteral("#0b7282")),
            .previewBgDark = QColor(QStringLiteral("#242b37")),
            .previewBgLight = QColor(QStringLiteral("#eff3f8")),
        },
    };
    return kPalettes;
}

PaletteId paletteFromKey(const QString &key) {
    const QString normalized = key.trimmed().toLower();
    for (const PaletteMeta &meta : allPalettes()) {
        if (meta.key == normalized) {
            return meta.id;
        }
    }
    return PaletteId::Cobalt;
}

QString paletteKey(PaletteId id) {
    for (const PaletteMeta &meta : allPalettes()) {
        if (meta.id == id) {
            return meta.key;
        }
    }
    return QStringLiteral("cobalt");
}

// All 5x2 palettes are calibrated against WCAG 2.1 AA via check_contrast.py:
// >= 4.5:1 across all 430 text/surface/badge/error pairs and >= 3.0:1 across all 70 UI graphics.
// Surface lightness forms a monotonic elevation ladder in both dark and light modes.
ThemeTokens themeTokens(PaletteId id, bool darkMode) {
    ThemeTokens t;
    t.darkMode = darkMode;

    switch (id) {
    case PaletteId::Cobalt:
        if (darkMode) {
            t.bgRail = QColor(QStringLiteral("#13161b"));
            t.bgPressed = QColor(QStringLiteral("#14171d"));
            t.bgSunken = QColor(QStringLiteral("#161920"));
            t.bgInput = t.bgSunken;
            t.bgWindow = QColor(QStringLiteral("#1b1f26"));
            t.bgSurface = QColor(QStringLiteral("#20252e"));
            t.bgRaised = QColor(QStringLiteral("#272d38"));
            t.bgOverlay = QColor(QStringLiteral("#2e3542"));
            t.bgHover = QColor(QStringLiteral("#323a48"));
            t.bgStripe = QColor(QStringLiteral("#1e222a"));
            t.bgSelected = QColor(QStringLiteral("#1e3556"));
            t.border = QColor(QStringLiteral("#747f94"));
            t.borderSubtle = QColor(QStringLiteral("#343c4a"));
            t.scrollHandle = QColor(QStringLiteral("#717d94"));
            t.text = QColor(QStringLiteral("#eef2f8"));
            t.textSecondary = QColor(QStringLiteral("#b9c3d4"));
            t.textMuted = QColor(QStringLiteral("#9da8bc"));
            t.iconMuted = QColor(QStringLiteral("#8894aa"));
            t.accent = QColor(QStringLiteral("#256fee"));
            t.accentHover = QColor(QStringLiteral("#1d4ed8"));
            t.accentPressed = QColor(QStringLiteral("#1e40af"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#6baeff"));
            t.accentSoft = QColor(QStringLiteral("#1d2f4d"));
            t.primaryFocus = QColor(QStringLiteral("#ffffff"));
            t.ok = QColor(QStringLiteral("#4ade80"));
            t.okSoft = QColor(QStringLiteral("#173326"));
            t.warn = QColor(QStringLiteral("#fbbf24"));
            t.warnSoft = QColor(QStringLiteral("#382c16"));
            t.err = QColor(QStringLiteral("#fca5a5"));
            t.errSoft = QColor(QStringLiteral("#3d1e24"));
        } else {
            t.bgPressed = QColor(QStringLiteral("#dde3ec"));
            t.bgRail = QColor(QStringLiteral("#e5eaf0"));
            t.bgSunken = QColor(QStringLiteral("#ebeef4"));
            t.bgWindow = QColor(QStringLiteral("#f2f4f8"));
            t.bgSurface = QColor(QStringLiteral("#f7f9fc"));
            t.bgRaised = QColor(QStringLiteral("#ffffff"));
            t.bgOverlay = t.bgRaised;
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#e7ecf4"));
            t.bgStripe = QColor(QStringLiteral("#f8fafd"));
            t.bgSelected = QColor(QStringLiteral("#dbeafe"));
            t.border = QColor(QStringLiteral("#798494"));
            t.borderSubtle = QColor(QStringLiteral("#d5dce6"));
            t.scrollHandle = QColor(QStringLiteral("#707c8e"));
            t.text = QColor(QStringLiteral("#151a22"));
            t.textSecondary = QColor(QStringLiteral("#404a59"));
            t.textMuted = QColor(QStringLiteral("#555f70"));
            t.iconMuted = QColor(QStringLiteral("#657082"));
            t.accent = QColor(QStringLiteral("#1d4ed8"));
            t.accentHover = QColor(QStringLiteral("#1e40af"));
            t.accentPressed = QColor(QStringLiteral("#1e3a8a"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#1d4ed8"));
            t.accentSoft = QColor(QStringLiteral("#e4ecfc"));
            t.primaryFocus = QColor(QStringLiteral("#bfdbfe"));
            t.ok = QColor(QStringLiteral("#116b33"));
            t.okSoft = QColor(QStringLiteral("#e2f3e8"));
            t.warn = QColor(QStringLiteral("#9a3412"));
            t.warnSoft = QColor(QStringLiteral("#fae9d8"));
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = QColor(QStringLiteral("#fbe4e4"));
        }
        return t;

    case PaletteId::Plain:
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

    case PaletteId::Pine:
        if (darkMode) {
            t.bgRail = QColor(QStringLiteral("#111513"));
            t.bgPressed = QColor(QStringLiteral("#121715"));
            t.bgSunken = QColor(QStringLiteral("#141917"));
            t.bgInput = t.bgSunken;
            t.bgWindow = QColor(QStringLiteral("#181e1b"));
            t.bgSurface = QColor(QStringLiteral("#1e2521"));
            t.bgRaised = QColor(QStringLiteral("#252e29"));
            t.bgOverlay = QColor(QStringLiteral("#2c3731"));
            t.bgHover = QColor(QStringLiteral("#313d36"));
            t.bgStripe = QColor(QStringLiteral("#1b211e"));
            t.bgSelected = QColor(QStringLiteral("#193b2e"));
            t.border = QColor(QStringLiteral("#718378"));
            t.borderSubtle = QColor(QStringLiteral("#303c35"));
            t.scrollHandle = QColor(QStringLiteral("#6e8276"));
            t.text = QColor(QStringLiteral("#edf4f0"));
            t.textSecondary = QColor(QStringLiteral("#b5c6bc"));
            t.textMuted = QColor(QStringLiteral("#99aca1"));
            t.iconMuted = QColor(QStringLiteral("#84988d"));
            t.accent = QColor(QStringLiteral("#0f865b"));
            t.accentHover = QColor(QStringLiteral("#0b6b48"));
            t.accentPressed = QColor(QStringLiteral("#09583b"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#3dd9a0"));
            t.accentSoft = QColor(QStringLiteral("#163529"));
            t.primaryFocus = QColor(QStringLiteral("#ffffff"));
            t.ok = QColor(QStringLiteral("#74e888"));
            t.okSoft = QColor(QStringLiteral("#193520"));
            t.warn = QColor(QStringLiteral("#facc15"));
            t.warnSoft = QColor(QStringLiteral("#373014"));
            t.err = QColor(QStringLiteral("#fca5a5"));
            t.errSoft = QColor(QStringLiteral("#3d1e22"));
        } else {
            t.bgPressed = QColor(QStringLiteral("#dce4df"));
            t.bgRail = QColor(QStringLiteral("#e5ebe7"));
            t.bgSunken = QColor(QStringLiteral("#eaf0ec"));
            t.bgWindow = QColor(QStringLiteral("#f2f6f3"));
            t.bgSurface = QColor(QStringLiteral("#f7faf8"));
            t.bgRaised = QColor(QStringLiteral("#ffffff"));
            t.bgOverlay = t.bgRaised;
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#e6efe9"));
            t.bgStripe = QColor(QStringLiteral("#f8fbf9"));
            t.bgSelected = QColor(QStringLiteral("#d5f0e4"));
            t.border = QColor(QStringLiteral("#72857a"));
            t.borderSubtle = QColor(QStringLiteral("#d1ded6"));
            t.scrollHandle = QColor(QStringLiteral("#6a7d72"));
            t.text = QColor(QStringLiteral("#151f19"));
            t.textSecondary = QColor(QStringLiteral("#3d4d44"));
            t.textMuted = QColor(QStringLiteral("#516359"));
            t.iconMuted = QColor(QStringLiteral("#61756a"));
            t.accent = QColor(QStringLiteral("#0b7a53"));
            t.accentHover = QColor(QStringLiteral("#086142"));
            t.accentPressed = QColor(QStringLiteral("#064e35"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#076645"));
            t.accentSoft = QColor(QStringLiteral("#e0f2ea"));
            t.primaryFocus = QColor(QStringLiteral("#a7f3d0"));
            t.ok = QColor(QStringLiteral("#156b26"));
            t.okSoft = QColor(QStringLiteral("#e2f3e4"));
            t.warn = QColor(QStringLiteral("#9a3412"));
            t.warnSoft = QColor(QStringLiteral("#fae9d8"));
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = QColor(QStringLiteral("#fbe4e4"));
        }
        return t;

    case PaletteId::Amber:
        if (darkMode) {
            t.bgRail = QColor(QStringLiteral("#151412"));
            t.bgPressed = QColor(QStringLiteral("#161512"));
            t.bgSunken = QColor(QStringLiteral("#181714"));
            t.bgInput = t.bgSunken;
            t.bgWindow = QColor(QStringLiteral("#1e1c19"));
            t.bgSurface = QColor(QStringLiteral("#24221e"));
            t.bgRaised = QColor(QStringLiteral("#2c2924"));
            t.bgOverlay = QColor(QStringLiteral("#34312b"));
            t.bgHover = QColor(QStringLiteral("#39352f"));
            t.bgStripe = QColor(QStringLiteral("#211f1c"));
            t.bgSelected = QColor(QStringLiteral("#40301b"));
            t.border = QColor(QStringLiteral("#817a6e"));
            t.borderSubtle = QColor(QStringLiteral("#3c3730"));
            t.scrollHandle = QColor(QStringLiteral("#827a6d"));
            t.text = QColor(QStringLiteral("#f4f0ea"));
            t.textSecondary = QColor(QStringLiteral("#c4bcb0"));
            t.textMuted = QColor(QStringLiteral("#a79e90"));
            t.iconMuted = QColor(QStringLiteral("#91887a"));
            t.accent = QColor(QStringLiteral("#d97b1c"));
            t.accentHover = QColor(QStringLiteral("#c26b14"));
            t.accentPressed = QColor(QStringLiteral("#ba6512"));
            t.accentText = QColor(QStringLiteral("#120d08"));
            t.accentFg = QColor(QStringLiteral("#f59e3d"));
            t.accentSoft = QColor(QStringLiteral("#3c2a17"));
            t.primaryFocus = QColor(QStringLiteral("#120d08"));
            t.ok = QColor(QStringLiteral("#4ade80"));
            t.okSoft = QColor(QStringLiteral("#193322"));
            t.warn = QColor(QStringLiteral("#fde047"));
            t.warnSoft = QColor(QStringLiteral("#3a3316"));
            t.err = QColor(QStringLiteral("#fca5a5"));
            t.errSoft = QColor(QStringLiteral("#3f2021"));
        } else {
            t.bgPressed = QColor(QStringLiteral("#e0dad0"));
            t.bgRail = QColor(QStringLiteral("#e9e4dc"));
            t.bgSunken = QColor(QStringLiteral("#eee9e1"));
            t.bgWindow = QColor(QStringLiteral("#f5f2ec"));
            t.bgSurface = QColor(QStringLiteral("#faf8f4"));
            t.bgRaised = QColor(QStringLiteral("#ffffff"));
            t.bgOverlay = t.bgRaised;
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#eee8de"));
            t.bgStripe = QColor(QStringLiteral("#faf8f4"));
            t.bgSelected = QColor(QStringLiteral("#fbe8cd"));
            t.border = QColor(QStringLiteral("#847c70"));
            t.borderSubtle = QColor(QStringLiteral("#ddd6cb"));
            t.scrollHandle = QColor(QStringLiteral("#7a7266"));
            t.text = QColor(QStringLiteral("#1d1a16"));
            t.textSecondary = QColor(QStringLiteral("#4a433a"));
            t.textMuted = QColor(QStringLiteral("#5d564b"));
            t.iconMuted = QColor(QStringLiteral("#6e665a"));
            // Hue-rotated toward red-orange (H ≈ 22-24 deg) so darkened amber avoids muddy brown.
            t.accent = QColor(QStringLiteral("#b34a0a"));
            t.accentHover = QColor(QStringLiteral("#963d07"));
            t.accentPressed = QColor(QStringLiteral("#7d3205"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#963d07"));
            t.accentSoft = QColor(QStringLiteral("#fae8da"));
            t.primaryFocus = QColor(QStringLiteral("#fed7aa"));
            t.ok = QColor(QStringLiteral("#116b33"));
            t.okSoft = QColor(QStringLiteral("#e3f2e7"));
            t.warn = QColor(QStringLiteral("#92400e"));
            t.warnSoft = QColor(QStringLiteral("#faf0d7"));
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = QColor(QStringLiteral("#fbe4e4"));
        }
        return t;

    case PaletteId::Ink:
        if (darkMode) {
            t.bgRail = QColor(QStringLiteral("#101010"));
            t.bgPressed = QColor(QStringLiteral("#111111"));
            t.bgSunken = QColor(QStringLiteral("#131313"));
            t.bgInput = t.bgSunken;
            t.bgWindow = QColor(QStringLiteral("#181818"));
            t.bgSurface = QColor(QStringLiteral("#1e1e1e"));
            t.bgRaised = QColor(QStringLiteral("#262626"));
            t.bgOverlay = QColor(QStringLiteral("#2e2e2e"));
            t.bgHover = QColor(QStringLiteral("#333333"));
            t.bgStripe = QColor(QStringLiteral("#1b1b1b"));
            t.bgSelected = QColor(QStringLiteral("#333333"));
            t.border = QColor(QStringLiteral("#787878"));
            t.borderSubtle = QColor(QStringLiteral("#343434"));
            t.scrollHandle = QColor(QStringLiteral("#787878"));
            t.text = QColor(QStringLiteral("#f2f2f2"));
            t.textSecondary = QColor(QStringLiteral("#bcbcbc"));
            t.textMuted = QColor(QStringLiteral("#9e9e9e"));
            t.iconMuted = QColor(QStringLiteral("#888888"));
            t.accent = QColor(QStringLiteral("#ebebeb"));
            t.accentHover = QColor(QStringLiteral("#ffffff"));
            t.accentPressed = QColor(QStringLiteral("#d4d4d4"));
            t.accentText = QColor(QStringLiteral("#111111"));
            t.accentFg = QColor(QStringLiteral("#ededed"));
            t.accentSoft = QColor(QStringLiteral("#2f2f2f"));
            t.primaryFocus = QColor(QStringLiteral("#111111"));
            t.ok = QColor(QStringLiteral("#4ade80"));
            t.okSoft = QColor(QStringLiteral("#173221"));
            t.warn = QColor(QStringLiteral("#fbbf24"));
            t.warnSoft = QColor(QStringLiteral("#382c15"));
            t.err = QColor(QStringLiteral("#fca5a5"));
            t.errSoft = QColor(QStringLiteral("#3d1e21"));
        } else {
            t.bgPressed = QColor(QStringLiteral("#dedee1"));
            t.bgRail = QColor(QStringLiteral("#e7e7e9"));
            t.bgSunken = QColor(QStringLiteral("#ececef"));
            t.bgWindow = QColor(QStringLiteral("#f3f3f5"));
            t.bgSurface = QColor(QStringLiteral("#f8f8fa"));
            t.bgRaised = QColor(QStringLiteral("#ffffff"));
            t.bgOverlay = t.bgRaised;
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#eaeaed"));
            t.bgStripe = QColor(QStringLiteral("#f9f9fb"));
            t.bgSelected = QColor(QStringLiteral("#e2e2e6"));
            t.border = QColor(QStringLiteral("#7b7b84"));
            t.borderSubtle = QColor(QStringLiteral("#d6d6dc"));
            t.scrollHandle = QColor(QStringLiteral("#707079"));
            t.text = QColor(QStringLiteral("#111113"));
            t.textSecondary = QColor(QStringLiteral("#43434a"));
            t.textMuted = QColor(QStringLiteral("#585861"));
            t.iconMuted = QColor(QStringLiteral("#696973"));
            t.accent = QColor(QStringLiteral("#18181b"));
            t.accentHover = QColor(QStringLiteral("#27272a"));
            t.accentPressed = QColor(QStringLiteral("#09090b"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#18181b"));
            t.accentSoft = QColor(QStringLiteral("#e8e8ec"));
            t.primaryFocus = QColor(QStringLiteral("#a1a1aa"));
            t.ok = QColor(QStringLiteral("#116b33"));
            t.okSoft = QColor(QStringLiteral("#e2f3e8"));
            t.warn = QColor(QStringLiteral("#9a3412"));
            t.warnSoft = QColor(QStringLiteral("#fae9d8"));
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = QColor(QStringLiteral("#fbe4e4"));
        }
        return t;

    case PaletteId::Nord:
        if (darkMode) {
            t.bgRail = QColor(QStringLiteral("#161b23"));
            t.bgPressed = QColor(QStringLiteral("#171c24"));
            t.bgSunken = QColor(QStringLiteral("#191f28"));
            t.bgInput = t.bgSunken;
            t.bgWindow = QColor(QStringLiteral("#1e242e"));
            t.bgSurface = QColor(QStringLiteral("#242b37"));
            t.bgRaised = QColor(QStringLiteral("#2b3442"));
            t.bgOverlay = QColor(QStringLiteral("#333d4e"));
            t.bgHover = QColor(QStringLiteral("#384355"));
            t.bgStripe = QColor(QStringLiteral("#212833"));
            t.bgSelected = QColor(QStringLiteral("#223e4d"));
            t.border = QColor(QStringLiteral("#7a88a0"));
            t.borderSubtle = QColor(QStringLiteral("#3a4558"));
            t.scrollHandle = QColor(QStringLiteral("#7989a3"));
            t.text = QColor(QStringLiteral("#ebf1f9"));
            t.textSecondary = QColor(QStringLiteral("#bac6d8"));
            t.textMuted = QColor(QStringLiteral("#a4b2c7"));
            t.iconMuted = QColor(QStringLiteral("#8a99b0"));
            t.accent = QColor(QStringLiteral("#4cb6c7"));
            t.accentHover = QColor(QStringLiteral("#62c4d4"));
            t.accentPressed = QColor(QStringLiteral("#3aa2b3"));
            t.accentText = QColor(QStringLiteral("#0d1417"));
            t.accentFg = QColor(QStringLiteral("#6bd5e4"));
            t.accentSoft = QColor(QStringLiteral("#1b3742"));
            t.primaryFocus = QColor(QStringLiteral("#0d1417"));
            t.ok = QColor(QStringLiteral("#6ee7b7"));
            t.okSoft = QColor(QStringLiteral("#183830"));
            t.warn = QColor(QStringLiteral("#fbbf24"));
            t.warnSoft = QColor(QStringLiteral("#3a3019"));
            t.err = QColor(QStringLiteral("#fda4af"));
            t.errSoft = QColor(QStringLiteral("#40222c"));
        } else {
            t.bgPressed = QColor(QStringLiteral("#d7e0ea"));
            t.bgRail = QColor(QStringLiteral("#e1e8f0"));
            t.bgSunken = QColor(QStringLiteral("#e8eef5"));
            t.bgWindow = QColor(QStringLiteral("#eff3f8"));
            t.bgSurface = QColor(QStringLiteral("#f5f8fc"));
            t.bgRaised = QColor(QStringLiteral("#ffffff"));
            t.bgOverlay = t.bgRaised;
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#e5edf6"));
            t.bgStripe = QColor(QStringLiteral("#f7fafd"));
            t.bgSelected = QColor(QStringLiteral("#d4edf2"));
            t.border = QColor(QStringLiteral("#718196"));
            t.borderSubtle = QColor(QStringLiteral("#cedae6"));
            t.scrollHandle = QColor(QStringLiteral("#67778c"));
            t.text = QColor(QStringLiteral("#15202e"));
            t.textSecondary = QColor(QStringLiteral("#3c4a5d"));
            t.textMuted = QColor(QStringLiteral("#516074"));
            t.iconMuted = QColor(QStringLiteral("#627287"));
            t.accent = QColor(QStringLiteral("#0b7282"));
            t.accentHover = QColor(QStringLiteral("#085d6b"));
            t.accentPressed = QColor(QStringLiteral("#064c58"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#075f6d"));
            t.accentSoft = QColor(QStringLiteral("#dff1f4"));
            t.primaryFocus = QColor(QStringLiteral("#99f6e4"));
            t.ok = QColor(QStringLiteral("#116b33"));
            t.okSoft = QColor(QStringLiteral("#e1f2e7"));
            t.warn = QColor(QStringLiteral("#9a3412"));
            t.warnSoft = QColor(QStringLiteral("#fae9d8"));
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = QColor(QStringLiteral("#fbe4e4"));
        }
        return t;
    }

    return themeTokens(PaletteId::Cobalt, darkMode);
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
