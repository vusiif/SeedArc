// SPDX-License-Identifier: GPL-3.0-or-later
#include "theme.hpp"

#include <QApplication>
#include <QGuiApplication>
#include <QStyleHints>

namespace seedarc::gui {

QPalette buildApplicationPalette(const ThemeTokens &t) {
    QPalette pal;
    pal.setColor(QPalette::Window, t.bgWindow);
    pal.setColor(QPalette::WindowText, t.text);
    pal.setColor(QPalette::Base, t.bgInput);
    pal.setColor(QPalette::AlternateBase, t.bgStripe);
    pal.setColor(QPalette::ToolTipBase, t.bgOverlay);
    pal.setColor(QPalette::ToolTipText, t.text);
    pal.setColor(QPalette::Text, t.text);
    pal.setColor(QPalette::PlaceholderText, t.textMuted);
    pal.setColor(QPalette::Button, t.bgRaised);
    pal.setColor(QPalette::ButtonText, t.text);
    pal.setColor(QPalette::BrightText, t.accentText);
    pal.setColor(QPalette::Light, t.bgOverlay);
    pal.setColor(QPalette::Midlight, t.bgSurface);
    pal.setColor(QPalette::Mid, t.border);
    pal.setColor(QPalette::Dark, t.bgRail);
    pal.setColor(QPalette::Shadow, t.bgRail);
    pal.setColor(QPalette::Highlight, t.accent);
    pal.setColor(QPalette::HighlightedText, t.accentText);
    pal.setColor(QPalette::Link, t.accentFg);
    pal.setColor(QPalette::LinkVisited, t.accentFg);

    pal.setColor(QPalette::Disabled, QPalette::WindowText, t.textMuted);
    pal.setColor(QPalette::Disabled, QPalette::Text, t.textMuted);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, t.textMuted);
    pal.setColor(QPalette::Disabled, QPalette::Highlight, t.bgSunken);
    pal.setColor(QPalette::Disabled, QPalette::HighlightedText, t.textMuted);
    return pal;
}

namespace {

QString withTokens(QString qss, const ThemeTokens &t);

} // namespace

QString buildApplicationStyleSheet(const ThemeTokens &t) {
    return withTokens(QStringLiteral(R"QSS(
QMainWindow {
    background-color: @BG_WINDOW@;
    color: @TEXT@;
}

QDialog, QMessageBox {
    background-color: @BG_OVERLAY@;
    color: @TEXT@;
}

QWidget {
    color: @TEXT@;
}

QToolTip {
    background-color: @BG_OVERLAY@;
    color: @TEXT@;
    border: 1px solid @BORDER@;
    border-bottom: 2px solid @BORDER@;
    border-radius: 4px;
    padding: 4px 8px;
    font-size: @FS_BODY@;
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
    color: @TEXT_MUTED@;
    font-size: @FS_BODY@;
    padding: 3px 2px;
}

QToolButton[railButton="true"]:hover {
    background-color: @BG_HOVER@;
    color: @TEXT@;
}

QToolButton[railButton="true"]:pressed {
    background-color: @BG_PRESSED@;
    color: @TEXT@;
}

QToolButton[railButton="true"]:focus {
    border: 1px solid @ACCENT_FG@;
    border-left: 3px solid transparent;
}

QToolButton[railButton="true"]:checked {
    background-color: @ACCENT_SOFT@;
    color: @TEXT@;
    font-weight: 600;
    border-left: 3px solid transparent;
}

QToolButton[railButton="true"]:checked:focus {
    border: 1px solid @ACCENT_FG@;
    border-left: 3px solid transparent;
}

#CtrlPane {
    background-color: @BG_SURFACE@;
    border-right: 1px solid @BORDER_SUBTLE@;
}

#CtrlTop {
    background-color: @BG_SURFACE@;
    border-bottom: 1px solid @BORDER_SUBTLE@;
}

#CtrlBottom {
    background-color: @BG_SURFACE@;
    border-top: 1px solid @BORDER_SUBTLE@;
}

#CtrlScroll {
    background-color: @BG_SURFACE@;
    border: none;
}

#CtrlScroll > QWidget > QWidget {
    background-color: @BG_SURFACE@;
}

#CanvasPane {
    background-color: @BG_WINDOW@;
}

#CanvasScroll {
    background-color: @BG_WINDOW@;
    border: none;
}

#CanvasScroll > QWidget > QWidget {
    background-color: @BG_WINDOW@;
}

#CanvasBar {
    background-color: @BG_SURFACE@;
    border-bottom: 1px solid @BORDER_SUBTLE@;
}

#NavBar {
    background-color: @BG_SURFACE@;
    border-bottom: 1px solid @BORDER_SUBTLE@;
}

#QueueSummaryBar {
    background-color: @BG_SURFACE@;
    border-top: 1px solid @BORDER_SUBTLE@;
}

#FooterBar {
    background-color: @BG_SURFACE@;
    border-top: 1px solid @BORDER_SUBTLE@;
}

#FooterDrawer {
    background-color: @BG_SUNKEN@;
    border-top: 1px solid @BORDER_SUBTLE@;
}

#FooterDrawer[severity="error"] {
    border-left: 3px solid @ERR@;
}

#FooterDrawer[severity="warn"] {
    border-left: 3px solid @WARN@;
}

/* Cards & Containers */
QFrame[card="true"] {
    background-color: @BG_RAISED@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 6px;
}

QFrame[card="true"][subtle="true"] {
    background-color: @BG_SURFACE@;
    border: 1px solid @BORDER_SUBTLE@;
}

/* A card that is momentarily just a container (e.g. around an empty state): no fill, no edge. */
QFrame[card="true"][bare="true"] {
    background-color: transparent;
    border: none;
}

QFrame[card="true"][overridden="true"] {
    border-left: 3px solid @WARN@;
}

QFrame[settingCard="true"] {
    background-color: @BG_RAISED@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 6px;
}

QFrame[dropWell="true"] {
    background-color: @BG_SUNKEN@;
    border: 1px dashed @BORDER@;
    border-radius: 6px;
}

QFrame[dropWell="true"][dragActive="true"] {
    background-color: @ACCENT_SOFT@;
    border: 2px dashed @ACCENT_FG@;
}

QFrame[noticeBanner="warn"] {
    background-color: @WARN_SOFT@;
    border: 1px solid @BORDER_SUBTLE@;
    border-left: 3px solid @WARN@;
    border-radius: 6px;
}

QFrame[segContainer="true"] {
    background-color: @BG_SUNKEN@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 6px;
}

/* Buttons */
QPushButton {
    background-color: @BG_RAISED@;
    color: @TEXT@;
    border: 1px solid @BORDER@;
    border-radius: 4px;
    padding: 4px 12px;
    min-height: 22px;
    font-size: @FS_BODY@;
}

QPushButton:hover {
    background-color: @BG_HOVER@;
}

QPushButton:pressed {
    background-color: @BG_PRESSED@;
}

QPushButton:focus {
    border: 2px solid @ACCENT_FG@;
    padding: 3px 11px;
}

/* Disabled: no fill and faded text, so it never reads as a darker live button. */
QPushButton:disabled {
    background-color: transparent;
    color: @TEXT_DISABLED@;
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
    background-color: @ACCENT_PRESSED@;
    border-color: @ACCENT_PRESSED@;
}

QPushButton[variant="primary"]:focus {
    border: 2px solid @PRIMARY_FOCUS@;
    padding: 3px 11px;
}

QPushButton[variant="primary"]:disabled {
    background-color: transparent;
    border-color: @BORDER_SUBTLE@;
    color: @TEXT_DISABLED@;
}

/* Danger: an ordinary button whose text says "this removes something"; red fill on hover. */
QPushButton[variant="danger"] {
    color: @ERR@;
}

QPushButton[variant="danger"]:hover {
    background-color: @ERR_SOFT@;
    border-color: @ERR@;
}

QPushButton[variant="danger"]:disabled {
    background-color: transparent;
    border-color: @BORDER_SUBTLE@;
    color: @TEXT_DISABLED@;
}

QPushButton[variant="destructive"] {
    background-color: @ERR_SOFT@;
    border: 1px solid @ERR@;
    color: @ERR@;
    font-weight: 600;
}

QPushButton[variant="destructive"]:hover {
    background-color: @BG_HOVER@;
    border-color: @ERR@;
}

QPushButton[variant="destructive"]:pressed {
    background-color: @BG_PRESSED@;
}

QPushButton[variant="destructive"]:focus {
    border: 2px solid @ERR@;
    padding: 3px 11px;
}

QPushButton[variant="destructive"]:disabled {
    background-color: @BG_SUNKEN@;
    border-color: @BORDER_SUBTLE@;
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
    background-color: @BG_PRESSED@;
    color: @TEXT@;
}

QPushButton[variant="ghost"]:focus {
    border: 1px solid @ACCENT_FG@;
    padding: 4px 12px;
}

QPushButton[variant="ghost"]:disabled {
    background-color: transparent;
    border-color: transparent;
    color: @TEXT_MUTED@;
}

QPushButton[copyFeedback="true"] {
    background-color: @OK_SOFT@;
    border-color: transparent;
    color: @OK@;
    font-weight: 600;
}

QPushButton[captionButton="true"] {
    background-color: transparent;
    border: none;
    border-radius: 0px;
    padding: 0px;
    min-width: 46px;
    max-width: 46px;
    min-height: 39px;
    max-height: 39px;
}

QPushButton[captionButton="true"]:hover {
    background-color: @BG_HOVER@;
}

QPushButton[captionButton="true"]:pressed {
    background-color: @BG_PRESSED@;
}

QPushButton[captionButton="true"]:focus {
    border: 1px solid @ACCENT_FG@;
    padding: 0px;
}

QPushButton[captionClose="true"]:hover {
    background-color: #c42b1c;
}

QPushButton[captionClose="true"]:pressed {
    background-color: #a62216;
}

QPushButton[size="sm"] {
    padding: 3px 8px;
    min-height: 18px;
    font-size: @FS_BODY@;
}

QPushButton[size="sm"]:focus {
    padding: 2px 7px;
}

QPushButton[variant="ghost"][size="sm"]:focus {
    padding: 3px 8px;
}

QPushButton[recentItem="true"] {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 4px;
    color: @TEXT@;
    text-align: left;
    padding: 5px 8px;
    min-height: 22px;
    font-size: @FS_BODY@;
}

QPushButton[recentItem="true"]:hover {
    background-color: @BG_HOVER@;
    border-color: @BORDER_SUBTLE@;
}

QPushButton[recentItem="true"]:pressed {
    background-color: @BG_PRESSED@;
}

QPushButton[recentItem="true"]:focus {
    border: 1px solid @ACCENT_FG@;
    padding: 5px 8px;
}

QPushButton[recentItem="true"]:disabled {
    color: @TEXT_MUTED@;
}

QPushButton[segButton="true"] {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 4px;
    color: @TEXT_SECONDARY@;
    padding: 4px 10px;
    min-height: 20px;
    font-size: @FS_BODY@;
}

QPushButton[segButton="true"]:hover {
    background-color: @BG_HOVER@;
    color: @TEXT@;
}

QPushButton[segButton="true"]:pressed {
    background-color: @BG_PRESSED@;
    color: @TEXT@;
}

QPushButton[segButton="true"]:checked {
    background-color: @BG_RAISED@;
    border: 1px solid @BORDER_SUBTLE@;
    color: @TEXT@;
    font-weight: 600;
}

QPushButton[segButton="true"]:focus {
    border: 1px solid @ACCENT_FG@;
    padding: 4px 10px;
}

QPushButton[segButton="true"]:checked:focus {
    border: 2px solid @ACCENT_FG@;
    padding: 3px 9px;
}

QPushButton[segButton="true"]:disabled {
    color: @TEXT_MUTED@;
    background-color: transparent;
    border-color: transparent;
}

QPushButton[paletteCard="true"] {
    background-color: @BG_SURFACE@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 6px;
    color: @TEXT@;
    text-align: left;
    padding: 8px 10px;
    min-height: 36px;
    font-size: @FS_BODY@;
}

QPushButton[paletteCard="true"]:hover {
    background-color: @BG_HOVER@;
    border-color: @BORDER@;
}

QPushButton[paletteCard="true"]:pressed {
    background-color: @BG_PRESSED@;
}

QPushButton[paletteCard="true"]:focus {
    border: 2px solid @ACCENT_FG@;
    padding: 7px 9px;
}

QPushButton[paletteCard="true"]:checked {
    background-color: @BG_RAISED@;
    border: 2px solid @ACCENT_FG@;
    padding: 7px 9px;
    font-weight: 600;
}

QPushButton[paletteCard="true"]:checked:focus {
    background-color: @ACCENT_SOFT@;
    border: 2px solid @TEXT@;
    padding: 7px 9px;
    font-weight: 600;
}

QPushButton[paletteCard="true"]:disabled {
    background-color: @BG_SUNKEN@;
    border: 1px solid @BORDER_SUBTLE@;
    padding: 8px 10px;
    color: @TEXT_MUTED@;
}

QPushButton[paletteCard="true"]:checked:disabled {
    background-color: @BG_SUNKEN@;
    border: 2px solid @BORDER@;
    padding: 7px 9px;
    color: @TEXT_MUTED@;
}

/* Inputs & Combos */
QLineEdit, QComboBox {
    background-color: @BG_INPUT@;
    color: @TEXT@;
    border: 1px solid @BORDER@;
    border-radius: 4px;
    padding: 4px 8px;
    min-height: 20px;
    font-size: @FS_BODY@;
    selection-background-color: @BG_SELECTED@;
    selection-color: @TEXT@;
}

QComboBox:hover {
    background-color: @BG_HOVER@;
}

QLineEdit:focus, QComboBox:focus, QComboBox:on {
    border: 2px solid @ACCENT_FG@;
    padding: 3px 7px;
}

QLineEdit:disabled, QComboBox:disabled {
    background-color: @BG_SUNKEN@;
    color: @TEXT_MUTED@;
    border-color: @BORDER_SUBTLE@;
}

QLineEdit:read-only {
    background-color: @BG_SUNKEN@;
    color: @TEXT_SECONDARY@;
    border: 1px solid @BORDER_SUBTLE@;
}

QLineEdit:read-only:focus {
    border: 1px solid @BORDER@;
    padding: 4px 8px;
}

QLineEdit[invalid="true"], QComboBox[invalid="true"] {
    border: 2px solid @ERR@;
    padding: 3px 7px;
}

QLineEdit[dragActive="true"] {
    border: 2px dashed @ACCENT_FG@;
    padding: 3px 7px;
}

QComboBox {
    combobox-popup: 0;
    padding-right: 26px;
}

QComboBox:focus, QComboBox:on {
    padding-right: 25px;
}

QComboBox::drop-down {
    subcontrol-origin: border;
    subcontrol-position: top right;
    width: 26px;
    border: none;
    border-top-right-radius: 4px;
    border-bottom-right-radius: 4px;
    background-color: transparent;
}

QComboBox::drop-down:hover {
    background-color: transparent;
}

QComboBox::down-arrow {
    image: none;
    border: none;
    width: 0px;
    height: 0px;
}

QComboBox QAbstractItemView {
    background-color: @BG_OVERLAY@;
    color: @TEXT@;
    border: 1px solid @BORDER@;
    outline: 0px;
    selection-background-color: @BG_SELECTED@;
    selection-color: @TEXT@;
    padding: 4px;
}

QComboBox QAbstractItemView::item {
    min-height: 28px;
    padding: 4px 10px;
    border-radius: 4px;
}

QComboBox QAbstractItemView::item:hover {
    background-color: @BG_HOVER@;
}

QComboBox QAbstractItemView::item:selected {
    background-color: @BG_SELECTED@;
    color: @TEXT@;
}

/* Labels & Semantic Badges */
QLabel {
    background-color: transparent;
}

QLabel[badge="neutral"] {
    background-color: @BG_SUNKEN@;
    color: @TEXT_SECONDARY@;
    border: 1px solid transparent;
    border-radius: 4px;
    padding: 1px 6px;
    font-size: @FS_BODY@;
    font-weight: 600;
}

QLabel[badge="accent"] {
    background-color: @ACCENT_SOFT@;
    color: @ACCENT_FG@;
    border: 1px solid transparent;
    border-radius: 4px;
    padding: 1px 6px;
    font-size: @FS_BODY@;
    font-weight: 600;
}

QLabel[badge="ok"] {
    background-color: @OK_SOFT@;
    color: @OK@;
    border: 1px solid transparent;
    border-radius: 4px;
    padding: 1px 6px;
    font-size: @FS_BODY@;
    font-weight: 600;
}

QLabel[badge="warn"] {
    background-color: @WARN_SOFT@;
    color: @WARN@;
    border: 1px solid transparent;
    border-radius: 4px;
    padding: 1px 6px;
    font-size: @FS_BODY@;
    font-weight: 600;
}

QFrame[noticeBanner="warn"] QLabel[badge="warn"] {
    background-color: @BG_RAISED@;
    color: @WARN@;
    border: 1px solid @WARN@;
}

QLabel[badge="err"] {
    background-color: @ERR_SOFT@;
    color: @ERR@;
    border: 1px solid transparent;
    border-radius: 4px;
    padding: 1px 6px;
    font-size: @FS_BODY@;
    font-weight: 600;
}

QLabel[role="pageTitle"] {
    font-size: @FS_PAGE@;
    font-weight: 600;
    color: @TEXT@;
}

QLabel[role="title"] {
    font-size: @FS_GROUP@;
    font-weight: 600;
    color: @TEXT@;
}

QLabel[role="cardTitle"] {
    font-size: @FS_GROUP@;
    font-weight: 600;
    color: @TEXT@;
}

QLabel[role="sectionTitle"] {
    font-size: @FS_BODY@;
    font-weight: 600;
    color: @TEXT_SECONDARY@;
}

QLabel[role="metric"] {
    font-size: @FS_GROUP@;
    font-weight: 600;
    color: @ACCENT_FG@;
}

QLabel[role="muted"] {
    font-size: @FS_BODY@;
    color: @TEXT_MUTED@;
}

QLabel[role="secondary"] {
    color: @TEXT_SECONDARY@;
}

QLabel[role="recipeLine"] {
    font-size: @FS_DATA@;
    color: @TEXT_SECONDARY@;
    background-color: @BG_SUNKEN@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 4px;
    padding: 6px 8px;
}

QLabel[role="errorHint"] {
    color: @ERR@;
    font-size: @FS_BODY@;
}

QLabel[role="warnHint"] {
    color: @WARN@;
    font-size: @FS_BODY@;
}

/* Tables */
QTableView {
    background-color: @BG_RAISED@;
    alternate-background-color: @BG_STRIPE@;
    color: @TEXT@;
    gridline-color: @BORDER_SUBTLE@;
    border: 1px solid transparent;
    selection-background-color: @BG_SELECTED@;
    selection-color: @TEXT@;
    font-size: @FS_BODY@;
}

QTableView:focus {
    border: 1px solid @ACCENT_FG@;
}

QTableView[dragActive="true"] {
    border: 2px solid @ACCENT_FG@;
}

QTableView::item {
    padding: 4px 8px;
}

QTableView::item:selected {
    background-color: @BG_SELECTED@;
    color: @TEXT@;
}

QTableView::indicator {
    width: 16px;
    height: 16px;
    border-radius: 4px;
    border: 1px solid @BORDER@;
    background-color: @BG_INPUT@;
}

QTableView::indicator:hover {
    border-color: @ACCENT_FG@;
}

QTableView::indicator:checked {
    background-color: @ACCENT@;
    border: 1px solid @ACCENT@;
}

QTableView::indicator:disabled {
    background-color: @BG_SUNKEN@;
    border-color: @BORDER_SUBTLE@;
}

QHeaderView::section {
    background-color: @BG_SURFACE@;
    color: @TEXT_SECONDARY@;
    border: none;
    border-bottom: 1px solid @BORDER_SUBTLE@;
    padding: 6px 8px;
    font-weight: 600;
    font-size: @FS_BODY@;
}

QTableCornerButton::section {
    background-color: @BG_SURFACE@;
    border: none;
    border-bottom: 1px solid @BORDER_SUBTLE@;
}

/* Progress Bar */
QProgressBar {
    background-color: @BG_SUNKEN@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 4px;
    text-align: center;
    color: @TEXT@;
    min-height: 8px;
}

QProgressBar::chunk {
    background-color: @PROGRESS_FILL@;
    border-radius: 3px;
}

/* CheckBox (WCAG 2.2 AA >= 24px target height) */
QCheckBox {
    spacing: 8px;
    min-height: 24px;
    color: @TEXT@;
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 4px;
    outline: none;
    padding: 2px 4px;
    font-size: @FS_BODY@;
}

QCheckBox:focus {
    border: 1px solid @ACCENT_FG@;
    outline: none;
}

QCheckBox::indicator {
    width: 16px;
    height: 16px;
    border-radius: 4px;
    border: 1px solid @BORDER@;
    background-color: @BG_INPUT@;
}

QCheckBox::indicator:hover {
    border-color: @ACCENT_FG@;
}

QCheckBox::indicator:checked {
    background-color: @ACCENT@;
    border: 1px solid @ACCENT@;
}

QCheckBox::indicator:disabled {
    background-color: @BG_SUNKEN@;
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
    width: 8px;
    margin: 2px 2px 2px 0px;
}

QScrollBar::handle:vertical {
    background-color: @SCROLL_HANDLE_SOFT@;
    border-radius: 3px;
    min-height: 28px;
}

QScrollBar::handle:vertical:hover {
    background-color: @SCROLL_HANDLE@;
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
    height: 8px;
    margin: 2px;
}

QScrollBar::handle:horizontal {
    background-color: @SCROLL_HANDLE_SOFT@;
    border-radius: 3px;
    min-width: 28px;
}

QScrollBar::handle:horizontal:hover {
    background-color: @SCROLL_HANDLE@;
}

QScrollBar::handle:horizontal:disabled {
    background-color: transparent;
    min-width: 0px;
}

QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal,
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
    background: none;
    border: none;
    width: 0px;
}

/* Text Edit */
QPlainTextEdit {
    font-size: @FS_DATA@;
    background-color: @BG_INPUT@;
    color: @TEXT_SECONDARY@;
    border: 1px solid @BORDER@;
    border-radius: 4px;
    padding: 4px 8px;
    selection-background-color: @BG_SELECTED@;
    selection-color: @TEXT@;
}

QPlainTextEdit:focus {
    border: 2px solid @ACCENT_FG@;
    padding: 3px 7px;
}

QPlainTextEdit:read-only {
    background-color: @BG_SUNKEN@;
    color: @TEXT_SECONDARY@;
    border: 1px solid @BORDER_SUBTLE@;
}

QPlainTextEdit:read-only:focus {
    border: 1px solid @BORDER@;
    padding: 4px 8px;
}

/* Context Menus */
QMenu {
    background-color: @BG_OVERLAY@;
    color: @TEXT@;
    border: 1px solid @BORDER@;
    border-radius: 6px;
    padding: 4px;
}

QMenu::item {
    padding: 6px 24px 6px 10px;
    border-radius: 4px;
    font-size: @FS_BODY@;
}

QMenu::item:selected {
    background-color: @BG_HOVER@;
    color: @TEXT@;
}

QMenu::item:disabled {
    color: @TEXT_MUTED@;
    background-color: transparent;
}

QMenu::separator {
    height: 1px;
    background-color: @BORDER_SUBTLE@;
    margin: 4px 6px;
}
)QSS"),
                      t);
}

// Rules of the new window (GUI-006): softer edges, larger targets, no boxes around everything.
static QString buildAppStyleSheet(const ThemeTokens &t) {
    return withTokens(QStringLiteral(R"QSS(
#AppWindow, #HomeView, #ArchiveView, #HomeScroll, #HomeBody {
    background-color: @BG_WINDOW@;
    border: none;
}

QPushButton {
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 8px;
    padding: 5px 14px;
    min-height: 24px;
}

QPushButton:focus {
    padding: 4px 13px;
}

QPushButton[variant="primary"]:focus {
    padding: 4px 13px;
}

QPushButton[iconOnly="true"] {
    background-color: transparent;
    border-color: transparent;
    padding: 0px;
    min-width: 34px;
    max-width: 34px;
    min-height: 34px;
    max-height: 34px;
}

QPushButton[iconOnly="true"]:checked {
    background-color: @ACCENT_SOFT@;
}

QPushButton[iconOnly="true"]:hover {
    background-color: @BG_HOVER@;
}

QPushButton[iconOnly="true"]:pressed {
    background-color: @BG_PRESSED@;
}

QPushButton[iconOnly="true"]:focus {
    border: 2px solid @ACCENT_FG@;
    padding: 0px;
    min-width: 32px;
    max-width: 32px;
    min-height: 32px;
    max-height: 32px;
}

QPushButton[iconOnly="true"]::menu-indicator, QPushButton[noArrow="true"]::menu-indicator {
    image: none;
    width: 0px;
}

QPushButton[crumb="true"] {
    background-color: transparent;
    border: 1px solid transparent;
    color: @TEXT_MUTED@;
    padding: 3px 7px;
    min-height: 20px;
}

QPushButton[crumb="true"]:hover {
    background-color: @BG_HOVER@;
    color: @TEXT@;
}

QPushButton[crumb="true"]:focus {
    border: 1px solid @ACCENT_FG@;
    padding: 3px 7px;
}

QPushButton[crumb="true"][current="true"] {
    color: @TEXT@;
    font-weight: 600;
}

QPushButton[recentItem="true"] {
    background-color: transparent;
    border: 1px solid transparent;
    text-align: left;
    padding: 0px;
    min-height: 38px;
}

QPushButton[recentItem="true"]:hover {
    background-color: @BG_HOVER@;
}

QPushButton[recentItem="true"]:focus {
    border: 1px solid @ACCENT_FG@;
    padding: 0px;
}

#AppCaption QPushButton[captionButton="true"] {
    border: none;
    border-radius: 0px;
    padding: 0px;
    min-height: 45px;
    max-height: 45px;
}

#DropZone {
    background-color: @BG_RAIL@;
    border: 2px dashed @BORDER_SUBTLE@;
    border-radius: 16px;
}

#DropZone[over="true"] {
    background-color: @ACCENT_SOFT@;
    border: 2px dashed @ACCENT_FG@;
}

QLabel[role="hero"] {
    font-size: 17pt;
    font-weight: 600;
}

QLabel[role="archiveName"] {
    font-size: @FS_GROUP@;
    font-weight: 600;
}

#SearchEdit {
    background-color: @BG_INPUT@;
    border: 1px solid @BORDER_SUBTLE@;
    border-radius: 8px;
    padding: 5px 8px;
}

#SearchEdit:focus {
    border: 1px solid @ACCENT_FG@;
}

#FileList, #FileTiles {
    background-color: @BG_WINDOW@;
    selection-background-color: transparent; /* the row delegate paints it, rounded */
    border: none;
    outline: none;
}

#FileList::item, #FileTiles::item {
    border: none;
    padding: 0px;
}

#FileList::item:selected, #FileTiles::item:selected {
    background-color: transparent;
}

#FileList QHeaderView, #FileList QHeaderView::section {
    background-color: @BG_WINDOW@;
    color: @TEXT_MUTED@;
    border: none;
    font-weight: 400;
}

#FileList QHeaderView::section {
    padding: 6px 12px;
}

#FileList QHeaderView::up-arrow, #FileList QHeaderView::down-arrow {
    image: none; /* EntryHeader paints one in the colours of the theme */
    width: 0px;
}

#FileList QHeaderView::section:hover {
    color: @TEXT@;
}

#MergeList {
    background-color: @BG_INPUT@;
    border: 1px solid @BORDER@;
    border-radius: 6px;
    padding: 4px;
    outline: none;
}

#MergeList::item {
    padding: 6px 8px;
    border-radius: 4px;
    color: @TEXT@;
}

#MergeList::item:hover {
    background-color: @BG_HOVER@;
}

#MergeList::item:selected {
    background-color: @BG_SELECTED@;
}

#HistoryCells {
    background-color: @BG_WINDOW@;
    selection-background-color: transparent; /* its delegate paints the cells */
    border: none;
    outline: none;
}

#PreviewPane {
    background-color: @BG_WINDOW@;
    border: none;
    border-left: 1px solid @BORDER_SUBTLE@;
}

#StatusLine {
    border-top: 1px solid @BORDER_SUBTLE@;
}

#TaskBanner {
    background-color: @TEXT@;
    border-radius: 12px;
}

#TaskBanner QLabel {
    color: @BG_WINDOW@;
}

#SettingsDialog QScrollArea, #SettingsDialog QScrollArea > QWidget > QWidget,
#CompressDialog QScrollArea, #CompressDialog QScrollArea > QWidget > QWidget,
#RecompressDialog QScrollArea, #RecompressDialog QScrollArea > QWidget > QWidget {
    background-color: transparent;
}

#LevelName {
    font-weight: 600;
}

QSlider {
    min-height: 24px;
}

QSlider::groove:horizontal {
    height: 4px;
    border-radius: 2px;
    background-color: @BORDER@;
}

QSlider::sub-page:horizontal {
    border-radius: 2px;
    background-color: @ACCENT@;
}

QSlider::handle:horizontal {
    width: 14px;
    height: 14px;
    margin: -6px 0;
    border: 1px solid @BG_OVERLAY@;
    border-radius: 8px;
    background-color: @ACCENT@;
}

QSlider::handle:horizontal:hover {
    background-color: @ACCENT_HOVER@;
}

QSlider::handle:horizontal:focus {
    border: 1px solid @TEXT@;
}

QSlider::sub-page:horizontal:disabled, QSlider::handle:horizontal:disabled {
    background-color: @TEXT_DISABLED@;
}

#DropHint {
    background-color: @BG_SELECTED@;
    border: 2px dashed @ACCENT_FG@;
    border-radius: 16px;
    color: @TEXT@;
    font-weight: 600;
    padding: 16px;
}

#TaskBanner QPushButton {
    background-color: transparent;
    border: 1px solid transparent;
    color: @BG_WINDOW@;
    font-weight: 600;
    text-decoration: underline;
    padding: 3px 8px;
    min-height: 20px;
}

#TaskBanner QPushButton:hover, #TaskBanner QPushButton:focus {
    border: 1px solid @BG_WINDOW@;
    padding: 3px 8px;
}

#ToolWindow {
    background-color: @BG_WINDOW@;
}

#QuickWindow {
    background-color: @BG_OVERLAY@;
}

#QuickWindow QProgressBar {
    border: none;
    border-radius: 2px;
    min-height: 4px;
    max-height: 4px;
}

#QuickWindow QProgressBar::chunk {
    background-color: @ACCENT@;
    border-radius: 2px;
}

#TaskBanner QProgressBar {
    background-color: @TEXT_MUTED@;
    border: none;
    border-radius: 2px;
    min-height: 4px;
    max-height: 4px;
}

#TaskBanner QProgressBar::chunk {
    background-color: @BG_WINDOW@;
    border-radius: 2px;
}
)QSS"),
                      t);
}

namespace {

QString withTokens(QString qss, const ThemeTokens &t) {
    const QColor progressFill = t.darkMode ? t.accentFg : t.accent;
    // Mixes a toward b by "weight" (0..1), keeping a's alpha.
    const auto mix = [](const QColor &a, const QColor &b, double weight) {
        return QColor::fromRgbF(static_cast<float>(a.redF() + (b.redF() - a.redF()) * weight),
                                static_cast<float>(a.greenF() + (b.greenF() - a.greenF()) * weight),
                                static_cast<float>(a.blueF() + (b.blueF() - a.blueF()) * weight),
                                a.alphaF());
    };
    // Disabled text sits between muted text and the pane, clearly fainter than any live label.
    const QColor textDisabled = mix(t.textMuted, t.bgSurface, 0.45);
    // At rest the scroll handle is half-way into the pane; on hover it takes its full colour.
    const QColor scrollSoft = mix(t.scrollHandle, t.bgSurface, 0.5);

    qss.replace(QStringLiteral("@FS_PAGE@"), QStringLiteral("%1pt").arg(typescale::kPageTitle));
    qss.replace(QStringLiteral("@FS_GROUP@"), QStringLiteral("%1pt").arg(typescale::kGroupTitle));
    qss.replace(QStringLiteral("@FS_BODY@"), QStringLiteral("%1pt").arg(typescale::kBody));
    qss.replace(QStringLiteral("@FS_DATA@"), QStringLiteral("%1pt").arg(typescale::kData));
    qss.replace(QStringLiteral("@TEXT_DISABLED@"), toCssRgba(textDisabled));
    qss.replace(QStringLiteral("@SCROLL_HANDLE_SOFT@"), toCssRgba(scrollSoft));

    qss.replace(QStringLiteral("@BG_WINDOW@"), toCssRgba(t.bgWindow));
    qss.replace(QStringLiteral("@BG_RAIL@"), toCssRgba(t.bgRail));
    qss.replace(QStringLiteral("@BG_SUNKEN@"), toCssRgba(t.bgSunken));
    qss.replace(QStringLiteral("@BG_SURFACE@"), toCssRgba(t.bgSurface));
    qss.replace(QStringLiteral("@BG_RAISED@"), toCssRgba(t.bgRaised));
    qss.replace(QStringLiteral("@BG_OVERLAY@"), toCssRgba(t.bgOverlay));
    qss.replace(QStringLiteral("@BG_INPUT@"), toCssRgba(t.bgInput));
    qss.replace(QStringLiteral("@BG_HOVER@"), toCssRgba(t.bgHover));
    qss.replace(QStringLiteral("@BG_PRESSED@"), toCssRgba(t.bgPressed));
    qss.replace(QStringLiteral("@BG_STRIPE@"), toCssRgba(t.bgStripe));
    qss.replace(QStringLiteral("@BG_SELECTED@"), toCssRgba(t.bgSelected));
    qss.replace(QStringLiteral("@BORDER_SUBTLE@"), toCssRgba(t.borderSubtle));
    qss.replace(QStringLiteral("@BORDER@"), toCssRgba(t.border));
    qss.replace(QStringLiteral("@SCROLL_HANDLE@"), toCssRgba(t.scrollHandle));
    qss.replace(QStringLiteral("@TEXT_SECONDARY@"), toCssRgba(t.textSecondary));
    qss.replace(QStringLiteral("@TEXT_MUTED@"), toCssRgba(t.textMuted));
    qss.replace(QStringLiteral("@TEXT@"), toCssRgba(t.text));
    qss.replace(QStringLiteral("@ACCENT_PRESSED@"), toCssRgba(t.accentPressed));
    qss.replace(QStringLiteral("@ACCENT_HOVER@"), toCssRgba(t.accentHover));
    qss.replace(QStringLiteral("@ACCENT_TEXT@"), toCssRgba(t.accentText));
    qss.replace(QStringLiteral("@ACCENT_FG@"), toCssRgba(t.accentFg));
    qss.replace(QStringLiteral("@ACCENT_SOFT@"), toCssRgba(t.accentSoft));
    qss.replace(QStringLiteral("@PRIMARY_FOCUS@"), toCssRgba(t.primaryFocus));
    qss.replace(QStringLiteral("@PROGRESS_FILL@"), toCssRgba(progressFill));
    qss.replace(QStringLiteral("@ACCENT@"), toCssRgba(t.accent));
    qss.replace(QStringLiteral("@OK_SOFT@"), toCssRgba(t.okSoft));
    qss.replace(QStringLiteral("@OK@"), toCssRgba(t.ok));
    qss.replace(QStringLiteral("@WARN_SOFT@"), toCssRgba(t.warnSoft));
    qss.replace(QStringLiteral("@WARN@"), toCssRgba(t.warn));
    qss.replace(QStringLiteral("@ERR_SOFT@"), toCssRgba(t.errSoft));
    qss.replace(QStringLiteral("@ERR@"), toCssRgba(t.err));

    return qss;
}

} // namespace

void applyTheme(QApplication &app, PaletteId id, bool darkMode) {
    app.setFont(uiFont());
    const ThemeTokens tokens = themeTokens(id, darkMode);
    setActiveThemeTokens(tokens);
    app.setPalette(buildApplicationPalette(tokens));
    app.setStyleSheet(buildApplicationStyleSheet(tokens));
}

bool systemIsDark() {
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

void applyAppTheme(QApplication &app, bool darkMode) {
    app.setFont(uiFont());
    const ThemeTokens tokens = themeTokens(PaletteId::Plain, darkMode);
    setActiveThemeTokens(tokens);
    app.setPalette(buildApplicationPalette(tokens));
    app.setStyleSheet(buildApplicationStyleSheet(tokens) + buildAppStyleSheet(tokens));
}

} // namespace seedarc::gui
