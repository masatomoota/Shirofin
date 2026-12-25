/*
 * SPDX-FileCopyrightText: 2011 Peter Penz <peter.penz19@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KITEMLISTSTYLEOPTION_H
#define KITEMLISTSTYLEOPTION_H

#include "dolphin_export.h"

#include <QFont>
#include <QFontMetrics>
#include <QPalette>
#include <QRect>

class DOLPHIN_EXPORT KItemListStyleOption
{
public:
    KItemListStyleOption();
    virtual ~KItemListStyleOption();

    QRect rect;
    QFont font;
    QFontMetrics fontMetrics;
    QPalette palette;
    int padding;
    int horizontalMargin;
    int verticalMargin;
    int iconSize;
    bool extendedSelectionRegion;
    int maxTextLines;
    int maxTextWidth;
    /// A selected item draws a neutral background while its view has no focus.
    bool neutralInactiveSelection;
    /// Only the main macOS details list, excluding the tree panel and column panes.
    bool macDetailsView = false;
    /// Main details list where Finder label colors are rendered on every platform.
    bool finderLabelView = false;

    /// Leading inset inside the name column, in logical pixels.
    int detailsNameInset() const
    {
        return macDetailsView ? 9 : 0;
    }

    bool operator==(const KItemListStyleOption &other) const;
    bool operator!=(const KItemListStyleOption &other) const;
};
#endif
