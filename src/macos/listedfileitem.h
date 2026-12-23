/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "kitemviews/private/kdirectorycontentscounterworker.h"
#include "protectedhomefolders.h"

#include <KFileItem>
#include <QMimeDatabase>

namespace Dolphin
{
inline bool isOnMountedNetwork(const QUrl &url)
{
    return url.isLocalFile() && KDirectoryContentsCounterWorker::isNetworkPath(url.toLocalFile());
}

inline bool isProtectedHomeFolder(const KFileItem &item)
{
    const auto url = item.url();
    if (!url.isLocalFile() || !item.isDir()) {
        return false;
    }

    const QString path = url.toLocalFile();
    if (isProtectedHomeFolder(path)) {
        return true;
    }
    if (!item.isLink()) {
        return false;
    }

    // The lister already read this link. Do not follow it on disk here.
    const QString target = item.entry().stringValue(KIO::UDSEntry::UDS_LINK_DEST);
    if (target.isEmpty()) {
        return false;
    }
    const QString linkPath = QDir::cleanPath(path);
    const QString targetPath = QDir::isAbsolutePath(target) ? target : linkPath.left(linkPath.lastIndexOf(QLatin1Char('/')) + 1) + target;
    return isProtectedHomeFolder(targetPath);
}

inline bool useListedFileMetadata(const KFileItem &item)
{
    return isOnMountedNetwork(item.url()) || isProtectedHomeFolder(item);
}

inline QMimeType listedMimeType(const KFileItem &item, const KIO::UDSEntry &entry)
{
    const QMimeDatabase database;
    if (entry.isDir()) {
        return database.mimeTypeForName(QStringLiteral("inode/directory"));
    }
    const auto mime = database.mimeTypeForName(entry.stringValue(KIO::UDSEntry::UDS_MIME_TYPE));
    return mime.isValid() ? mime : database.mimeTypeForFile(item.name(), QMimeDatabase::MatchExtension);
}

inline QString listedFileType(const KFileItem &item, const KIO::UDSEntry &entry)
{
    const auto type = entry.stringValue(KIO::UDSEntry::UDS_DISPLAY_TYPE);
    return type.isEmpty() ? listedMimeType(item, entry).comment() : type;
}

inline QString listedFileIcon(const KFileItem &item, const KIO::UDSEntry &entry)
{
    const auto icon = entry.stringValue(KIO::UDSEntry::UDS_ICON_NAME);
    return icon.isEmpty() ? listedMimeType(item, entry).iconName() : icon;
}
}
