/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QStringList>

class QMainWindow;

namespace WindowsDefaults
{
// Three ordered slots. An unresolved path stays empty, including the home slot.
QStringList resolveFolders(const QString &localData);

// Called before the first settings lookup. Returns whether to arrange a new window.
bool initialize();
void arrangeDocks(QMainWindow *window);
}
