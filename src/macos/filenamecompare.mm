// SPDX-License-Identifier: GPL-2.0-or-later
#include "filenamecompare.h"

#import <Foundation/Foundation.h>

int MacFileName::compare(const QString &left, const QString &right)
{
    // Large directories are sorted on worker threads without a Cocoa event loop.
    @autoreleasepool {
        return [left.toNSString() localizedStandardCompare:right.toNSString()];
    }
}
