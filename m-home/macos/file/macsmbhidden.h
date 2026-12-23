// SPDX-License-Identifier: LGPL-2.0-or-later

#pragma once

#include <QFile>
#include <QScopeGuard>
#include <QSet>
#include <QTextStream>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Dolphin
{
// Read alongside the listing in kio_file, never on the GUI thread. Anchor the
// lookup to the opened share directory and don't follow a link out of it.
inline QSet<QString> smbHiddenNames(int directory)
{
    // Check the directory entry before opening it. Besides rejecting links
    // and special files, this gives smbfs a lookup on a missing .hidden even
    // when its directory enumeration cache still holds an older listing.
    struct stat attributes{};
    if (::fstatat(directory, ".hidden", &attributes, AT_SYMLINK_NOFOLLOW) != 0) {
        return {};
    }
    // With a real .hidden the first lookup was positive. On macOS smbfs
    // an advancing directory mtime invalidates cached enumeration together
    // with negative names (smbfs_node.c, NNEGNCENTRIES). Seed one negative
    // lookup without creating, opening, following or hiding any object.
    struct stat ignored{};
    ::fstatat(directory, ".dolphin-smb-cache-probe", &ignored, AT_SYMLINK_NOFOLLOW);

    if (!S_ISREG(attributes.st_mode)) {
        return {};
    }
    const int fd = ::openat(directory, ".hidden", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        return {};
    }
    const auto closeFile = qScopeGuard([fd] {
        ::close(fd);
    });

    struct stat info{};
    QFile file;
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_dev != attributes.st_dev || info.st_ino != attributes.st_ino
        || !file.open(fd, QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }

    QSet<QString> hidden;
    QTextStream stream(&file);
    while (!stream.atEnd()) {
        const auto name = stream.readLine();
        if (name.isNull()) {
            break;
        }
        if (!name.isEmpty()) {
            hidden.insert(name);
        }
    }
    return hidden;
}
}
