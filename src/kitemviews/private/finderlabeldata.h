/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef FINDERLABELDATA_H
#define FINDERLABELDATA_H

#include <QByteArrayView>

namespace FinderLabelData
{
int fromTags(QByteArrayView data);
int fromFinderInfo(QByteArrayView data);
}

#endif
