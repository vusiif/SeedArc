// SPDX-License-Identifier: GPL-3.0-or-later
#include "theme.hpp"

#include "pack_queue_model.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFontDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPointF>
#include <QRectF>
#include <QScrollArea>
#include <QScrollBar>
#include <QStringList>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace seedarc::gui {

namespace {

[[nodiscard]] QString resolvedMonoFamily() {
    static const QString kFamily = []() {
        const QStringList installed = QFontDatabase::families();
        for (const QString &candidate :
             {QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
              QStringLiteral("DejaVu Sans Mono")}) {
            if (installed.contains(candidate, Qt::CaseInsensitive)) {
                return candidate;
            }
        }
        return QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    }();
    return kFamily;
}

[[nodiscard]] QString resolvedUiFamily() {
    static const QString kFamily = []() {
        const QStringList installed = QFontDatabase::families();
        for (const QString &candidate :
             {QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Segoe UI"),
              QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC")}) {
            if (installed.contains(candidate, Qt::CaseInsensitive)) {
                return candidate;
            }
        }
        return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    }();
    return kFamily;
}

class FullRowHoverDelegate final : public QStyledItemDelegate {
  public:
    explicit FullRowHoverDelegate(QTableView *view) : QStyledItemDelegate(view), view_(view) {}

    void setHoveredRow(int row) {
        if (hoveredRow_ == row) {
            return;
        }
        const int prev = hoveredRow_;
        hoveredRow_ = row;
        repaintRow(prev);
        repaintRow(hoveredRow_);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override {
        QStyleOptionViewItem opt(option);
        opt.state &= ~QStyle::State_MouseOver;
        const ThemeTokens &t = activeThemeTokens();
        if (hoveredRow_ >= 0 && index.row() == hoveredRow_ &&
            !(opt.state & QStyle::State_Selected)) {
            painter->fillRect(opt.rect, t.bgHover);
        }
        // Highlight PackQueueModel collision rows visually in addition to the inline "[冲突]" tag.
        if (qobject_cast<const PackQueueModel *>(index.model()) != nullptr &&
            index.data(PackQueueModel::RoleHasCollision).toBool()) {
            opt.palette.setColor(QPalette::Text, t.err);
            opt.palette.setColor(QPalette::HighlightedText, t.err);
        }
        QStyledItemDelegate::paint(painter, opt, index);
    }

  private:
    void repaintRow(int row) {
        if (view_ == nullptr || view_->model() == nullptr || row < 0 ||
            row >= view_->model()->rowCount()) {
            return;
        }
        const QModelIndex first = view_->model()->index(row, 0);
        const QRect r = view_->visualRect(first);
        if (r.isValid()) {
            view_->viewport()->update(QRect(0, r.top(), view_->viewport()->width(), r.height()));
        }
    }

    QTableView *view_ = nullptr;
    int hoveredRow_ = -1;
};

class FullRowHoverFilter final : public QObject {
  public:
    FullRowHoverFilter(QTableView *view, FullRowHoverDelegate *delegate)
        : QObject(view), view_(view), delegate_(delegate) {}

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == view_->viewport() && event != nullptr) {
            if (event->type() == QEvent::MouseMove) {
                const auto *me = static_cast<QMouseEvent *>(event);
                const QModelIndex idx = view_->indexAt(me->pos());
                delegate_->setHoveredRow(idx.isValid() ? idx.row() : -1);
            } else if (event->type() == QEvent::Leave || event->type() == QEvent::HoverLeave) {
                delegate_->setHoveredRow(-1);
            }
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    QTableView *view_ = nullptr;
    FullRowHoverDelegate *delegate_ = nullptr;
};

class StyledComboBox final : public QComboBox {
  public:
    explicit StyledComboBox(QWidget *parent = nullptr) : QComboBox(parent) {
        // Prevent long combo items from pushing narrow scroll-area cards past viewport width.
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        setMinimumContentsLength(4);
    }

  protected:
    void wheelEvent(QWheelEvent *event) override {
        // Never switch items on wheel hover; let parent scroll areas handle scrolling cleanly.
        event->ignore();
    }

    void paintEvent(QPaintEvent *event) override {
        QComboBox::paintEvent(event);

        QStyleOptionComboBox opt;
        initStyleOption(&opt);
        const QRect dropRect =
            style()->subControlRect(QStyle::CC_ComboBox, &opt, QStyle::SC_ComboBoxArrow, this);
        if (!dropRect.isValid()) {
            return;
        }

        const ThemeTokens &t = activeThemeTokens();
        const QColor color = isEnabled() ? t.textSecondary : t.textMuted;

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);

        const qreal cx = dropRect.center().x() + 0.5;
        const qreal cy = dropRect.center().y() + 0.5;
        QPainterPath chevron;
        chevron.moveTo(cx - 3.6, cy - 1.7);
        chevron.lineTo(cx, cy + 2.0);
        chevron.lineTo(cx + 3.6, cy - 1.7);
        p.drawPath(chevron);
    }
};

class StyledCheckBox final : public QCheckBox {
  public:
    explicit StyledCheckBox(const QString &text, QWidget *parent = nullptr)
        : QCheckBox(text, parent) {}

  protected:
    void paintEvent(QPaintEvent *event) override {
        QCheckBox::paintEvent(event);
        if (!isChecked()) {
            return;
        }

        QStyleOptionButton opt;
        initStyleOption(&opt);
        const QRect box = style()->subElementRect(QStyle::SE_CheckBoxIndicator, &opt, this);
        if (!box.isValid()) {
            return;
        }

        const ThemeTokens &t = activeThemeTokens();
        const QColor color = isEnabled() ? t.accentText : t.textMuted;

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(color, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);

        const QRectF r(box);
        QPainterPath check;
        check.moveTo(r.left() + r.width() * 0.24, r.top() + r.height() * 0.53);
        check.lineTo(r.left() + r.width() * 0.44, r.top() + r.height() * 0.73);
        check.lineTo(r.left() + r.width() * 0.78, r.top() + r.height() * 0.30);
        p.drawPath(check);
    }
};

[[nodiscard]] QPixmap renderIconPixmap(IconKind kind, const QColor &color, int sizePx) {
    constexpr qreal kDpr = 2.0;
    const int clampedSize = std::max(8, sizePx);
    const int pixelSize =
        static_cast<int>(std::lround(static_cast<double>(clampedSize) * static_cast<double>(kDpr)));

    QPixmap pixmap(pixelSize, pixelSize);
    pixmap.setDevicePixelRatio(kDpr);
    pixmap.fill(Qt::transparent);

    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal scale = static_cast<qreal>(clampedSize) / 16.0;
    p.scale(scale, scale);

    const qreal strokeWidth = (kind == IconKind::File || kind == IconKind::Folder) ? 1.35 : 1.4;
    QPen pen(color, strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (kind) {
    case IconKind::Browse: {
        p.drawRoundedRect(QRectF(2.2, 2.5, 11.6, 11.0), 2.0, 2.0);
        p.drawLine(QPointF(8.0, 2.5), QPointF(8.0, 13.5));
        p.drawLine(QPointF(6.3, 5.0), QPointF(9.7, 5.0));
        p.drawLine(QPointF(6.3, 8.0), QPointF(9.7, 8.0));
        p.drawLine(QPointF(6.3, 11.0), QPointF(9.7, 11.0));
        break;
    }
    case IconKind::Pack: {
        p.drawLine(QPointF(8.0, 2.5), QPointF(8.0, 10.0));
        QPainterPath arrowHead;
        arrowHead.moveTo(5.2, 7.2);
        arrowHead.lineTo(8.0, 10.0);
        arrowHead.lineTo(10.8, 7.2);
        p.drawPath(arrowHead);

        QPainterPath tray;
        tray.moveTo(2.5, 10.5);
        tray.lineTo(2.5, 12.3);
        tray.quadTo(2.5, 13.8, 4.0, 13.8);
        tray.lineTo(12.0, 13.8);
        tray.quadTo(13.5, 13.8, 13.5, 12.3);
        tray.lineTo(13.5, 10.5);
        p.drawPath(tray);
        break;
    }
    case IconKind::Settings: {
        p.drawLine(QPointF(2.5, 4.5), QPointF(13.5, 4.5));
        p.drawLine(QPointF(2.5, 8.0), QPointF(13.5, 8.0));
        p.drawLine(QPointF(2.5, 11.5), QPointF(13.5, 11.5));
        p.setBrush(color);
        p.drawEllipse(QPointF(5.5, 4.5), 1.4, 1.4);
        p.drawEllipse(QPointF(10.5, 8.0), 1.4, 1.4);
        p.drawEllipse(QPointF(7.0, 11.5), 1.4, 1.4);
        break;
    }
    case IconKind::Sun: {
        p.drawEllipse(QPointF(8.0, 8.0), 3.0, 3.0);
        p.drawLine(QPointF(8.0, 1.8), QPointF(8.0, 3.3));
        p.drawLine(QPointF(8.0, 12.7), QPointF(8.0, 14.2));
        p.drawLine(QPointF(1.8, 8.0), QPointF(3.3, 8.0));
        p.drawLine(QPointF(12.7, 8.0), QPointF(14.2, 8.0));
        p.drawLine(QPointF(3.6, 3.6), QPointF(4.7, 4.7));
        p.drawLine(QPointF(11.3, 11.3), QPointF(12.4, 12.4));
        p.drawLine(QPointF(12.4, 3.6), QPointF(11.3, 4.7));
        p.drawLine(QPointF(4.7, 11.3), QPointF(3.6, 12.4));
        break;
    }
    case IconKind::Moon: {
        QPainterPath moon;
        const QRectF outerRect(2.8, 2.8, 10.4, 10.4);
        moon.arcMoveTo(outerRect, 108.0);
        moon.arcTo(outerRect, 108.0, 234.0);
        moon.cubicTo(QPointF(9.0, 11.1), QPointF(6.1, 8.2), QPointF(6.4, 3.05));
        p.drawPath(moon);
        break;
    }
    case IconKind::File: {
        QPainterPath doc;
        doc.moveTo(4.0, 2.0);
        doc.lineTo(9.5, 2.0);
        doc.lineTo(13.0, 5.5);
        doc.lineTo(13.0, 14.0);
        doc.lineTo(4.0, 14.0);
        doc.closeSubpath();
        p.drawPath(doc);

        QPainterPath fold;
        fold.moveTo(9.5, 2.0);
        fold.lineTo(9.5, 5.5);
        fold.lineTo(13.0, 5.5);
        p.drawPath(fold);
        break;
    }
    case IconKind::Folder: {
        QPainterPath folder;
        folder.moveTo(2.0, 4.5);
        folder.quadTo(2.0, 3.0, 3.5, 3.0);
        folder.lineTo(6.0, 3.0);
        folder.lineTo(7.4, 4.5);
        folder.lineTo(12.5, 4.5);
        folder.quadTo(14.0, 4.5, 14.0, 6.0);
        folder.lineTo(14.0, 12.0);
        folder.quadTo(14.0, 13.5, 12.5, 13.5);
        folder.lineTo(3.5, 13.5);
        folder.quadTo(2.0, 13.5, 2.0, 12.0);
        folder.closeSubpath();
        p.drawPath(folder);
        break;
    }
    case IconKind::Copy: {
        p.drawRoundedRect(QRectF(5.5, 5.5, 8.0, 8.5), 1.4, 1.4);
        QPainterPath backDoc;
        backDoc.moveTo(3.8, 10.5);
        backDoc.lineTo(3.5, 10.5);
        backDoc.quadTo(2.5, 10.5, 2.5, 9.5);
        backDoc.lineTo(2.5, 3.5);
        backDoc.quadTo(2.5, 2.5, 3.5, 2.5);
        backDoc.lineTo(9.5, 2.5);
        backDoc.quadTo(10.5, 2.5, 10.5, 3.5);
        backDoc.lineTo(10.5, 3.8);
        p.drawPath(backDoc);
        break;
    }
    case IconKind::ChevronDown: {
        QPainterPath chevron;
        chevron.moveTo(4.0, 6.0);
        chevron.lineTo(8.0, 10.2);
        chevron.lineTo(12.0, 6.0);
        p.drawPath(chevron);
        break;
    }
    case IconKind::ChevronRight: {
        QPainterPath chevron;
        chevron.moveTo(6.0, 4.0);
        chevron.lineTo(10.2, 8.0);
        chevron.lineTo(6.0, 12.0);
        p.drawPath(chevron);
        break;
    }
    }

    p.end();
    return pixmap;
}

} // namespace

QFont uiFont(qreal pointSize) {
    QFont font;
    font.setFamilies(QStringList{resolvedUiFamily(), QStringLiteral("Microsoft YaHei UI"),
                                 QStringLiteral("Segoe UI")});
    font.setPointSizeF(pointSize);
    font.setStyleStrategy(QFont::PreferAntialias);
    return font;
}

QFont monoFont(qreal pointSize) {
    QFont font;
    font.setFamilies(QStringList{resolvedMonoFamily(), QStringLiteral("Consolas"),
                                 resolvedUiFamily(), QStringLiteral("Microsoft YaHei UI")});
    font.setPointSizeF(pointSize);
    font.setStyleStrategy(QFont::PreferAntialias);
    return font;
}

void configureStableVerticalScrollBar(QScrollArea *area) {
    if (area == nullptr) {
        return;
    }
    area->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    auto *vbar = area->verticalScrollBar();
    if (vbar == nullptr) {
        return;
    }
    auto syncEnabled = [vbar](int minVal, int maxVal) { vbar->setEnabled(maxVal > minVal); };
    syncEnabled(vbar->minimum(), vbar->maximum());
    QObject::connect(vbar, &QScrollBar::rangeChanged, vbar, syncEnabled);
}

void installFullRowHover(QTableView *view) {
    if (view == nullptr) {
        return;
    }
    view->setMouseTracking(true);
    if (view->viewport() != nullptr) {
        view->viewport()->setMouseTracking(true);
    }
    auto *delegate = new FullRowHoverDelegate(view);
    view->setItemDelegate(delegate);
    if (view->viewport() != nullptr) {
        auto *filter = new FullRowHoverFilter(view, delegate);
        view->viewport()->installEventFilter(filter);
    }
}

QComboBox *makeComboBox(QWidget *parent) { return new StyledComboBox(parent); }

QCheckBox *makeCheckBox(const QString &text, QWidget *parent) {
    return new StyledCheckBox(text, parent);
}

QIcon makeIcon(IconKind kind, const QColor &color, int sizePx) {
    QIcon icon;
    const QPixmap normalPixmap = renderIconPixmap(kind, color, sizePx);
    icon.addPixmap(normalPixmap, QIcon::Normal, QIcon::Off);
    icon.addPixmap(normalPixmap, QIcon::Normal, QIcon::On);
    icon.addPixmap(normalPixmap, QIcon::Active, QIcon::Off);
    icon.addPixmap(normalPixmap, QIcon::Active, QIcon::On);
    icon.addPixmap(normalPixmap, QIcon::Selected, QIcon::Off);
    icon.addPixmap(normalPixmap, QIcon::Selected, QIcon::On);

    QColor disabledColor = color;
    disabledColor.setAlpha(std::max(1, (color.alpha() * 45) / 100));
    const QPixmap disabledPixmap = renderIconPixmap(kind, disabledColor, sizePx);
    icon.addPixmap(disabledPixmap, QIcon::Disabled, QIcon::Off);
    icon.addPixmap(disabledPixmap, QIcon::Disabled, QIcon::On);

    return icon;
}

} // namespace seedarc::gui
