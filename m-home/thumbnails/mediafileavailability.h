// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QFileInfo>
#include <QString>

#ifdef Q_OS_WIN
#include <QDir>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

inline bool pathIsAvailableLocally(const QString &path)
{
#ifdef Q_OS_WIN
    QString nativePath = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (!nativePath.startsWith(QStringLiteral("\\\\?\\"))) {
        if (nativePath.startsWith(QStringLiteral("\\\\"))) {
            nativePath = QStringLiteral("\\\\?\\UNC\\") + nativePath.mid(2);
        } else {
            nativePath = QStringLiteral("\\\\?\\") + nativePath;
        }
    }
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(nativePath.utf16()));
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    // Windows SDK recall bits; test directly because some MinGW SDKs omit the macros.
    constexpr DWORD offlineOrRecall = 0x00001000 | 0x00040000 | 0x00400000;
    constexpr DWORD unavailable = offlineOrRecall;
    return (attributes & unavailable) == 0;
#else
    const QFileInfo info(path);
    return info.exists();
#endif
}

inline bool mediaFileIsAvailableLocally(const QString &path)
{
    return pathIsAvailableLocally(path) && QFileInfo(path).isFile();
}
