/*
 * SPDX-FileCopyrightText: 2011 Peter Penz <peter.penz19@gmail.com>
 * SPDX-FileCopyrightText: 2013 Frank Reininghaus <frank78ac@googlemail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kdirectorycontentscounterworker.h"

// Required includes for countDirectoryContents():
#if defined(Q_OS_WIN) || defined(Q_OS_HAIKU)
#include <QDir>
#include <QDirIterator>
#else
#include <QElapsedTimer>
#include <fts.h>
#include <sys/stat.h>
#include <sys/types.h>
#endif

#ifdef Q_OS_MACOS
#include "macos/protectedhomefolders.h"
#include <QFile>
#include <sys/mount.h>
#include <utility>
#endif

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

KDirectoryContentsCounterWorker::KDirectoryContentsCounterWorker(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<KDirectoryContentsCounterWorker::Options>();
}

bool KDirectoryContentsCounterWorker::isNetworkPath(const QString &path)
{
#ifdef Q_OS_WIN
    // UNC paths are identifiable without contacting the server. GetDriveTypeW only
    // inspects the root type, and also catches mapped network drives.
    if (path.startsWith(QStringLiteral("\\\\")) || path.startsWith(QStringLiteral("//"))) {
        return true;
    }
    if (path.size() < 3 || path.at(1) != QLatin1Char(':') || (path.at(2) != QLatin1Char('\\') && path.at(2) != QLatin1Char('/'))) {
        return false;
    }
    const QString root = QDir::toNativeSeparators(path.left(3));
    return !root.isEmpty() && GetDriveTypeW(reinterpret_cast<LPCWSTR>(root.utf16())) == DRIVE_REMOTE;
#elif defined(Q_OS_MACOS)
    // Read the cached mount table without probing a possibly disconnected share.
    // Many items are checked in one event-loop turn, so reuse the snapshot briefly.
    static thread_local QElapsedTimer age;
    static thread_local QStringList remoteRoots;
    if (!age.isValid() || age.elapsed() > 1000) {
        struct statfs *mounts = nullptr;
        const int count = getmntinfo_r_np(&mounts, MNT_NOWAIT);
        if (count > 0) {
            remoteRoots.clear();
            for (int i = 0; i < count; ++i) {
                if (!(mounts[i].f_flags & MNT_LOCAL)) {
                    remoteRoots.append(QFile::decodeName(mounts[i].f_mntonname).normalized(QString::NormalizationForm_C));
                }
            }
            free(mounts);
        }
        age.start();
    }
    const auto normalized = path.normalized(QString::NormalizationForm_C);
    for (const auto &root : std::as_const(remoteRoots)) {
        if (normalized.compare(root, Qt::CaseInsensitive) == 0 || normalized.startsWith(root + QLatin1Char('/'), Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
#else
    Q_UNUSED(path)
    return false;
#endif
}

#if !defined(Q_OS_WIN) && !defined(Q_OS_HAIKU)
void KDirectoryContentsCounterWorker::walkDir(const QString &dirPath, bool countHiddenFiles, uint allowedRecursiveLevel)
{
    QByteArray text = dirPath.toLocal8Bit();
    char *rootPath = new char[text.size() + 1];
    ::strncpy(rootPath, text.constData(), text.size() + 1);
    char *path[2]{rootPath, nullptr};

    // follow symlink only for root dir, and avoid changing process CWD in worker thread
    auto tree = ::fts_open(path, FTS_COMFOLLOW | FTS_PHYSICAL | FTS_XDEV | FTS_NOCHDIR, nullptr);
    if (!tree) {
        delete[] rootPath;
        return;
    }

    FTSENT *node;
    long long totalSize = -1;
    int totalCount = -1;
    QElapsedTimer timer;
    timer.start();

    while ((node = fts_read(tree)) && !m_stopping) {
        auto info = node->fts_info;

        if (info == FTS_DC) {
            // ignore directories clausing cycles
            continue;
        }
        if (info == FTS_DNR) {
            // ignore directories that can’t be read
            continue;
        }
        if (info == FTS_ERR) {
            // ignore directories causing errors
            fts_set(tree, node, FTS_SKIP);
            continue;
        }
        if (info == FTS_DP) {
            // ignore end traversal of dir
            continue;
        }

        if (!countHiddenFiles && node->fts_name[0] == '.' && strncmp(".git", node->fts_name, 4) != 0) {
            // skip hidden files, except .git dirs
            if (info == FTS_D) {
                fts_set(tree, node, FTS_SKIP);
            }
            continue;
        }

        if (info == FTS_F) {
            // only count files that are physical (aka skip /proc/kcore...)
            // naive size counting not taking into account effective disk space used (aka size/block_size * block_size)
            // skip directory size (usually a 4KB block)
            if (node->fts_statp->st_blocks > 0 && totalSize >= 0) {
                totalSize += node->fts_statp->st_size;
            }
        }

        if (info == FTS_D) {
#ifdef Q_OS_MACOS
            const bool protectedHomeFolder = node->fts_level > 0 && node->fts_level <= (int)allowedRecursiveLevel
                && Dolphin::isProtectedHomeFolderName(QLatin1StringView(node->fts_name, node->fts_namelen))
                && Dolphin::isProtectedHomeFolder(QFile::decodeName(node->fts_path));
            // Count the entry without descending into it. A protected folder
            // makes the parent size unknown, even if we can count its entries.
            if (protectedHomeFolder || (node->fts_statp->st_flags & SF_DATALESS)) {
                if (protectedHomeFolder) {
                    totalSize = -1;
                }
                fts_set(tree, node, FTS_SKIP);
                if (node->fts_level == 1) {
                    ++totalCount;
                }
                continue;
            }
#endif
            if (node->fts_level == 0) {
                // first read was successful, we can init counters
                totalSize = 0;
                totalCount = 0;
            }

            if (node->fts_level > (int)allowedRecursiveLevel) {
                // skip too deep nodes
                fts_set(tree, node, FTS_SKIP);
                continue;
            }
        }
        // count first level elements
        if (node->fts_level == 1) {
            ++totalCount;
        }

        // delay intermediate results
        if (timer.hasExpired(200) || node->fts_level == 0) {
            Q_EMIT intermediateResult(dirPath, totalCount, totalSize);
            timer.restart();
        }
    }

    delete[] rootPath;
    fts_close(tree);
    if (errno != 0) {
        return;
    }

    if (!m_stopping) {
        Q_EMIT result(dirPath, totalCount, totalSize);
    }
}
#endif

void KDirectoryContentsCounterWorker::stop()
{
    m_stopping = true;
}

bool KDirectoryContentsCounterWorker::stopping() const
{
    return m_stopping;
}

QString KDirectoryContentsCounterWorker::scannedPath() const
{
    const QMutexLocker lock(&m_pathMutex);
    return m_scannedPath;
}

void KDirectoryContentsCounterWorker::countDirectoryContents(const QString &path, Options options, int maxRecursiveLevel)
{
    const bool countHiddenFiles = options & CountHiddenFiles;
    {
        const QMutexLocker lock(&m_pathMutex);
        m_scannedPath = path;
    }

#if defined(Q_OS_WIN) || defined(Q_OS_HAIKU) || defined(Q_OS_MACOS)
    if (isNetworkPath(path)) {
        // Network directory enumeration can block for a long time when a share is
        // unavailable. The view can still show the folder; its content count is unknown.
        Q_EMIT result(path, -1, 0);
        m_stopping = false;
        Q_EMIT finished();
        return;
    }
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_HAIKU)
    QDir dir(path);
    QDir::Filters filters = QDir::NoDotAndDotDot | QDir::System | QDir::AllEntries;
    if (countHiddenFiles) {
        filters |= QDir::Hidden;
    }

    QDirIterator it(dir.absolutePath(), filters, QDirIterator::NoIteratorFlags);
    int count = 0;
    while (!m_stopping && it.hasNext()) {
        it.next();
        ++count;
    }
    if (!m_stopping) {
        Q_EMIT result(path, count, 0);
    }
#else

    walkDir(path, countHiddenFiles, maxRecursiveLevel);

#endif

    m_stopping = false;
    Q_EMIT finished();
}

#include "moc_kdirectorycontentscounterworker.cpp"
