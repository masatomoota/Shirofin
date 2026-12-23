// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QString>

namespace Dolphin
{
inline bool isSmbScheme(const QString &scheme)
{
    return scheme == QLatin1String("smb") || scheme == QLatin1String("cifs");
}
}
