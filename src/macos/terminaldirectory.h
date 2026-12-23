// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QFile>

#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

// Pin the directory while LaunchServices processes the request. A terminal
// may execute regular files, so testing the path once is insufficient.
class MacTerminalDirectory final
{
public:
    explicit MacTerminalDirectory(const QString &path)
        : m_fd(::open(QFile::encodeName(path).constData(), O_DIRECTORY | O_NONBLOCK | O_CLOEXEC))
    {
        struct statfs volume;
        char name[MAXPATHLEN];
        if (m_fd >= 0 && ::fstatfs(m_fd, &volume) == 0 && (volume.f_flags & MNT_LOCAL) && ::fcntl(m_fd, F_GETPATH, name) == 0) {
            m_path = name;
        }
    }

    ~MacTerminalDirectory()
    {
        if (m_fd >= 0) {
            ::close(m_fd);
        }
    }

    const QByteArray &path() const
    {
        return m_path;
    }

    bool matches(const char *path) const
    {
        struct stat held, current;
        return !m_path.isEmpty() && path && ::fstat(m_fd, &held) == 0 && ::lstat(path, &current) == 0 && S_ISDIR(current.st_mode)
            && held.st_dev == current.st_dev && held.st_ino == current.st_ino;
    }

private:
    Q_DISABLE_COPY_MOVE(MacTerminalDirectory)
    const int m_fd;
    QByteArray m_path;
};
