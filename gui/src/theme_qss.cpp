// SPDX-License-Identifier: GPL-3.0-or-later
#include "theme.hpp"

#include <QApplication>

namespace seedarc::gui {

QPalette buildApplicationPalette(const ThemeTokens &t) {
    QPalette pal;
    pal.setColor(QPalette::Window, t.bgWindow);
    pal.setColor(QPalette::WindowText, t.text);
    pal.setColor(QPalette::Base, t.bgInput);
    pal.setColor(QPalette::AlternateBase, t.bgStripe);
    pal.setColor(QPalette::ToolTipBase, t.bgElevated);
    pal.setColor(QPalette::ToolTipText, t.text);
    pal.setColor(QPalette::Text, t.text);
    pal.setColor(QPalette::PlaceholderText, t.textMuted);
    pal.setColor(QPalette::Button, t.bgSurface);
    pal.setColor(QPalette::ButtonText, t.text);
    pal.setColor(QPalette::BrightText, t.accentText);
    pal.setColor(QPalette::Light, t.bgElevated);
    pal.setColor(QPalette::Midlight, t.bgSurface2);
    pal.setColor(QPalette::Mid, t.border);
    pal.setColor(QPalette::Dark, t.bgRail);
    pal.setColor(QPalette::Shadow, t.bgRail);
    pal.setColor(QPalette::Highlight, t.accent);
    pal.setColor(QPalette::HighlightedText, t.accentText);
    pal.setColor(QPalette::Link, t.accentFg);
    pal.setColor(QPalette::LinkVisited, t.accentHover);

    pal.setColor(QPalette::Disabled, QPalette::WindowText, t.textMuted);
    pal.setColor(QPalette::Disabled, QPalette::Text, t.textMuted);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, t.textMuted);
    pal.setColor(QPalette::Disabled, QPalette::Highlight, t.bgElevated);
    pal.setColor(QPalette::Disabled, QPalette::HighlightedText, t.textMuted);
    return pal;
}

QString buildApplicationStyleSheet(const ThemeTokens &t) {
    QString qss = QStringLiteral(R"QSS(
QMainWindow, QDialog {
    background-color: @BG_WINDOW@;
    color: @TEXT@;
}

QWidget {
    color: @TEXT@;
}

QToolTip {
    background-color: @BG_ELEVATED@;
    color: @TEXT@;
    border: 1px solid @BORDER@;
    border-radius: 4px;
    padding: 4px 8px;
    font-size: 8.5pt;
}

/* 3-Zone Shell */
#ModRail {
    background-color: @BG_RAIL@;
    border-right: 1px solid @BORDER_SUBTLE@;
}

#RailSeparator {
    background-color: @BORDER_SUBTLE@;
    border: none;
    min-height: 1px;
    max-height: 1px;
}

#NavSeparator {
    background-color: @BORDER_SUBTLE@;
    border: none;
    min-width: 1px;
    max-width: 1px;
}

QToolButton[railButton="true"] {
    min-width: 48px;
    max-width: 48px;
    min-height: 46px;
    border: 1px solid transparent;
    border-left: 3px solid transparent;
    border-radius: 6px;
    background-color: transparent;
    color: @TEXT_SECONDARY@;
    font-size: 8.5pt;
    padding: 3px 2px;
}

QToolButton[railButton="true"]:hover {
    background-color: @BG_HOVER@;
    color: @TEXT@;
}

QToolButton[railButton="true"]:focus {
    border: 1px solid @ACCENT_FG@;
    border-left: 3px solid @ACCENT_FG@;
}

QToolButton[railButton="true"]:checked {
    background-color: @ACCENT_SOFT@;
    color: @ACCENT_FG@;
    font-weight: 600;
    border-left: 3px solid @ACCENT_FG@;
}

#CtrlPane {
    background-color: @BG_SURFACE2@;
    border-right: 1px solid @BORDER_SUBTLE@;
}

#CtrlTop {
    background-color: @BG_SURFACE2@;
    border-bottom: 1px solid @BORDER_SUBTLE@;
}

#CtrlScroll {
    background-color: @BG_SURFACE2@;
    border: none;
}

#CtrlScroll > QWidget > QWidget {
    background-color: @BG_SURFACE2@;
}

#CanvasPane {
    background-color: @BG_SURFACE@;
}

#CanvasBar {
    background-color: @BG_SURFACE@;
    border-bottom: 1px solid @BORDER_SUBTLE@;
}

#NavBar {
    background-color: @BG_SURFACE2@;
    border-bottom: 1px solid @BORDER_SUBTLE@;
}

#QueueSummaryBar {
    background-color: @BG_SURFACE2@;
    border-top: 1px solid @BORDER_SUBTLE@;
}

#FooterBar {
    background-color: @BG_SURFACE2@;
    border-top: 1px solid @BORDER_SUBTLE@;
}

#FooterDrawer {
    background-color: @BG_INPUT@;
    border-top: 1px solid @BORDER_SUBTLE@;
}

/* Cards & Containers */
QFrame[card="true"] {
    background-color: @BG_SURFACE@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 6px;
}

QFrame[card="true"][overridden="true"] {
    border: 1px solid @WARN@;
}

QFrame[settingCard="true"] {
    background-color: @BG_SURFACE2@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 7px;
}

QFrame[segContainer="true"] {
    background-color: @BG_INPUT@;
    border: 1px solid @BORDER@;
    border-radius: 5px;
}

/* Buttons */
QPushButton {
    background-color: @BG_SURFACE@;
    color: @TEXT@;
    border: 1px solid @BORDER@;
    border-radius: 5px;
    padding: 4px 10px;
    min-height: 20px;
    font-size: 9pt;
}

QPushButton:hover {
    background-color: @BG_HOVER@;
}

QPushButton:pressed {
    background-color: @BG_ELEVATED@;
}

QPushButton:focus {
    border: 1.5px solid @ACCENT_FG@;
}

QPushButton:disabled {
    background-color: @BG_SURFACE2@;
    color: @TEXT_MUTED@;
    border-color: @BORDER_SUBTLE@;
}

QPushButton[variant="primary"] {
    background-color: @ACCENT@;
    border-color: @ACCENT@;
    color: @ACCENT_TEXT@;
    font-weight: 600;
}

QPushButton[variant="primary"]:hover {
    background-color: @ACCENT_HOVER@;
    border-color: @ACCENT_HOVER@;
}

QPushButton[variant="primary"]:pressed {
    background-color: @ACCENT_HOVER@;
    border-color: @ACCENT_HOVER@;
}

QPushButton[variant="primary"]:focus {
    border: 2px solid @TEXT@;
}

QPushButton[variant="primary"]:disabled {
    background-color: @BG_ELEVATED@;
    border-color: @BORDER@;
    color: @TEXT_MUTED@;
}

QPushButton[variant="ghost"] {
    background-color: transparent;
    border-color: transparent;
    color: @TEXT_SECONDARY@;
}

QPushButton[variant="ghost"]:hover {
    background-color: @BG_HOVER@;
    color: @TEXT@;
}

QPushButton[variant="ghost"]:pressed {
    background-color: @BG_ELEVATED@;
    color: @TEXT@;
}

QPushButton[variant="ghost"]:focus {
    border: 1px solid @ACCENT_FG@;
}

QPushButton[variant="ghost"]:disabled {
    background-color: transparent;
    border-color: transparent;
    color: @TEXT_MUTED@;
}

QPushButton[size="sm"] {
    padding: 2px 8px;
    min-height: 18px;
    font-size: 8.5pt;
}

QPushButton[segButton="true"] {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 3px;
    color: @TEXT_SECONDARY@;
    padding: 2px 8px;
    min-height: 18px;
    font-size: 9pt;
}

QPushButton[segButton="true"]:hover {
    background-color: @BG_HOVER@;
    color: @TEXT@;
}

QPushButton[segButton="true"]:focus {
    border: 1px solid @ACCENT_FG@;
}

QPushButton[segButton="true"]:checked {
    background-color: @BG_ELEVATED@;
    border: 1px solid @BORDER@;
    color: @TEXT@;
    font-weight: 600;
}

QPushButton[segButton="true"]:disabled {
    color: @TEXT_MUTED@;
    background-color: transparent;
    border-color: transparent;
}

/* Inputs & Combos */
QLineEdit, QComboBox {
    background-color: @BG_INPUT@;
    color: @TEXT@;
    border: 1px solid @BORDER@;
    border-radius: 5px;
    padding: 3px 8px;
    min-height: 20px;
    font-size: 9pt;
    selection-background-color: @BG_SELECTED@;
    selection-color: @TEXT@;
}

QLineEdit:focus, QComboBox:focus {
    border: 1.5px solid @ACCENT_FG@;
}

QLineEdit:disabled, QComboBox:disabled {
    background-color: @BG_SURFACE2@;
    color: @TEXT_MUTED@;
    border-color: @BORDER_SUBTLE@;
}

QLineEdit[invalid="true"], QComboBox[invalid="true"] {
    border: 1.5px solid @ERR@;
}

QComboBox {
    padding-right: 24px;
}

QComboBox::drop-down {
    subcontrol-origin: padding;
    subcontrol-position: top right;
    width: 22px;
    border-left: 1px solid @BORDER_SUBTLE@;
    border-top-right-radius: 4px;
    border-bottom-right-radius: 4px;
    background-color: transparent;
}

QComboBox::drop-down:hover {
    background-color: @BG_HOVER@;
}

QComboBox::down-arrow {
    image: none;
    border: none;
    width: 0px;
    height: 0px;
}

QComboBox QAbstractItemView {
    background-color: @BG_SURFACE@;
    color: @TEXT@;
    border: 1px solid @BORDER@;
    selection-background-color: @BG_SELECTED@;
    selection-color: @TEXT@;
}

/* Labels & Semantic Badges */
QLabel {
    background-color: transparent;
}

QLabel[badge="neutral"] {
    background-color: @BG_ELEVATED@;
    color: @TEXT_SECONDARY@;
    border: 1px solid @BORDER@;
    border-radius: 4px;
    padding: 1px 6px;
    font-size: 8.5pt;
    font-weight: 600;
}

QLabel[badge="accent"] {
    background-color: @ACCENT_SOFT@;
    color: @ACCENT_FG@;
    border: 1px solid transparent;
    border-radius: 4px;
    padding: 1px 6px;
    font-size: 8.5pt;
    font-weight: 600;
}

QLabel[badge="ok"] {
    background-color: @OK_SOFT@;
    color: @OK@;
    border: 1px solid transparent;
    border-radius: 4px;
    padding: 1px 6px;
    font-size: 8.5pt;
    font-weight: 600;
}

QLabel[badge="warn"] {
    background-color: @WARN_SOFT@;
    color: @WARN@;
    border: 1px solid transparent;
    border-radius: 4px;
    padding: 1px 6px;
    font-size: 8.5pt;
    font-weight: 600;
}

QLabel[role="title"] {
    font-size: 10.5pt;
    font-weight: 600;
    color: @TEXT@;
}

QLabel[role="cardTitle"] {
    font-size: 8.5pt;
    font-weight: 600;
    color: @TEXT_MUTED@;
}

QLabel[role="muted"] {
    font-size: 8.5pt;
    color: @TEXT_MUTED@;
}

QLabel[role="secondary"] {
    color: @TEXT_SECONDARY@;
}

QLabel[role="recipeLine"] {
    font-size: 8.5pt;
    color: @TEXT_SECONDARY@;
    background-color: @BG_INPUT@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 4px;
    padding: 5px 8px;
}

QLabel[role="errorHint"] {
    color: @ERR@;
    font-size: 8.5pt;
}

QLabel[role="warnHint"] {
    color: @WARN@;
    font-size: 8.5pt;
}

/* Tables */
QTableView {
    background-color: @BG_SURFACE@;
    alternate-background-color: @BG_STRIPE@;
    color: @TEXT@;
    gridline-color: @BORDER_SUBTLE@;
    border: 1px solid transparent;
    selection-background-color: @BG_SELECTED@;
    selection-color: @TEXT@;
    font-size: 9pt;
}

QTableView:focus {
    border: 1px solid @ACCENT_FG@;
}

QTableView::item {
    padding: 4px 8px;
}

QTableView::item:selected {
    background-color: @BG_SELECTED@;
    color: @TEXT@;
}

QHeaderView::section {
    background-color: @BG_SURFACE2@;
    color: @TEXT_SECONDARY@;
    border: none;
    border-bottom: 1px solid @BORDER@;
    border-right: 1px solid @BORDER_SUBTLE@;
    padding: 6px 8px;
    font-weight: 600;
    font-size: 9pt;
}

QHeaderView::section:last {
    border-right: none;
}

QTableCornerButton::section {
    background-color: @BG_SURFACE2@;
    border: none;
    border-bottom: 1px solid @BORDER@;
    border-right: 1px solid @BORDER_SUBTLE@;
}

/* Progress Bar */
QProgressBar {
    background-color: @BG_ELEVATED@;
    border: 1px solid @BORDER@;
    border-radius: 4px;
    text-align: center;
    color: @TEXT@;
    min-height: 8px;
}

QProgressBar::chunk {
    background-color: @ACCENT@;
    border-radius: 3px;
}

/* CheckBox */
QCheckBox {
    spacing: 6px;
    color: @TEXT@;
    background-color: transparent;
    font-size: 9pt;
}

QCheckBox::indicator {
    width: 14px;
    height: 14px;
    border-radius: 3px;
    border: 1px solid @BORDER@;
    background-color: @BG_INPUT@;
}

QCheckBox::indicator:hover {
    border-color: @ACCENT_FG@;
}

QCheckBox::indicator:focus {
    border: 2px solid @ACCENT_FG@;
}

QCheckBox::indicator:checked {
    background-color: @ACCENT@;
    border: 1px solid @ACCENT@;
}

QCheckBox::indicator:disabled {
    background-color: @BG_SURFACE2@;
    border-color: @BORDER_SUBTLE@;
}

QCheckBox:disabled {
    color: @TEXT_MUTED@;
}

/* Scroll Areas & Scroll Bars */
QScrollArea {
    border: none;
    background-color: transparent;
}

QScrollBar:vertical {
    background-color: transparent;
    width: 10px;
    margin: 2px 2px 2px 0px;
}

QScrollBar::handle:vertical {
    background-color: @SCROLL_HANDLE@;
    border-radius: 4px;
    min-height: 28px;
}

QScrollBar::handle:vertical:hover {
    background-color: @TEXT_MUTED@;
}

QScrollBar::handle:vertical:disabled {
    background-color: transparent;
    min-height: 0px;
}

QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
    background: none;
    border: none;
    height: 0px;
}

QScrollBar:horizontal {
    background-color: transparent;
    height: 10px;
    margin: 2px;
}

QScrollBar::handle:horizontal {
    background-color: @SCROLL_HANDLE@;
    border-radius: 4px;
    min-width: 28px;
}

QScrollBar::handle:horizontal:hover {
    background-color: @TEXT_MUTED@;
}

QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal,
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
    background: none;
    border: none;
    width: 0px;
}

/* Text Edit & Dialogs */
QPlainTextEdit {
    background-color: @BG_INPUT@;
    color: @TEXT_SECONDARY@;
    border: 1px solid @BORDER@;
    border-radius: 4px;
    padding: 4px 6px;
    font-size: 8.5pt;
    selection-background-color: @BG_SELECTED@;
    selection-color: @TEXT@;
}

QPlainTextEdit:focus {
    border: 1.5px solid @ACCENT_FG@;
}

QMessageBox {
    background-color: @BG_SURFACE@;
    color: @TEXT@;
}
)QSS");

    qss.replace(QStringLiteral("@BG_WINDOW@"), toCssRgba(t.bgWindow));
    qss.replace(QStringLiteral("@BG_RAIL@"), toCssRgba(t.bgRail));
    qss.replace(QStringLiteral("@BG_SURFACE2@"), toCssRgba(t.bgSurface2));
    qss.replace(QStringLiteral("@BG_SURFACE@"), toCssRgba(t.bgSurface));
    qss.replace(QStringLiteral("@BG_ELEVATED@"), toCssRgba(t.bgElevated));
    qss.replace(QStringLiteral("@BG_INPUT@"), toCssRgba(t.bgInput));
    qss.replace(QStringLiteral("@BG_HOVER@"), toCssRgba(t.bgHover));
    qss.replace(QStringLiteral("@BG_STRIPE@"), toCssRgba(t.bgStripe));
    qss.replace(QStringLiteral("@BG_SELECTED@"), toCssRgba(t.bgSelected));
    qss.replace(QStringLiteral("@BORDER_SUBTLE@"), toCssRgba(t.borderSubtle));
    qss.replace(QStringLiteral("@BORDER@"), toCssRgba(t.border));
    qss.replace(QStringLiteral("@SCROLL_HANDLE@"), toCssRgba(t.scrollHandle));
    qss.replace(QStringLiteral("@TEXT_SECONDARY@"), toCssRgba(t.textSecondary));
    qss.replace(QStringLiteral("@TEXT_MUTED@"), toCssRgba(t.textMuted));
    qss.replace(QStringLiteral("@TEXT@"), toCssRgba(t.text));
    qss.replace(QStringLiteral("@ACCENT_HOVER@"), toCssRgba(t.accentHover));
    qss.replace(QStringLiteral("@ACCENT_TEXT@"), toCssRgba(t.accentText));
    qss.replace(QStringLiteral("@ACCENT_FG@"), toCssRgba(t.accentFg));
    qss.replace(QStringLiteral("@ACCENT_SOFT@"), toCssRgba(t.accentSoft));
    qss.replace(QStringLiteral("@ACCENT@"), toCssRgba(t.accent));
    qss.replace(QStringLiteral("@OK_SOFT@"), toCssRgba(t.okSoft));
    qss.replace(QStringLiteral("@OK@"), toCssRgba(t.ok));
    qss.replace(QStringLiteral("@WARN_SOFT@"), toCssRgba(t.warnSoft));
    qss.replace(QStringLiteral("@WARN@"), toCssRgba(t.warn));
    qss.replace(QStringLiteral("@ERR_SOFT@"), toCssRgba(t.errSoft));
    qss.replace(QStringLiteral("@ERR@"), toCssRgba(t.err));

    return qss;
}

void applyTheme(QApplication &app, PaletteId id, bool darkMode) {
    app.setFont(uiFont());
    const ThemeTokens tokens = themeTokens(id, darkMode);
    setActiveThemeTokens(tokens);
    app.setPalette(buildApplicationPalette(tokens));
    app.setStyleSheet(buildApplicationStyleSheet(tokens));
}

} // namespace seedarc::gui
