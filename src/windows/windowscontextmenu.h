/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <QStringList>

class QWidget;

namespace WindowsContextMenu
{
// Returns false if a shell menu could not be prepared. Cancelling the menu is handled.
bool show(const QStringList &paths, QWidget *owner);
bool showBackground(const QString &directory, QWidget *owner);
// Creates and queries the real shell menu without displaying or invoking it.
bool inspect(const QStringList &paths, int *itemCount);
bool inspectBackground(const QString &directory, int *itemCount);
}
