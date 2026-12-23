// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QFile>
#include <QFileInfo>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/param.h>
#include <unistd.h>

static bool testFailureArmed(int fd, const QString &name)
{
    const auto root = qEnvironmentVariable("DOLPHIN_COPY_TEST_ROOT");
    char path[MAXPATHLEN];
    return !root.isEmpty() && ::fcntl(fd, F_GETPATH, path) == 0 && QFileInfo(QFile::decodeName(path)).absolutePath() == root
        && QFileInfo::exists(root + name);
}

static int test_fsync(int fd)
{
    if (::fsync(fd) == 0) {
        if (!testFailureArmed(fd, QStringLiteral("/fail-sync"))) {
            return 0;
        }
        errno = ENOSPC;
    }
    return -1;
}

static int test_close(int fd)
{
    const bool fail = testFailureArmed(fd, QStringLiteral("/fail-close"));
    if (testFailureArmed(fd, QStringLiteral("/replace-output"))) {
        // A second client replaces the direct destination before cleanup.
        const QByteArray replacement = qgetenv("DOLPHIN_COPY_TEST_ROOT") + "/replace-output";
        char path[MAXPATHLEN];
        if (::fcntl(fd, F_GETPATH, path) == 0) {
            ::rename(replacement.constData(), path);
        }
    }
    if (testFailureArmed(fd, QStringLiteral("/replace-target"))) {
        const QByteArray root = qgetenv("DOLPHIN_COPY_TEST_ROOT");
        ::rename(QByteArray(root + "/replace-target").constData(), QByteArray(root + "/target").constData());
    }
    if (testFailureArmed(fd, QStringLiteral("/short-output"))) {
        // A successful close alone cannot prove that all data was saved.
        ::ftruncate(fd, 1);
    }
    if (::close(fd) == 0) {
        if (!fail) {
            return 0;
        }
        errno = EIO;
    }
    return -1;
}
