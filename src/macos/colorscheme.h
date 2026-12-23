// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

class KActionMenu;
class QObject;

namespace MacColorScheme
{
void initialize();
KActionMenu *createMenu(QObject *parent);
}
