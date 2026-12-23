// SPDX-License-Identifier: GPL-2.0-or-later
#include "dragposition.h"

#include <QGraphicsSceneMouseEvent>
#include <QGuiApplication>
#include <QLibraryInfo>
#include <QWidget>

#import <AppKit/AppKit.h>

QPoint MacDrag::multiFileHotSpot(const QGraphicsSceneMouseEvent &event, QPoint hotSpot)
{
    // Qt 6.12.1's QCocoaDrag::maybeDragMultipleItems uses the hotspot as
    // the NSDraggingItem origin in the source view. Single URLs use a different path.
    if (!event.widget() || QGuiApplication::platformName() != QLatin1String("cocoa") || QLibraryInfo::version() != QVersionNumber(6, 12, 1)) {
        return hotSpot;
    }
    QWidget *source = event.widget()->internalWinId() ? event.widget() : event.widget()->nativeParentWidget();
    if (!source || !source->width() || !source->height()) {
        return hotSpot;
    }
    NSView *view = (__bridge NSView *)reinterpret_cast<void *>(source->internalWinId());
    if (!view.isFlipped) {
        return hotSpot;
    }
    // Use the initiating mouse event in Cocoa points, even when Qt's scale
    // is overridden. The event can also arrive via Qt's queued dispatch.
    NSEvent *mouse = NSApp.currentEvent;
    if (mouse.type == NSEventTypeLeftMouseDragged && mouse.window == view.window) {
        return QPointF::fromCGPoint([view convertPoint:mouse.locationInWindow fromView:nil]).toPoint() - hotSpot;
    }
    const QPoint pos = source->mapFromGlobal(event.screenPos());
    const auto size = view.bounds.size;
    return QPoint(qRound(pos.x() * size.width / source->width()), qRound(pos.y() * size.height / source->height())) - hotSpot;
}
