// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QList>
#include <QUrl>

class DolphinView;

namespace MacQuickLook
{
void toggle(DolphinView *source, const QList<QUrl> &urls);
}
