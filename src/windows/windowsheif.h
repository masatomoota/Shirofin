// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QStringList>

namespace WindowsHeif
{
bool supports(const QString &path);

// Run off the GUI thread. Returns the names of files that could not be converted.
QStringList convert(const QStringList &paths);
}
