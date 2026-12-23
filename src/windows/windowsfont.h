/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef WINDOWSFONT_H
#define WINDOWSFONT_H

#include <QFont>
#include <QLocale>

#include <functional>

class KConfigGroup;

namespace WindowsFont
{
QFont preferredFont(const QFont &base, QLocale::Language uiLanguage, const KConfigGroup &general, const std::function<bool(const QString &)> &hasFamily);
void applyApplicationFont();
}

#endif
