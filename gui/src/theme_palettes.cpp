// SPDX-License-Identifier: GPL-3.0-or-later
#include "theme.hpp"

namespace seedarc::gui {

namespace {

[[nodiscard]] QColor rgbaColor(int r, int g, int b, int a) noexcept { return QColor(r, g, b, a); }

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
            .displayName = QStringLiteral("1 曜石蓝"),
            .description = QStringLiteral("现代 Win11 冷中性灰 + 克制钴蓝"),
            .swatchColor = QColor(QStringLiteral("#2563eb")),
        },
        PaletteMeta{
            .id = PaletteId::Pine,
            .key = QStringLiteral("pine"),
            .displayName = QStringLiteral("2 森林松青"),
            .description = QStringLiteral("呼应 SeedArc「种子」命名的炭灰/素纸 + 松青强调"),
            .swatchColor = QColor(QStringLiteral("#10855a")),
        },
        PaletteMeta{
            .id = PaletteId::Amber,
            .key = QStringLiteral("amber"),
            .displayName = QStringLiteral("3 暖岩琥珀"),
            .description = QStringLiteral("温润石墨炭/米砂纸 + 琥珀金强调"),
            .swatchColor = QColor(QStringLiteral("#d98b1c")),
        },
        PaletteMeta{
            .id = PaletteId::Ink,
            .key = QStringLiteral("ink"),
            .displayName = QStringLiteral("4 极简水墨"),
            .description = QStringLiteral("极客零彩度黑白灰高对比"),
            .swatchColor = QColor(QStringLiteral("#d4d4d8")),
        },
        PaletteMeta{
            .id = PaletteId::Nord,
            .key = QStringLiteral("nord"),
            .displayName = QStringLiteral("5 深海青蓝"),
            .description = QStringLiteral("北欧低眩光灰蓝 + 青碧强调"),
            .swatchColor = QColor(QStringLiteral("#4cb6c7")),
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

// All 5x2 palettes are calibrated to meet WCAG 2.1 AA contrast (>= 4.5:1 for text, buttons,
// badges, active rail items, and error hints; >= 3.0:1 for borders and scrollbar handles).
ThemeTokens themeTokens(PaletteId id, bool darkMode) {
    ThemeTokens t;
    t.darkMode = darkMode;

    switch (id) {
    case PaletteId::Cobalt:
        if (darkMode) {
            t.bgWindow = QColor(QStringLiteral("#1b1e23"));
            t.bgRail = QColor(QStringLiteral("#14161a"));
            t.bgSurface = QColor(QStringLiteral("#20242b"));
            t.bgSurface2 = QColor(QStringLiteral("#252931"));
            t.bgElevated = QColor(QStringLiteral("#2e333c"));
            t.bgInput = QColor(QStringLiteral("#17191e"));
            t.bgHover = QColor(QStringLiteral("#303540"));
            t.bgStripe = QColor(QStringLiteral("#1d2027"));
            t.bgSelected = QColor(QStringLiteral("#1e3354"));
            t.border = QColor(QStringLiteral("#6b7588"));
            t.borderSubtle = QColor(QStringLiteral("#343a46"));
            t.scrollHandle = QColor(QStringLiteral("#6f7a8f"));
            t.text = QColor(QStringLiteral("#eef1f6"));
            t.textSecondary = QColor(QStringLiteral("#b4bdcc"));
            t.textMuted = QColor(QStringLiteral("#98a2b3"));
            t.accent = QColor(QStringLiteral("#2563eb"));
            t.accentHover = QColor(QStringLiteral("#1d4ed8"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#60a5fa"));
            t.accentSoft = rgbaColor(59, 130, 246, 42);
            t.ok = QColor(QStringLiteral("#4ade80"));
            t.okSoft = rgbaColor(34, 197, 94, 36);
            t.warn = QColor(QStringLiteral("#fbbf24"));
            t.warnSoft = rgbaColor(245, 158, 11, 40);
            t.err = QColor(QStringLiteral("#f87171"));
            t.errSoft = rgbaColor(239, 68, 68, 40);
        } else {
            t.bgWindow = QColor(QStringLiteral("#f2f4f7"));
            t.bgRail = QColor(QStringLiteral("#e7ebf0"));
            t.bgSurface = QColor(QStringLiteral("#ffffff"));
            t.bgSurface2 = QColor(QStringLiteral("#f5f7fa"));
            t.bgElevated = QColor(QStringLiteral("#e8ecf2"));
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#eaeef5"));
            t.bgStripe = QColor(QStringLiteral("#f9fafc"));
            t.bgSelected = QColor(QStringLiteral("#dbeafe"));
            t.border = QColor(QStringLiteral("#7d8796"));
            t.borderSubtle = QColor(QStringLiteral("#d7dde6"));
            t.scrollHandle = QColor(QStringLiteral("#737e8f"));
            t.text = QColor(QStringLiteral("#171b22"));
            t.textSecondary = QColor(QStringLiteral("#434d5b"));
            t.textMuted = QColor(QStringLiteral("#576070"));
            t.accent = QColor(QStringLiteral("#1d4ed8"));
            t.accentHover = QColor(QStringLiteral("#1e40af"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#1d4ed8"));
            t.accentSoft = rgbaColor(29, 78, 216, 24);
            t.ok = QColor(QStringLiteral("#116b33"));
            t.okSoft = rgbaColor(17, 107, 51, 22);
            t.warn = QColor(QStringLiteral("#9a3412"));
            t.warnSoft = rgbaColor(180, 83, 9, 24);
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = rgbaColor(220, 38, 38, 24);
        }
        return t;

    case PaletteId::Pine:
        if (darkMode) {
            t.bgWindow = QColor(QStringLiteral("#181c1a"));
            t.bgRail = QColor(QStringLiteral("#121614"));
            t.bgSurface = QColor(QStringLiteral("#1e2320"));
            t.bgSurface2 = QColor(QStringLiteral("#232925"));
            t.bgElevated = QColor(QStringLiteral("#2c342f"));
            t.bgInput = QColor(QStringLiteral("#141816"));
            t.bgHover = QColor(QStringLiteral("#2d3631"));
            t.bgStripe = QColor(QStringLiteral("#1b201d"));
            t.bgSelected = QColor(QStringLiteral("#1a382c"));
            t.border = QColor(QStringLiteral("#68786f"));
            t.borderSubtle = QColor(QStringLiteral("#313b35"));
            t.scrollHandle = QColor(QStringLiteral("#6e8075"));
            t.text = QColor(QStringLiteral("#edf3ef"));
            t.textSecondary = QColor(QStringLiteral("#b2c2b8"));
            t.textMuted = QColor(QStringLiteral("#94a69b"));
            t.accent = QColor(QStringLiteral("#10855a"));
            t.accentHover = QColor(QStringLiteral("#0c6e4a"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#34d399"));
            t.accentSoft = rgbaColor(24, 169, 116, 42);
            t.ok = QColor(QStringLiteral("#4ade80"));
            t.okSoft = rgbaColor(52, 211, 153, 36);
            t.warn = QColor(QStringLiteral("#facc15"));
            t.warnSoft = rgbaColor(234, 179, 8, 40);
            t.err = QColor(QStringLiteral("#f87171"));
            t.errSoft = rgbaColor(248, 113, 113, 40);
        } else {
            t.bgWindow = QColor(QStringLiteral("#f3f5f3"));
            t.bgRail = QColor(QStringLiteral("#e7ece8"));
            t.bgSurface = QColor(QStringLiteral("#ffffff"));
            t.bgSurface2 = QColor(QStringLiteral("#f4f8f5"));
            t.bgElevated = QColor(QStringLiteral("#e6eee9"));
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#e8f0eb"));
            t.bgStripe = QColor(QStringLiteral("#f9fbfa"));
            t.bgSelected = QColor(QStringLiteral("#d6f2e6"));
            t.border = QColor(QStringLiteral("#76877d"));
            t.borderSubtle = QColor(QStringLiteral("#d4dfd8"));
            t.scrollHandle = QColor(QStringLiteral("#6c7e74"));
            t.text = QColor(QStringLiteral("#161f1a"));
            t.textSecondary = QColor(QStringLiteral("#3f4f46"));
            t.textMuted = QColor(QStringLiteral("#52645a"));
            t.accent = QColor(QStringLiteral("#0b7a53"));
            t.accentHover = QColor(QStringLiteral("#086142"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#076645"));
            t.accentSoft = rgbaColor(11, 122, 83, 22);
            t.ok = QColor(QStringLiteral("#116b33"));
            t.okSoft = rgbaColor(17, 107, 51, 22);
            t.warn = QColor(QStringLiteral("#9a3412"));
            t.warnSoft = rgbaColor(180, 83, 9, 24);
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = rgbaColor(220, 38, 38, 24);
        }
        return t;

    case PaletteId::Amber:
        if (darkMode) {
            t.bgWindow = QColor(QStringLiteral("#1d1c1a"));
            t.bgRail = QColor(QStringLiteral("#161513"));
            t.bgSurface = QColor(QStringLiteral("#24221f"));
            t.bgSurface2 = QColor(QStringLiteral("#2a2824"));
            t.bgElevated = QColor(QStringLiteral("#34312c"));
            t.bgInput = QColor(QStringLiteral("#181715"));
            t.bgHover = QColor(QStringLiteral("#36332e"));
            t.bgStripe = QColor(QStringLiteral("#21201d"));
            t.bgSelected = QColor(QStringLiteral("#3f311b"));
            t.border = QColor(QStringLiteral("#787166"));
            t.borderSubtle = QColor(QStringLiteral("#3b3731"));
            t.scrollHandle = QColor(QStringLiteral("#80786d"));
            t.text = QColor(QStringLiteral("#f3f0ea"));
            t.textSecondary = QColor(QStringLiteral("#c1b9ad"));
            t.textMuted = QColor(QStringLiteral("#a39b8e"));
            t.accent = QColor(QStringLiteral("#d98b1c"));
            t.accentHover = QColor(QStringLiteral("#c07812"));
            t.accentText = QColor(QStringLiteral("#120f0a"));
            t.accentFg = QColor(QStringLiteral("#f5b041"));
            t.accentSoft = rgbaColor(217, 139, 28, 42);
            t.ok = QColor(QStringLiteral("#4ade80"));
            t.okSoft = rgbaColor(74, 222, 128, 36);
            t.warn = QColor(QStringLiteral("#fbbf24"));
            t.warnSoft = rgbaColor(251, 191, 36, 40);
            t.err = QColor(QStringLiteral("#f87171"));
            t.errSoft = rgbaColor(248, 113, 113, 40);
        } else {
            t.bgWindow = QColor(QStringLiteral("#f5f3ef"));
            t.bgRail = QColor(QStringLiteral("#eae6df"));
            t.bgSurface = QColor(QStringLiteral("#ffffff"));
            t.bgSurface2 = QColor(QStringLiteral("#f7f4ee"));
            t.bgElevated = QColor(QStringLiteral("#ece6dc"));
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#f0ece4"));
            t.bgStripe = QColor(QStringLiteral("#fbfaf7"));
            t.bgSelected = QColor(QStringLiteral("#fcecd2"));
            t.border = QColor(QStringLiteral("#877f74"));
            t.borderSubtle = QColor(QStringLiteral("#dfd8ce"));
            t.scrollHandle = QColor(QStringLiteral("#7c7469"));
            t.text = QColor(QStringLiteral("#1e1b17"));
            t.textSecondary = QColor(QStringLiteral("#4b453c"));
            t.textMuted = QColor(QStringLiteral("#5e574d"));
            t.accent = QColor(QStringLiteral("#9c5700"));
            t.accentHover = QColor(QStringLiteral("#804600"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#874a00"));
            t.accentSoft = rgbaColor(156, 87, 0, 22);
            t.ok = QColor(QStringLiteral("#116b33"));
            t.okSoft = rgbaColor(17, 107, 51, 22);
            t.warn = QColor(QStringLiteral("#9a3412"));
            t.warnSoft = rgbaColor(180, 83, 9, 24);
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = rgbaColor(220, 38, 38, 24);
        }
        return t;

    case PaletteId::Ink:
        if (darkMode) {
            t.bgWindow = QColor(QStringLiteral("#161616"));
            t.bgRail = QColor(QStringLiteral("#101010"));
            t.bgSurface = QColor(QStringLiteral("#1d1d1d"));
            t.bgSurface2 = QColor(QStringLiteral("#222222"));
            t.bgElevated = QColor(QStringLiteral("#2b2b2b"));
            t.bgInput = QColor(QStringLiteral("#131313"));
            t.bgHover = QColor(QStringLiteral("#2d2d2d"));
            t.bgStripe = QColor(QStringLiteral("#1a1a1a"));
            t.bgSelected = QColor(QStringLiteral("#2d3138"));
            t.border = QColor(QStringLiteral("#6e6e6e"));
            t.borderSubtle = QColor(QStringLiteral("#333333"));
            t.scrollHandle = QColor(QStringLiteral("#757575"));
            t.text = QColor(QStringLiteral("#f2f2f2"));
            t.textSecondary = QColor(QStringLiteral("#b8b8b8"));
            t.textMuted = QColor(QStringLiteral("#999999"));
            t.accent = QColor(QStringLiteral("#e5e7eb"));
            t.accentHover = QColor(QStringLiteral("#ffffff"));
            t.accentText = QColor(QStringLiteral("#111111"));
            t.accentFg = QColor(QStringLiteral("#e5e7eb"));
            t.accentSoft = rgbaColor(255, 255, 255, 28);
            t.ok = QColor(QStringLiteral("#4ade80"));
            t.okSoft = rgbaColor(74, 222, 128, 36);
            t.warn = QColor(QStringLiteral("#fbbf24"));
            t.warnSoft = rgbaColor(245, 158, 11, 40);
            t.err = QColor(QStringLiteral("#f87171"));
            t.errSoft = rgbaColor(248, 113, 113, 40);
        } else {
            t.bgWindow = QColor(QStringLiteral("#f4f4f5"));
            t.bgRail = QColor(QStringLiteral("#e8e8ea"));
            t.bgSurface = QColor(QStringLiteral("#ffffff"));
            t.bgSurface2 = QColor(QStringLiteral("#f6f6f8"));
            t.bgElevated = QColor(QStringLiteral("#e8e8ec"));
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#ededef"));
            t.bgStripe = QColor(QStringLiteral("#fafafa"));
            t.bgSelected = QColor(QStringLiteral("#e4e4e7"));
            t.border = QColor(QStringLiteral("#7d7d87"));
            t.borderSubtle = QColor(QStringLiteral("#d8d8de"));
            t.scrollHandle = QColor(QStringLiteral("#71717b"));
            t.text = QColor(QStringLiteral("#111113"));
            t.textSecondary = QColor(QStringLiteral("#44444c"));
            t.textMuted = QColor(QStringLiteral("#595962"));
            t.accent = QColor(QStringLiteral("#18181b"));
            t.accentHover = QColor(QStringLiteral("#27272a"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#18181b"));
            t.accentSoft = rgbaColor(24, 24, 27, 20);
            t.ok = QColor(QStringLiteral("#116b33"));
            t.okSoft = rgbaColor(17, 107, 51, 22);
            t.warn = QColor(QStringLiteral("#9a3412"));
            t.warnSoft = rgbaColor(180, 83, 9, 24);
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = rgbaColor(220, 38, 38, 24);
        }
        return t;

    case PaletteId::Nord:
        if (darkMode) {
            t.bgWindow = QColor(QStringLiteral("#1e232c"));
            t.bgRail = QColor(QStringLiteral("#171b23"));
            t.bgSurface = QColor(QStringLiteral("#242a35"));
            t.bgSurface2 = QColor(QStringLiteral("#2a313e"));
            t.bgElevated = QColor(QStringLiteral("#333c4b"));
            t.bgInput = QColor(QStringLiteral("#1a1f28"));
            t.bgHover = QColor(QStringLiteral("#353f4f"));
            t.bgStripe = QColor(QStringLiteral("#212731"));
            t.bgSelected = QColor(QStringLiteral("#233c49"));
            t.border = QColor(QStringLiteral("#6e7c94"));
            t.borderSubtle = QColor(QStringLiteral("#384254"));
            t.scrollHandle = QColor(QStringLiteral("#76859e"));
            t.text = QColor(QStringLiteral("#e9eff7"));
            t.textSecondary = QColor(QStringLiteral("#b5c1d3"));
            t.textMuted = QColor(QStringLiteral("#9aa8bd"));
            t.accent = QColor(QStringLiteral("#4cb6c7"));
            t.accentHover = QColor(QStringLiteral("#61c4d4"));
            t.accentText = QColor(QStringLiteral("#0e1518"));
            t.accentFg = QColor(QStringLiteral("#67d1e0"));
            t.accentSoft = rgbaColor(76, 182, 199, 42);
            t.ok = QColor(QStringLiteral("#6ee7b7"));
            t.okSoft = rgbaColor(110, 231, 183, 36);
            t.warn = QColor(QStringLiteral("#fbbf24"));
            t.warnSoft = rgbaColor(251, 191, 36, 40);
            t.err = QColor(QStringLiteral("#fb7185"));
            t.errSoft = rgbaColor(251, 113, 133, 40);
        } else {
            t.bgWindow = QColor(QStringLiteral("#eef2f6"));
            t.bgRail = QColor(QStringLiteral("#e2e8f0"));
            t.bgSurface = QColor(QStringLiteral("#ffffff"));
            t.bgSurface2 = QColor(QStringLiteral("#f3f7fb"));
            t.bgElevated = QColor(QStringLiteral("#e4ecf4"));
            t.bgInput = QColor(QStringLiteral("#ffffff"));
            t.bgHover = QColor(QStringLiteral("#e7eef6"));
            t.bgStripe = QColor(QStringLiteral("#f8fafd"));
            t.bgSelected = QColor(QStringLiteral("#d6eef3"));
            t.border = QColor(QStringLiteral("#738297"));
            t.borderSubtle = QColor(QStringLiteral("#d0dbe7"));
            t.scrollHandle = QColor(QStringLiteral("#68778c"));
            t.text = QColor(QStringLiteral("#16202e"));
            t.textSecondary = QColor(QStringLiteral("#3d4b5e"));
            t.textMuted = QColor(QStringLiteral("#526175"));
            t.accent = QColor(QStringLiteral("#0b7282"));
            t.accentHover = QColor(QStringLiteral("#085d6b"));
            t.accentText = QColor(QStringLiteral("#ffffff"));
            t.accentFg = QColor(QStringLiteral("#075f6d"));
            t.accentSoft = rgbaColor(11, 114, 130, 22);
            t.ok = QColor(QStringLiteral("#116b33"));
            t.okSoft = rgbaColor(17, 107, 51, 22);
            t.warn = QColor(QStringLiteral("#9a3412"));
            t.warnSoft = rgbaColor(180, 83, 9, 24);
            t.err = QColor(QStringLiteral("#b91c1c"));
            t.errSoft = rgbaColor(220, 38, 38, 24);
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
