/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <QImage>
#include <QSize>
#include <QString>

namespace DolphinMacPdfPreview
{
bool fileIsAvailableLocally(const QString &path);
QImage renderFirstPage(const QString &path, const QSize &requestedSize);
}
