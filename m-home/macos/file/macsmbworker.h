// SPDX-License-Identifier: LGPL-2.0-or-later
#pragma once

#include "macos/mountedsmb.h"
#include <QUrl>

namespace Dolphin
{
// Use KIO's normal out-of-process worker for mounted shares, even when a
// worker is being reused. A blocked network syscall cannot be canceled by
// waking a QThread's event loop.
inline bool useFileWorkerThread(const QUrl &url)
{
    static const bool threadsEnabled = qgetenv("KIO_ENABLE_WORKER_THREADS") != "0";
    return threadsEnabled && (!url.isLocalFile() || !isMountedSmbPath(url.toLocalFile()));
}
}
