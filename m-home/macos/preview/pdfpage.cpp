// SPDX-License-Identifier: GPL-2.0-or-later
#include "pdfpage.h"

#include <CoreGraphics/CoreGraphics.h>

#include <QFile>
#include <QImage>
#include <QSize>

#include <algorithm>
#include <cmath>
#include <memory>
#include <sys/stat.h>
#include <type_traits>

namespace
{
template<typename T>
using CfHandle = std::unique_ptr<std::remove_pointer_t<T>, decltype(&CFRelease)>;

bool isFinitePositiveRect(const CGRect &rect)
{
    return std::isfinite(rect.origin.x) && std::isfinite(rect.origin.y)
        && std::isfinite(rect.size.width) && std::isfinite(rect.size.height)
        && rect.size.width > 0 && rect.size.height > 0;
}
}

bool DolphinMacPdfPreview::fileIsAvailableLocally(const QString &path)
{
    if (path.isEmpty()) {
        return false;
    }

    const QByteArray encodedPath = QFile::encodeName(path);
    struct stat fileInfo {};
    if (::stat(encodedPath.constData(), &fileInfo) != 0 || !S_ISREG(fileInfo.st_mode)) {
        return false;
    }

    // macOS reports cloud-only placeholders as SF_DATALESS in st_flags.
    // UF_DATALESS is not defined by the macOS SDK; this is its actual flag.
    return (fileInfo.st_flags & SF_DATALESS) == 0;
}

QImage DolphinMacPdfPreview::renderFirstPage(const QString &path, const QSize &requestedSize)
{
    if (!fileIsAvailableLocally(path) || requestedSize.width() <= 0 || requestedSize.height() <= 0) {
        return {};
    }

    const QByteArray encodedPath = QFile::encodeName(path);
    CfHandle<CFURLRef> url(CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
                                                                  reinterpret_cast<const UInt8 *>(encodedPath.constData()),
                                                                  static_cast<CFIndex>(encodedPath.size()),
                                                                  false),
                           &CFRelease);
    if (!url) {
        return {};
    }

    CfHandle<CGPDFDocumentRef> document(CGPDFDocumentCreateWithURL(url.get()), &CFRelease);
    if (!document || CGPDFDocumentGetNumberOfPages(document.get()) < 1) {
        return {};
    }

    CGPDFPageRef page = CGPDFDocumentGetPage(document.get(), 1);
    if (!page) {
        return {};
    }

    const CGRect pageBox = CGPDFPageGetBoxRect(page, kCGPDFCropBox);
    const int rotation = ((CGPDFPageGetRotationAngle(page) % 360) + 360) % 360;
    if (!isFinitePositiveRect(pageBox) || rotation % 90 != 0) {
        return {};
    }

    const QSize target = requestedSize.boundedTo(QSize(1024, 1024));
    const bool quarterTurn = rotation == 90 || rotation == 270;
    const double pageWidth = quarterTurn ? pageBox.size.height : pageBox.size.width;
    const double pageHeight = quarterTurn ? pageBox.size.width : pageBox.size.height;
    const double scale = std::min(target.width() / pageWidth, target.height() / pageHeight);
    if (!std::isfinite(scale) || scale <= 0) {
        return {};
    }

    const int width = std::clamp(static_cast<int>(std::floor(pageWidth * scale)), 1, target.width());
    const int height = std::clamp(static_cast<int>(std::floor(pageHeight * scale)), 1, target.height());
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        return {};
    }
    image.fill(Qt::white);

    CfHandle<CGColorSpaceRef> colorSpace(CGColorSpaceCreateDeviceRGB(), &CFRelease);
    if (!colorSpace) {
        return {};
    }
    CfHandle<CGContextRef> context(CGBitmapContextCreate(image.bits(),
                                                        static_cast<size_t>(width),
                                                        static_cast<size_t>(height),
                                                        8,
                                                        static_cast<size_t>(image.bytesPerLine()),
                                                        colorSpace.get(),
                                                        kCGBitmapByteOrder32Host | kCGImageAlphaPremultipliedFirst),
                                  &CFRelease);
    if (!context) {
        return {};
    }

    const CGRect destination = CGRectMake(0, 0, pageWidth, pageHeight);
    const CGAffineTransform transform = CGPDFPageGetDrawingTransform(page, kCGPDFCropBox, destination, 0, true);
    CGContextSetInterpolationQuality(context.get(), kCGInterpolationHigh);
    CGContextScaleCTM(context.get(), scale, scale);
    CGContextConcatCTM(context.get(), transform);
    CGContextDrawPDFPage(context.get(), page);
    CGContextFlush(context.get());
    return image;
}
