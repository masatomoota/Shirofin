// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QList>
#include <QUrl>
#include <functional>

class QObject;

namespace FinderLabelReader
{
// Completed prefix only. A positive delay means the suffix is still
// unresolved and may be retried after that many milliseconds.
using Result = std::function<void(const QList<int> &, int retryAfterMs)>;

// One bounded batch per view. Never fetch the contents of the original file.
bool supports(const QUrl &url);
void read(QObject *context, const QList<QUrl> &urls, Result done);
}
