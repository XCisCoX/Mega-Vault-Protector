#pragma once

#include <QtGlobal>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <QMouseEvent>
#include <QWidget>
#include <QWindow>

inline bool startEdgeResize(QWidget* window, const QMouseEvent* mouse) {
    if (window->isMaximized() || window->isFullScreen() || !window->windowHandle()) return false;
    const QPoint pos = window->mapFromGlobal(mouse->globalPos());
    constexpr int grip = 5;
    Qt::Edges edges;
    if (pos.x() < grip) edges |= Qt::LeftEdge;
    if (pos.x() >= window->width() - grip) edges |= Qt::RightEdge;
    if (pos.y() < grip) edges |= Qt::TopEdge;
    if (pos.y() >= window->height() - grip) edges |= Qt::BottomEdge;
    return edges && window->windowHandle()->startSystemResize(edges);
}
#endif
