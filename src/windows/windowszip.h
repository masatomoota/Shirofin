// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>
#include <QUrl>

#include <atomic>

namespace WindowsZip
{
inline bool accepts(const QUrl &url)
{
    return url.isLocalFile() && url.fileName().endsWith(QLatin1String(".zip"), Qt::CaseInsensitive);
}

struct Result {
    QString directory;
    QString error;
};

// Run on a worker thread. Cancellation before publication returns an empty result.
Result extract(const QString &archivePath, const std::atomic_bool &cancelled);
}
