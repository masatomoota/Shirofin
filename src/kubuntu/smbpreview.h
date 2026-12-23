// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "smb.h"

#include <KConfigGroup>
#include <KFileItem>
#include <KSharedConfig>

namespace Dolphin
{
// KIO 6.24 stats each preview candidate before checking the size limit.
// Use only listing metadata to reject disabled previews ahead of that stat.
inline bool skipSmbPreview(const KFileItem &item)
{
    if (!isSmbScheme(item.url().scheme())) {
        return false;
    }

    const KConfigGroup settings(KSharedConfig::openConfig(), QStringLiteral("PreviewSettings"));
    if (item.isDir()) {
        return !settings.readEntry("EnableRemoteFolderThumbnail", false);
    }

    const auto limit = settings.readEntry<qulonglong>("MaximumRemoteSize", 0);
    const auto size = item.entry().numberValue(KIO::UDSEntry::UDS_SIZE, -1);
    return limit == 0 || size == 0 || (size > 0 && static_cast<qulonglong>(size) > limit);
}
}
