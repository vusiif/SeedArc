// SPDX-License-Identifier: GPL-3.0-or-later
#include "theme.hpp"

#include "motion.hpp"
#include "pack_queue_model.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QEasingCurve>
#include <QFontDatabase>
#include <QIconEngine>
#include <QLinearGradient>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QScrollArea>
#include <QScrollBar>
#include <QStringList>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace seedarc::gui {

namespace {

[[nodiscard]] const QStringList &resolvedUiFamilies() {
    static const QStringList kFamilies = []() {
        const QStringList installed = QFontDatabase::families();
        QStringList result;
        auto appendIfInstalled = [&](const QString &name) {
            if (installed.contains(name, Qt::CaseInsensitive) &&
                !result.contains(name, Qt::CaseInsensitive)) {
                result.append(name);
            }
        };
        // On Windows, prefer native TrueType-hinted Microsoft YaHei so small CJK text stays crisp
        // and QSS font-weight: 600/700 resolves reliably to Bold (msyhbd.ttc) instead of hitting
        // Qt 6's Windows Variable Font weight-axis bug (e.g. NotoSansSC-VF.ttf rendering thinner
        // at weight 600).
        appendIfInstalled(QStringLiteral("Microsoft YaHei"));
        appendIfInstalled(QStringLiteral("Microsoft YaHei UI"));
        appendIfInstalled(QStringLiteral("Segoe UI"));
        appendIfInstalled(QStringLiteral("PingFang SC"));
        appendIfInstalled(QStringLiteral("Noto Sans CJK SC"));
        if (result.isEmpty()) {
            result.append(QFontDatabase::systemFont(QFontDatabase::GeneralFont).family());
        }
        return result;
    }();
    return kFamilies;
}

[[nodiscard]] const QStringList &resolvedMonoFamilies() {
    static const QStringList kFamilies = []() {
        const QStringList installed = QFontDatabase::families();
        QStringList result;
        // Prefer Consolas first for balanced x-height and width alongside CJK UI fonts.
        for (const QString &candidate :
             {QStringLiteral("Consolas"), QStringLiteral("Cascadia Mono"),
              QStringLiteral("DejaVu Sans Mono")}) {
            if (installed.contains(candidate, Qt::CaseInsensitive) &&
                !result.contains(candidate, Qt::CaseInsensitive)) {
                result.append(candidate);
            }
        }
        if (result.isEmpty()) {
            result.append(QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        }
        for (const QString &uiFam : resolvedUiFamilies()) {
            if (!result.contains(uiFam, Qt::CaseInsensitive)) {
                result.append(uiFam);
            }
        }
        return result;
    }();
    return kFamilies;
}

void paintCheckmarkGlyph(QPainter &painter, const QRectF &indicatorRect, const QColor &tickColor,
                         qreal progress) {
    if (!indicatorRect.isValid() || progress <= 0.01) {
        return;
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setOpacity(painter.opacity() * std::clamp(progress, 0.0, 1.0));
    QPen pen(tickColor, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);

    const QPointF p0(indicatorRect.left() + indicatorRect.width() * 0.23,
                     indicatorRect.top() + indicatorRect.height() * 0.52);
    const QPointF p1(indicatorRect.left() + indicatorRect.width() * 0.43,
                     indicatorRect.top() + indicatorRect.height() * 0.72);
    const QPointF p2(indicatorRect.left() + indicatorRect.width() * 0.78,
                     indicatorRect.top() + indicatorRect.height() * 0.29);

    QPainterPath tick;
    tick.moveTo(p0);
    if (progress < 0.45) {
        const qreal seg = progress / 0.45;
        tick.lineTo(p0 + (p1 - p0) * seg);
    } else {
        tick.lineTo(p1);
        const qreal seg = (progress - 0.45) / 0.55;
        tick.lineTo(p1 + (p2 - p1) * seg);
    }
    painter.drawPath(tick);
    painter.restore();
}

class FullRowHoverDelegate final : public QStyledItemDelegate {
  public:
    explicit FullRowHoverDelegate(QAbstractItemView *view)
        : QStyledItemDelegate(view), view_(view), hoverAnim_(new QVariantAnimation(this)) {
        hoverAnim_->setEasingCurve(QEasingCurve::OutCubic);
        connect(hoverAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            hoverAlpha_ = std::clamp(v.toReal(), 0.0, 1.0);
            repaintRow(hoveredRow_);
            repaintRow(fadingOutRow_);
        });
        connect(hoverAnim_, &QVariantAnimation::finished, this, [this]() {
            if (hoveredRow_ < 0) {
                const int old = fadingOutRow_;
                fadingOutRow_ = -1;
                hoverAlpha_ = 0.0;
                repaintRow(old);
            } else {
                const int old = fadingOutRow_;
                fadingOutRow_ = -1;
                hoverAlpha_ = 1.0;
                repaintRow(old);
                repaintRow(hoveredRow_);
            }
        });
    }

    void setHoveredRow(int row) {
        if (hoveredRow_ == row) {
            return;
        }
        const int prev = hoveredRow_;
        hoveredRow_ = row;
        const int dur = animDuration(row >= 0 ? 85 : 110);
        if (dur <= 0) {
            hoverAnim_->stop();
            fadingOutRow_ = -1;
            hoverAlpha_ = (row >= 0) ? 1.0 : 0.0;
            repaintRow(prev);
            repaintRow(hoveredRow_);
            return;
        }
        fadingOutRow_ = prev;
        hoverAnim_->stop();
        hoverAnim_->setDuration(dur);
        hoverAnim_->setStartValue(row >= 0 ? 0.0 : hoverAlpha_);
        hoverAnim_->setEndValue(row >= 0 ? 1.0 : 0.0);
        hoverAnim_->start();
        repaintRow(prev);
        repaintRow(hoveredRow_);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override {
        QStyleOptionViewItem opt(option);
        opt.state &= ~QStyle::State_MouseOver;
        const ThemeTokens &t = activeThemeTokens();
        if (!(opt.state & QStyle::State_Selected)) {
            if (hoveredRow_ >= 0 && index.row() == hoveredRow_ && hoverAlpha_ > 0.01) {
                QColor fill = t.bgHover;
                fill.setAlphaF(hoverAlpha_);
                painter->fillRect(opt.rect, fill);
            } else if (fadingOutRow_ >= 0 && index.row() == fadingOutRow_) {
                const qreal outAlpha = (hoveredRow_ >= 0) ? (1.0 - hoverAlpha_) : hoverAlpha_;
                if (outAlpha > 0.01) {
                    QColor fill = t.bgHover;
                    fill.setAlphaF(outAlpha);
                    painter->fillRect(opt.rect, fill);
                }
            }
        }
        // Format PackQueueModel size column in tabular mono font and highlight collision rows.
        if (qobject_cast<const PackQueueModel *>(index.model()) != nullptr) {
            if (index.column() == PackQueueModel::ColumnSize) {
                opt.font = monoFont();
            }
            if (index.data(PackQueueModel::RoleHasCollision).toBool()) {
                opt.palette.setColor(QPalette::Text, t.err);
                opt.palette.setColor(QPalette::HighlightedText, t.err);
            }
        }
        QStyledItemDelegate::paint(painter, opt, index);

        // Draw crisp vector checkmark on checkable table cells styled via QTableView::indicator.
        const QVariant checkVar = index.data(Qt::CheckStateRole);
        if (checkVar.isValid() && static_cast<Qt::CheckState>(checkVar.toInt()) == Qt::Checked) {
            QStyleOptionViewItem checkOpt(opt);
            initStyleOption(&checkOpt, index);
            const QWidget *styleWidget =
                (checkOpt.widget != nullptr) ? checkOpt.widget : view_.data();
            if (styleWidget != nullptr && styleWidget->style() != nullptr) {
                const QRect ind = styleWidget->style()->subElementRect(
                    QStyle::SE_ItemViewItemCheckIndicator, &checkOpt, styleWidget);
                if (ind.isValid()) {
                    const bool enabled = (checkOpt.state & QStyle::State_Enabled) != 0;
                    paintCheckmarkGlyph(*painter, QRectF(ind), enabled ? t.accentText : t.textMuted,
                                        1.0);
                }
            }
        }
    }

  private:
    void repaintRow(int row) {
        if (view_ == nullptr || view_->model() == nullptr || view_->viewport() == nullptr ||
            row < 0 || row >= view_->model()->rowCount()) {
            return;
        }
        const QModelIndex first = view_->model()->index(row, 0);
        const QRect r = view_->visualRect(first);
        if (r.isValid()) {
            view_->viewport()->update(QRect(0, r.top(), view_->viewport()->width(), r.height()));
        }
    }

    QPointer<QAbstractItemView> view_;
    QVariantAnimation *hoverAnim_ = nullptr;
    int hoveredRow_ = -1;
    int fadingOutRow_ = -1;
    qreal hoverAlpha_ = 0.0;
};

class FullRowHoverFilter final : public QObject {
  public:
    FullRowHoverFilter(QAbstractItemView *view, FullRowHoverDelegate *delegate)
        : QObject(view), view_(view), delegate_(delegate) {}

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (view_ != nullptr && delegate_ != nullptr && watched == view_->viewport() &&
            event != nullptr) {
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
    QPointer<QAbstractItemView> view_;
    QPointer<FullRowHoverDelegate> delegate_;
};

class StyledComboBox final : public QComboBox {
  public:
    explicit StyledComboBox(QWidget *parent = nullptr) : QComboBox(parent) {
        // Prevent long combo items from pushing narrow scroll-area cards past viewport width.
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        setMinimumContentsLength(4);

        auto *popupView = new QListView(this);
        popupView->setUniformItemSizes(true);
        popupView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        popupView->setTextElideMode(Qt::ElideRight);
        popupView->setFrameShape(QFrame::NoFrame);
        setView(popupView);
        setItemDelegate(new QStyledItemDelegate(this));
    }

    void showPopup() override {
        if (QAbstractItemView *popupView = view(); popupView != nullptr) {
            popupView->setMinimumWidth(width());
        }
        QComboBox::showPopup();
        update();
    }

    void hidePopup() override {
        QComboBox::hidePopup();
        update();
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
        const QColor color = isEnabled() ? t.iconMuted : t.textMuted;
        const bool popupOpen = (view() != nullptr && view()->isVisible());

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);

        const qreal cx = dropRect.center().x() + 0.5;
        const qreal cy = dropRect.center().y() + 0.5;
        QPainterPath chevron;
        if (popupOpen) {
            chevron.moveTo(cx - 3.5, cy + 1.6);
            chevron.lineTo(cx, cy - 2.0);
            chevron.lineTo(cx + 3.5, cy + 1.6);
        } else {
            chevron.moveTo(cx - 3.5, cy - 1.6);
            chevron.lineTo(cx, cy + 2.0);
            chevron.lineTo(cx + 3.5, cy - 1.6);
        }
        p.drawPath(chevron);
    }
};

class StyledCheckBox final : public QCheckBox {
  public:
    explicit StyledCheckBox(const QString &text, QWidget *parent = nullptr)
        : QCheckBox(text, parent), tickAnim_(new QVariantAnimation(this)) {
        tickAnim_->setEasingCurve(QEasingCurve::OutCubic);
        connect(tickAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            tickProgress_ = std::clamp(v.toReal(), 0.0, 1.0);
            update();
        });
        connect(this, &QCheckBox::toggled, this, [this](bool checked) {
            const int dur = animDuration(120);
            if (dur <= 0 || !isVisible()) {
                tickAnim_->stop();
                tickProgress_ = checked ? 1.0 : 0.0;
                update();
                return;
            }
            tickAnim_->stop();
            tickAnim_->setDuration(dur);
            tickAnim_->setStartValue(tickProgress_);
            tickAnim_->setEndValue(checked ? 1.0 : 0.0);
            tickAnim_->start();
        });
    }

  protected:
    void paintEvent(QPaintEvent *event) override {
        QCheckBox::paintEvent(event);
        const qreal progress = (tickAnim_->state() == QAbstractAnimation::Running)
                                   ? tickProgress_
                                   : (isChecked() ? 1.0 : 0.0);
        if (progress <= 0.01) {
            return;
        }

        QStyleOptionButton opt;
        initStyleOption(&opt);
        const QRect ind = style()->subElementRect(QStyle::SE_CheckBoxIndicator, &opt, this);
        if (!ind.isValid()) {
            return;
        }

        const ThemeTokens &t = activeThemeTokens();
        const QColor tickColor = isEnabled() ? t.accentText : t.textMuted;

        QPainter p(this);
        paintCheckmarkGlyph(p, QRectF(ind), tickColor, progress);
    }

  private:
    QVariantAnimation *tickAnim_ = nullptr;
    qreal tickProgress_ = 0.0;
};

void paintIconGlyph(QPainter &p, IconKind kind, const QColor &color, const QRectF &target) {
    const qreal side = std::min(target.width(), target.height());
    if (side <= 0.0) {
        return;
    }

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal ox = target.x() + (target.width() - side) * 0.5;
    const qreal oy = target.y() + (target.height() - side) * 0.5;
    p.translate(ox, oy);
    const qreal scale = side / 16.0;
    p.scale(scale, scale);

    // Keep visual stroke weight consistent (~1.4px at 16px, slightly lighter at smaller sizes).
    qreal strokeWidth = 1.4;
    if (kind == IconKind::File || kind == IconKind::Folder) {
        strokeWidth = 1.35;
    } else if (kind == IconKind::Close) {
        strokeWidth = 1.45;
    }

    QPen pen(color, strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (kind) {
    case IconKind::Browse:
    case IconKind::Archive: {
        p.drawRoundedRect(QRectF(2.2, 5.2, 11.6, 8.6), 1.4, 1.4);
        QPainterPath lid;
        lid.moveTo(2.4, 5.2);
        lid.lineTo(4.1, 2.5);
        lid.lineTo(11.9, 2.5);
        lid.lineTo(13.6, 5.2);
        p.drawPath(lid);
        p.drawLine(QPointF(6.2, 8.6), QPointF(9.8, 8.6));
        break;
    }
    case IconKind::Pack: {
        p.drawLine(QPointF(8.0, 2.4), QPointF(8.0, 9.8));
        QPainterPath arrow;
        arrow.moveTo(5.0, 7.0);
        arrow.lineTo(8.0, 10.0);
        arrow.lineTo(11.0, 7.0);
        p.drawPath(arrow);
        QPainterPath tray;
        tray.moveTo(2.8, 10.6);
        tray.lineTo(2.8, 12.6);
        tray.quadTo(2.8, 13.6, 3.8, 13.6);
        tray.lineTo(12.2, 13.6);
        tray.quadTo(13.2, 13.6, 13.2, 12.6);
        tray.lineTo(13.2, 10.6);
        p.drawPath(tray);
        break;
    }
    case IconKind::Settings: {
        // Hollow outline knobs matching the outline icon family (§2.7.1).
        p.drawLine(QPointF(2.4, 4.3), QPointF(4.2, 4.3));
        p.drawLine(QPointF(7.2, 4.3), QPointF(13.6, 4.3));
        p.drawEllipse(QPointF(5.7, 4.3), 1.5, 1.5);

        p.drawLine(QPointF(2.4, 8.0), QPointF(8.8, 8.0));
        p.drawLine(QPointF(11.8, 8.0), QPointF(13.6, 8.0));
        p.drawEllipse(QPointF(10.3, 8.0), 1.5, 1.5);

        p.drawLine(QPointF(2.4, 11.7), QPointF(5.3, 11.7));
        p.drawLine(QPointF(8.3, 11.7), QPointF(13.6, 11.7));
        p.drawEllipse(QPointF(6.8, 11.7), 1.5, 1.5);
        break;
    }
    case IconKind::File: {
        QPainterPath doc;
        doc.moveTo(3.8, 2.0);
        doc.lineTo(9.4, 2.0);
        doc.lineTo(12.8, 5.4);
        doc.lineTo(12.8, 14.0);
        doc.lineTo(3.8, 14.0);
        doc.closeSubpath();
        p.drawPath(doc);

        QPainterPath fold;
        fold.moveTo(9.4, 2.0);
        fold.lineTo(9.4, 5.4);
        fold.lineTo(12.8, 5.4);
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
    case IconKind::Close: {
        p.drawLine(QPointF(4.4, 4.4), QPointF(11.6, 11.6));
        p.drawLine(QPointF(11.6, 4.4), QPointF(4.4, 11.6));
        break;
    }
    case IconKind::Refresh: {
        QPainterPath arc;
        const QRectF r(3.0, 3.0, 10.0, 10.0);
        arc.arcMoveTo(r, 40.0);
        arc.arcTo(r, 40.0, 295.0);
        p.drawPath(arc);
        QPainterPath head;
        head.moveTo(10.8, 3.0);
        head.lineTo(13.2, 5.4);
        head.lineTo(10.0, 5.9);
        p.drawPath(head);
        break;
    }
    case IconKind::Plus: {
        p.drawLine(QPointF(8.0, 3.2), QPointF(8.0, 12.8));
        p.drawLine(QPointF(3.2, 8.0), QPointF(12.8, 8.0));
        break;
    }
    case IconKind::ArrowUp: {
        p.drawLine(QPointF(8.0, 12.6), QPointF(8.0, 3.4));
        QPainterPath head;
        head.moveTo(4.5, 6.8);
        head.lineTo(8.0, 3.3);
        head.lineTo(11.5, 6.8);
        p.drawPath(head);
        break;
    }
    case IconKind::ArrowDown: {
        p.drawLine(QPointF(8.0, 3.4), QPointF(8.0, 12.6));
        QPainterPath head;
        head.moveTo(4.5, 9.2);
        head.lineTo(8.0, 12.7);
        head.lineTo(11.5, 9.2);
        p.drawPath(head);
        break;
    }
    case IconKind::ArrowLeft: {
        p.drawLine(QPointF(12.6, 8.0), QPointF(3.4, 8.0));
        QPainterPath head;
        head.moveTo(6.8, 4.5);
        head.lineTo(3.3, 8.0);
        head.lineTo(6.8, 11.5);
        p.drawPath(head);
        break;
    }
    case IconKind::Warning: {
        QPainterPath tri;
        tri.moveTo(8.0, 2.4);
        tri.lineTo(14.0, 13.2);
        tri.lineTo(2.0, 13.2);
        tri.closeSubpath();
        p.drawPath(tri);
        p.drawLine(QPointF(8.0, 6.2), QPointF(8.0, 9.6));
        p.drawPoint(QPointF(8.0, 11.4));
        break;
    }
    case IconKind::Info: {
        p.drawEllipse(QPointF(8.0, 8.0), 5.6, 5.6);
        p.drawLine(QPointF(8.0, 7.2), QPointF(8.0, 11.2));
        p.drawPoint(QPointF(8.0, 5.1));
        break;
    }
    case IconKind::Check: {
        QPainterPath check;
        check.moveTo(3.2, 8.4);
        check.lineTo(6.5, 11.6);
        check.lineTo(12.8, 4.6);
        p.drawPath(check);
        break;
    }
    case IconKind::WindowMinimize: {
        QPen thinPen(color, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(thinPen);
        p.drawLine(QPointF(3.5, 8.0), QPointF(12.5, 8.0));
        break;
    }
    case IconKind::WindowMaximize: {
        QPen thinPen(color, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(thinPen);
        p.drawRoundedRect(QRectF(3.5, 3.5, 9.0, 9.0), 1.0, 1.0);
        break;
    }
    case IconKind::WindowRestore: {
        QPen thinPen(color, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(thinPen);
        p.drawRoundedRect(QRectF(3.2, 5.2, 7.6, 7.6), 0.9, 0.9);
        QPainterPath back;
        back.moveTo(5.2, 5.2);
        back.lineTo(5.2, 3.6);
        back.quadTo(5.2, 3.0, 5.8, 3.0);
        back.lineTo(12.2, 3.0);
        back.quadTo(12.8, 3.0, 12.8, 3.6);
        back.lineTo(12.8, 10.0);
        back.quadTo(12.8, 10.6, 12.2, 10.6);
        back.lineTo(10.8, 10.6);
        p.drawPath(back);
        break;
    }
    case IconKind::Append: {
        // Archive box with open bottom-right corner and a crisp '+' badge.
        QPainterPath lid;
        lid.moveTo(2.2, 5.0);
        lid.lineTo(3.8, 2.5);
        lid.lineTo(11.2, 2.5);
        lid.lineTo(12.8, 5.0);
        p.drawPath(lid);

        QPainterPath box;
        box.moveTo(12.8, 6.8);
        box.lineTo(12.8, 5.0);
        box.lineTo(2.2, 5.0);
        box.lineTo(2.2, 11.6);
        box.quadTo(2.2, 12.8, 3.4, 12.8);
        box.lineTo(7.0, 12.8);
        p.drawPath(box);

        p.drawLine(QPointF(5.2, 8.0), QPointF(7.8, 8.0));

        p.drawLine(QPointF(11.4, 9.1), QPointF(11.4, 13.7));
        p.drawLine(QPointF(9.1, 11.4), QPointF(13.7, 11.4));
        break;
    }
    case IconKind::Consolidate: {
        // Converging vertical arrows compressing multiple generations into a single bar.
        p.drawLine(QPointF(8.0, 1.8), QPointF(8.0, 5.4));
        QPainterPath topHead;
        topHead.moveTo(5.4, 3.4);
        topHead.lineTo(8.0, 5.6);
        topHead.lineTo(10.6, 3.4);
        p.drawPath(topHead);

        p.drawLine(QPointF(2.4, 8.0), QPointF(13.6, 8.0));

        p.drawLine(QPointF(8.0, 14.2), QPointF(8.0, 10.6));
        QPainterPath bottomHead;
        bottomHead.moveTo(5.4, 12.6);
        bottomHead.lineTo(8.0, 10.4);
        bottomHead.lineTo(10.6, 12.6);
        p.drawPath(bottomHead);
        break;
    }
    case IconKind::History: {
        // Counter-clockwise history arc with clock hands inside.
        QPainterPath arc;
        const QRectF r(2.6, 2.6, 10.8, 10.8);
        arc.arcMoveTo(r, 154.0);
        arc.arcTo(r, 154.0, -319.0);
        p.drawPath(arc);

        QPainterPath arrow;
        arrow.moveTo(3.1, 3.2);
        arrow.lineTo(3.1, 5.7);
        arrow.lineTo(5.6, 5.7);
        p.drawPath(arrow);

        QPainterPath hands;
        hands.moveTo(8.0, 5.2);
        hands.lineTo(8.0, 8.0);
        hands.lineTo(10.2, 9.4);
        p.drawPath(hands);
        break;
    }
    case IconKind::Splice: {
        // Two streams on the left merging smoothly into a single output arrow on the right.
        QPainterPath topStream;
        topStream.moveTo(2.4, 4.2);
        topStream.lineTo(4.6, 4.2);
        topStream.cubicTo(7.0, 4.2, 7.0, 8.0, 9.2, 8.0);
        p.drawPath(topStream);

        QPainterPath bottomStream;
        bottomStream.moveTo(2.4, 11.8);
        bottomStream.lineTo(4.6, 11.8);
        bottomStream.cubicTo(7.0, 11.8, 7.0, 8.0, 9.2, 8.0);
        p.drawPath(bottomStream);

        p.drawLine(QPointF(9.2, 8.0), QPointF(13.5, 8.0));
        QPainterPath head;
        head.moveTo(11.0, 5.4);
        head.lineTo(13.6, 8.0);
        head.lineTo(11.0, 10.6);
        p.drawPath(head);
        break;
    }
    case IconKind::Split: {
        // One input stream branching into two selected output streams on the right.
        p.drawLine(QPointF(2.4, 8.0), QPointF(6.4, 8.0));

        QPainterPath topBranch;
        topBranch.moveTo(6.4, 8.0);
        topBranch.cubicTo(8.6, 8.0, 8.6, 4.2, 11.0, 4.2);
        topBranch.lineTo(13.4, 4.2);
        p.drawPath(topBranch);

        QPainterPath topHead;
        topHead.moveTo(11.4, 2.2);
        topHead.lineTo(13.5, 4.2);
        topHead.lineTo(11.4, 6.2);
        p.drawPath(topHead);

        QPainterPath bottomBranch;
        bottomBranch.moveTo(6.4, 8.0);
        bottomBranch.cubicTo(8.6, 8.0, 8.6, 11.8, 11.0, 11.8);
        bottomBranch.lineTo(13.4, 11.8);
        p.drawPath(bottomBranch);

        QPainterPath bottomHead;
        bottomHead.moveTo(11.4, 9.8);
        bottomHead.lineTo(13.5, 11.8);
        bottomHead.lineTo(11.4, 13.8);
        p.drawPath(bottomHead);
        break;
    }
    case IconKind::Search:
        p.drawEllipse(QPointF(7.0, 7.0), 4.3, 4.3);
        p.drawLine(QPointF(10.2, 10.2), QPointF(13.4, 13.4));
        break;
    case IconKind::More:
        for (const qreal x : {3.6, 8.0, 12.4}) {
            p.drawEllipse(QPointF(x, 8.0), 0.5, 0.5);
        }
        break;
    case IconKind::ExtractTo: {
        // A folder with an arrow going into it.
        QPainterPath folder;
        folder.moveTo(2.0, 7.4);
        folder.lineTo(2.0, 3.4);
        folder.lineTo(6.0, 3.4);
        folder.lineTo(7.4, 4.9);
        folder.lineTo(14.0, 4.9);
        folder.lineTo(14.0, 13.0);
        folder.lineTo(2.0, 13.0);
        folder.lineTo(2.0, 11.4);
        p.drawPath(folder);
        p.drawLine(QPointF(2.0, 9.4), QPointF(9.2, 9.4));
        QPainterPath head;
        head.moveTo(7.2, 7.4);
        head.lineTo(9.2, 9.4);
        head.lineTo(7.2, 11.4);
        p.drawPath(head);
        break;
    }
    case IconKind::Document: {
        QPainterPath page;
        page.moveTo(9.4, 2.2);
        page.lineTo(3.8, 2.2);
        page.lineTo(3.8, 13.8);
        page.lineTo(12.2, 13.8);
        page.lineTo(12.2, 5.0);
        page.closeSubpath();
        p.drawPath(page);
        p.drawLine(QPointF(6.0, 8.0), QPointF(10.0, 8.0));
        p.drawLine(QPointF(6.0, 10.8), QPointF(10.0, 10.8));
        break;
    }
    case IconKind::Image: {
        p.drawRoundedRect(QRectF(2.2, 3.2, 11.6, 9.6), 1.2, 1.2);
        QPainterPath hills;
        hills.moveTo(2.6, 11.4);
        hills.lineTo(6.0, 7.9);
        hills.lineTo(8.6, 10.5);
        hills.lineTo(10.0, 9.1);
        hills.lineTo(13.4, 12.0);
        p.drawPath(hills);
        p.drawEllipse(QPointF(10.4, 6.1), 0.6, 0.6);
        break;
    }
    case IconKind::Audio:
        p.drawEllipse(QPointF(4.6, 11.8), 1.9, 1.6);
        p.drawEllipse(QPointF(11.4, 10.6), 1.9, 1.6);
        p.drawLine(QPointF(6.5, 11.8), QPointF(6.5, 4.0));
        p.drawLine(QPointF(13.3, 10.6), QPointF(13.3, 2.8));
        p.drawLine(QPointF(6.5, 4.0), QPointF(13.3, 2.8));
        break;
    case IconKind::List:
        for (const qreal y : {4.0, 8.0, 12.0}) {
            p.drawEllipse(QPointF(2.8, y), 0.4, 0.4);
            p.drawLine(QPointF(5.6, y), QPointF(13.6, y));
        }
        break;
    case IconKind::Tiles:
        for (const qreal x : {2.6, 9.0}) {
            for (const qreal y : {2.6, 9.0}) {
                p.drawRoundedRect(QRectF(x, y, 4.4, 4.4), 0.8, 0.8);
            }
        }
        break;
    case IconKind::Blocks:
        p.drawRoundedRect(QRectF(2.2, 2.6, 11.6, 10.8), 1.2, 1.2);
        p.drawLine(QPointF(8.8, 2.6), QPointF(8.8, 13.4));
        p.drawLine(QPointF(8.8, 7.4), QPointF(13.8, 7.4));
        break;
    case IconKind::SidePane:
        p.drawRoundedRect(QRectF(2.2, 3.2, 11.6, 9.6), 1.2, 1.2);
        p.drawLine(QPointF(9.6, 3.2), QPointF(9.6, 12.8));
        break;
    case IconKind::Video: {
        p.drawRoundedRect(QRectF(2.2, 3.2, 11.6, 9.6), 1.2, 1.2);
        QPainterPath play;
        play.moveTo(6.7, 5.9);
        play.lineTo(10.1, 8.0);
        play.lineTo(6.7, 10.1);
        play.closeSubpath();
        p.drawPath(play);
        break;
    }
    case IconKind::Remove: {
        // Clean geometric trash bin: lid, handle, body, two inner ribs.
        p.drawLine(QPointF(2.6, 4.4), QPointF(13.4, 4.4));
        QPainterPath handle;
        handle.moveTo(6.0, 4.4);
        handle.lineTo(6.0, 2.8);
        handle.lineTo(10.0, 2.8);
        handle.lineTo(10.0, 4.4);
        p.drawPath(handle);
        QPainterPath bin;
        bin.moveTo(4.0, 4.4);
        bin.lineTo(4.8, 13.4);
        bin.lineTo(11.2, 13.4);
        bin.lineTo(12.0, 4.4);
        p.drawPath(bin);
        p.drawLine(QPointF(6.7, 6.8), QPointF(6.9, 11.2));
        p.drawLine(QPointF(9.3, 6.8), QPointF(9.1, 11.2));
        break;
    }
    }

    p.restore();
}

// Vector QIconEngine renders crisp strokes at any DPR (100/125/150/200%) without fixed 2x
// downsampling or runtime 45% alpha double-dimming (§2.7.1, §7.3.3).
class VectorIconEngine final : public QIconEngine {
  public:
    VectorIconEngine(IconKind kind, QColor color, int nominalSizePx)
        : kind_(kind), color_(std::move(color)), nominalSizePx_(std::max(10, nominalSizePx)) {}

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        if (painter == nullptr || !rect.isValid()) {
            return;
        }
        const QColor ink = (mode == QIcon::Disabled) ? activeThemeTokens().textMuted : color_;
        paintIconGlyph(*painter, kind_, ink, QRectF(rect));
    }

    [[nodiscard]] QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }

    [[nodiscard]] QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                                       qreal scale) override {
        const QSize target = size.isValid() ? size : QSize(nominalSizePx_, nominalSizePx_);
        const qreal dpr = std::max(1.0, scale);
        QPixmap pm(qRound(target.width() * dpr), qRound(target.height() * dpr));
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        QPainter painter(&pm);
        paint(&painter, QRect(QPoint(0, 0), target), mode, state);
        return pm;
    }

    [[nodiscard]] QIconEngine *clone() const override {
        return new VectorIconEngine(kind_, color_, nominalSizePx_);
    }

  private:
    IconKind kind_;
    QColor color_;
    int nominalSizePx_;
};

class AppIconEngine final : public QIconEngine {
  public:
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode, QIcon::State) override {
        if (painter == nullptr || !rect.isValid()) {
            return;
        }
        const qreal side = std::min(rect.width(), rect.height());
        const qreal ox = rect.x() + (rect.width() - side) * 0.5;
        const qreal oy = rect.y() + (rect.height() - side) * 0.5;

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->translate(ox, oy);
        const qreal s = side / 16.0;
        painter->scale(s, s);

        QLinearGradient grad(0.0, 0.8, 0.0, 15.2);
        grad.setColorAt(0.0, QColor(QStringLiteral("#2563eb")));
        grad.setColorAt(1.0, QColor(QStringLiteral("#1644c0")));
        painter->setPen(Qt::NoPen);
        painter->setBrush(grad);
        painter->drawRoundedRect(QRectF(1.0, 1.0, 14.0, 14.0), 3.4, 3.4);

        QPen glyphPen(QColor(QStringLiteral("#ffffff")), 1.35, Qt::SolidLine, Qt::RoundCap,
                      Qt::RoundJoin);
        painter->setPen(glyphPen);
        painter->setBrush(Qt::NoBrush);

        QPainterPath box;
        box.moveTo(3.6, 5.2);
        box.lineTo(12.4, 5.2);
        box.lineTo(12.4, 12.2);
        box.lineTo(3.6, 12.2);
        box.closeSubpath();
        painter->drawPath(box);

        QPainterPath lid;
        lid.moveTo(3.6, 5.2);
        lid.lineTo(4.7, 3.5);
        lid.lineTo(11.3, 3.5);
        lid.lineTo(12.4, 5.2);
        painter->drawPath(lid);

        QPainterPath seed;
        seed.moveTo(8.0, 6.8);
        seed.lineTo(10.1, 8.7);
        seed.lineTo(8.0, 10.6);
        seed.lineTo(5.9, 8.7);
        seed.closeSubpath();
        painter->drawPath(seed);

        painter->restore();
    }

    [[nodiscard]] QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }

    [[nodiscard]] QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                                       qreal scale) override {
        const QSize target = size.isValid() ? size : QSize(32, 32);
        const qreal dpr = std::max(1.0, scale);
        QPixmap pm(qRound(target.width() * dpr), qRound(target.height() * dpr));
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        QPainter painter(&pm);
        paint(&painter, QRect(QPoint(0, 0), target), mode, state);
        return pm;
    }

    [[nodiscard]] QIconEngine *clone() const override { return new AppIconEngine(); }
};

} // namespace

QFont uiFont(qreal pointSize) {
    QFont font;
    font.setFamilies(resolvedUiFamilies());
    font.setPointSizeF(pointSize);
    font.setStyleStrategy(QFont::PreferAntialias);
    // Without this, DirectWrite snaps every stroke to whole pixels. At fractional scaling (150 %),
    // strokes of one width then land on 1 or 2 px, so bold CJK (e.g. the horizontals of 解) looks
    // uneven and jagged. Unhinted outlines keep their design widths; layout is unchanged.
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

QFont monoFont(qreal pointSize) {
    QFont font;
    font.setFamilies(resolvedMonoFamilies());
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

class RotatedChevronIconEngine final : public QIconEngine {
  public:
    RotatedChevronIconEngine(qreal angleDeg, QColor color, int nominalSizePx)
        : angleDeg_(angleDeg), color_(std::move(color)),
          nominalSizePx_(std::max(10, nominalSizePx)) {}

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        if (painter == nullptr || !rect.isValid()) {
            return;
        }
        const qreal side = std::min(rect.width(), rect.height());
        if (side <= 0.0) {
            return;
        }
        const QColor ink = (mode == QIcon::Disabled) ? activeThemeTokens().textMuted : color_;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const qreal cx = rect.x() + rect.width() * 0.5;
        const qreal cy = rect.y() + rect.height() * 0.5;
        painter->translate(cx, cy);
        painter->rotate(angleDeg_);
        const qreal s = side / 16.0;
        painter->scale(s, s);

        QPen pen(ink, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        QPainterPath chevron;
        chevron.moveTo(-2.0, -4.0);
        chevron.lineTo(2.2, 0.0);
        chevron.lineTo(-2.0, 4.0);
        painter->drawPath(chevron);
        painter->restore();
    }

    [[nodiscard]] QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }

    [[nodiscard]] QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                                       qreal scale) override {
        const QSize target = size.isValid() ? size : QSize(nominalSizePx_, nominalSizePx_);
        const qreal dpr = std::max(1.0, scale);
        QPixmap pm(qRound(target.width() * dpr), qRound(target.height() * dpr));
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        QPainter painter(&pm);
        paint(&painter, QRect(QPoint(0, 0), target), mode, state);
        return pm;
    }

    [[nodiscard]] QIconEngine *clone() const override {
        return new RotatedChevronIconEngine(angleDeg_, color_, nominalSizePx_);
    }

  private:
    qreal angleDeg_;
    QColor color_;
    int nominalSizePx_;
};

QIcon makeIcon(IconKind kind, const QColor &color, int sizePx) {
    return QIcon(new VectorIconEngine(kind, color, sizePx));
}

QIcon makeRotatedChevronIcon(qreal progress01, const QColor &color, int sizePx) {
    const qreal clamped = std::clamp(progress01, 0.0, 1.0);
    return QIcon(new RotatedChevronIconEngine(clamped * 90.0, color, sizePx));
}

QIcon makeAppIcon() { return QIcon(new AppIconEngine()); }

} // namespace seedarc::gui
