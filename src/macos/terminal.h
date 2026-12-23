// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "dolphin_export.h"

#include <QUrl>
#include <functional>

namespace MacTerminal
{
DOLPHIN_EXPORT QString applicationName();
DOLPHIN_EXPORT void open(const QUrl &url, QObject *context, const std::function<void(const QString &)> &onError);
}
