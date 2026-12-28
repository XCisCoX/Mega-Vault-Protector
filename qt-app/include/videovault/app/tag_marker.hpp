#pragma once

#include <QAbstractItemView>
#include <QApplication>
#include <QHelpEvent>
#include <QStyle>
#include <QToolTip>
#include <QWidget>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>

namespace videovault::app {

inline void paintTagMarker(QPainter& painter, const QPointF& center, const QString& tag, bool dark) {
    // Use the case-folded name so filtering and sorting never shuffle colors.
    static const QColor colors[] = {
        QColor("#f4a451"), QColor("#72c783"), QColor("#ef7289"),
        QColor("#74aff4"), QColor("#b795ed"), QColor("#53c7bf")
    };
    unsigned hash = 0;
    for (const auto ch : tag.toCaseFolded()) hash = hash * 31 + ch.unicode();
    const QColor color = colors[hash % 6];
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(center);
    QPainterPath flag;
    flag.moveTo(-4, -6);
    flag.lineTo(4, -6);
    flag.lineTo(4, 6);
    flag.lineTo(0, 3);
    flag.lineTo(-4, 6);
    flag.closeSubpath();
    painter.fillPath(flag, dark ? color : color.darker(123));
    painter.restore();
}

class TagMarkerDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    bool helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option,
                   const QModelIndex& index) override {
        const QString tags = index.data().toString();
        if (event->type() == QEvent::ToolTip && !tags.isEmpty()) {
            QToolTip::showText(event->globalPos(), QStringLiteral("<qt>%1</qt>").arg(tags.toHtmlEscaped()), view);
            return true;
        }
        return QStyledItemDelegate::helpEvent(event, view, option, index);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const QString text = index.data().toString();
        if (text.isEmpty()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        // Preserve the view's selection, alternating rows and focus painting.
        painter->save();
        painter->setClipRect(option.rect, Qt::IntersectClip);
        auto surface = option;
        initStyleOption(&surface, index);
        surface.text.clear();
        const auto* widget = option.widget;
        auto* style = widget ? widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &surface, painter, widget);
        const bool dark = option.palette.color(QPalette::Base).lightness() < 128;
        int x = option.rect.left() + 10;
        for (const QString& name : text.split(QStringLiteral(", "))) {
            if (name.isEmpty()) continue;
            if (x + 4 > option.rect.right()) break;
            paintTagMarker(*painter, QPointF(x, option.rect.center().y()), name, dark);
            x += 13;
        }
        painter->restore();
    }
};

} // namespace videovault::app
