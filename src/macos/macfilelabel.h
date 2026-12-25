// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QList>
#include <functional>

class QUrl;

namespace MacFileLabel
{
// Finder label indexes in input order, or 0 for no color. Call on a worker thread.
void read(const QList<QUrl> &urls, const std::function<void(int)> &report);
}
