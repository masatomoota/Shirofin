/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QAnyStringView>
#include <QDir>

#include <algorithm>

namespace Dolphin
{
inline bool isProtectedHomeFolderName(QAnyStringView name)
{
    constexpr QLatin1StringView names[] = {
        QLatin1StringView("Desktop"),
        QLatin1StringView("Documents"),
        QLatin1StringView("Downloads"),
        QLatin1StringView("Music"),
        QLatin1StringView("Pictures"),
        QLatin1StringView("Movies"),
    };
    return std::ranges::any_of(names, [name](QLatin1StringView candidate) {
        return QAnyStringView::compare(name, candidate, Qt::CaseInsensitive) == 0;
    });
}

inline bool isProtectedHomeFolder(const QString &path)
{
    // Inspect only paths and listing metadata. Probing a directory to find
    // out whether it is protected can itself trigger a macOS access prompt.
    const QString cleanPath = QDir::cleanPath(path);
    const qsizetype separator = cleanPath.lastIndexOf(QLatin1Char('/'));
    if (separator <= 0 || !isProtectedHomeFolderName(QStringView(cleanPath).sliced(separator + 1))) {
        return false;
    }

    const QString parent = cleanPath.left(separator).normalized(QString::NormalizationForm_C);
    const QString home = QDir::homePath().normalized(QString::NormalizationForm_C);
    return parent.compare(home, Qt::CaseInsensitive) == 0 || parent.compare(QLatin1StringView("/System/Volumes/Data") + home, Qt::CaseInsensitive) == 0;
}
}
