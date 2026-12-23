// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QStringList>

namespace MacHeif
{
bool supports(const QString &path);

// Convert sequentially off the UI thread. Return just the failed file names.
QStringList convert(const QStringList &paths);
}
