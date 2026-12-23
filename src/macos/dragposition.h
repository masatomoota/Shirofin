// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QPoint>

class QGraphicsSceneMouseEvent;

namespace MacDrag
{
QPoint multiFileHotSpot(const QGraphicsSceneMouseEvent &event, QPoint hotSpot);
}
