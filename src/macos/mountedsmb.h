// SPDX-License-Identifier: LGPL-2.0-or-later

#pragma once

#include <QDir>
#include <QFile>

#include <cstdlib>
#include <cstring>
#include <sys/mount.h>

namespace Dolphin
{
// Resolve mount boundaries lexically. Both canonicalFilePath() and statfs(path)
// can wait for a disconnected server. A nested local mount wins over its parent.
template<typename RootAt>
inline qsizetype matchingMountIndex(const QString &path, qsizetype count, RootAt rootAt)
{
    const QString clean = QDir::cleanPath(path).normalized(QString::NormalizationForm_C);
    qsizetype longest = 0;
    bool exact = false;
    qsizetype best = -1;
    for (qsizetype i = 0; i < count; ++i) {
        const QString root = rootAt(i).normalized(QString::NormalizationForm_C);
        // A case-insensitive local volume may accept /volumes/Share. Prefer
        // an exact spelling if case-distinct mount points actually coexist.
        if (root.isEmpty() || root.size() > clean.size() || root.size() < longest || (root.size() == longest && exact)) {
            continue;
        }
        if (!clean.startsWith(root, Qt::CaseInsensitive) || (clean.size() != root.size() && clean.at(root.size()) != QLatin1Char('/'))) {
            continue;
        }
        longest = root.size();
        exact = clean.startsWith(root);
        best = i;
    }
    return best;
}

inline bool isMountedSmbPath(const QString &path, const struct statfs *mounts, int count)
{
    const auto index = matchingMountIndex(path, count, [mounts](qsizetype i) {
        return QFile::decodeName(mounts[i].f_mntonname);
    });
    return index >= 0 && std::strcmp(mounts[index].f_fstypename, "smbfs") == 0;
}

inline bool isMountedSmbPath(const QString &path)
{
    // Check on directory changes and worker assignment so that a newly
    // mounted share cannot inherit a local worker from an older snapshot.
    struct statfs *mounts = nullptr;
    const int count = getmntinfo_r_np(&mounts, MNT_NOWAIT);
    const bool smb = isMountedSmbPath(path, mounts, count);
    std::free(mounts);
    return smb;
}
}
