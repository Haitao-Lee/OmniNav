#include "ViewerScrollBar.h"

#include <QFocusEvent>
#include <QHoverEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOptionSlider>

ViewerScrollBar::ViewerScrollBar(QWidget* parent) : QScrollBar(Qt::Horizontal, parent) {
    setAttribute(Qt::WA_Hover);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    setAutoFillBackground(false);
    setFocusPolicy(Qt::StrongFocus);
}

bool ViewerScrollBar::event(QEvent* e) {
    auto hover = hovered_;
    bool focus = keyboardFocus_;
    switch (e->type()) {
    case QEvent::HoverEnter: case QEvent::HoverMove: {
        QStyleOptionSlider opt;
        initStyleOption(&opt);
        hover = style()->hitTestComplexControl(QStyle::CC_ScrollBar, &opt, static_cast<QHoverEvent*>(e)->pos(), this);
        break;
    }
    case QEvent::HoverLeave: case QEvent::Hide: hover = QStyle::SC_None; break;
    case QEvent::FocusIn: {
        const auto reason = static_cast<QFocusEvent*>(e)->reason();
        focus = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason || reason == Qt::ShortcutFocusReason;
        break;
    }
    case QEvent::FocusOut: case QEvent::MouseButtonPress: focus = false; break;
    case QEvent::KeyPress: focus = hasFocus(); break;
    default: break;
    }
    if (hover != hovered_ || focus != keyboardFocus_) {
        hovered_ = hover;
        keyboardFocus_ = focus;
        update();
    }
    return QScrollBar::event(e);
}

void ViewerScrollBar::paintEvent(QPaintEvent* e) {
    if (orientation() != Qt::Horizontal) { QScrollBar::paintEvent(e); return; }
    QStyleOptionSlider opt;
    initStyleOption(&opt);
    const auto part = [&](QStyle::SubControl c) { return style()->subControlRect(QStyle::CC_ScrollBar, &opt, c, this); };
    const QRect groove = part(QStyle::SC_ScrollBarGroove);
    const QRect slider = part(QStyle::SC_ScrollBarSlider);
    if (groove.isEmpty()) return;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal y = QRectF(groove).center().y();
    const QLineF rail(groove.left() + 1, y, groove.right() - 1, y);
    const bool hasRange = maximum() > minimum();
    const bool movable = isEnabled() && hasRange;
    p.setPen(QPen(QColor(12,18,24,130), 3, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(rail);
    p.setPen(QPen(QColor(207,216,225,movable ? 124 : 72), 1.3, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(rail);

    if (hasRange && !slider.isEmpty()) {
        const bool lit = movable && (isSliderDown() || hovered_ == QStyle::SC_ScrollBarSlider || keyboardFocus_);
        const qreal h = lit ? 9 : 6;
        const QRectF thumb(slider.left()+1, y-h/2, qMax(1,slider.width()-2), h);
        p.setPen(QPen(keyboardFocus_ ? QColor(255,255,255) : QColor(15,24,32,195), 1));
        p.setBrush(!movable ? QColor(150,159,169,155) : isSliderDown() ? QColor(140,214,244) :
                   lit ? QColor(225,235,242) : QColor(172,187,199));
        p.drawRoundedRect(thumb, h/2, h/2);
    }
    p.setBrush(Qt::NoBrush);
    for (auto c : {QStyle::SC_ScrollBarSubLine, QStyle::SC_ScrollBarAddLine}) {
        const QRect hit = part(c);
        if (hit.isEmpty()) continue;
        const auto center = QRectF(hit).center();
        const qreal side = center.x() < QRectF(groove).center().x() ? 1 : -1;
        QPainterPath arrow;
        arrow.moveTo(center + QPointF(1.6*side,-3.2));
        arrow.lineTo(center + QPointF(-1.6*side,0));
        arrow.lineTo(center + QPointF(1.6*side,3.2));
        p.setPen(QPen(QColor(14,21,28,145), 2.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(arrow);
        const bool canStep = movable && (c == QStyle::SC_ScrollBarSubLine ?
            sliderPosition() > minimum() : sliderPosition() < maximum());
        p.setPen(QPen(QColor(224,232,238,!canStep ? 83 : hovered_ == c ? 255 : 183),
                      1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(arrow);
    }
}
