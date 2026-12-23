// SPDX-License-Identifier: GPL-2.0-or-later
#include "macheif.h"

#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QScopeGuard>
#include <QUuid>

#include <exiv2/exiv2.hpp>

#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <cerrno>
#include <exception>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
// ImageIO reports the HEIF container transform. For an EXIF-only rotation it
// reports 1 even when the original TIFF tag is 6. Never apply both rotations.
int orientation(const QByteArray &data, NSDictionary *properties)
{
    const int native = [properties[(__bridge NSString *)kCGImagePropertyOrientation] intValue];
    if (native >= 2 && native <= 8) {
        return native;
    }
    try {
        auto image = Exiv2::ImageFactory::open(reinterpret_cast<const Exiv2::byte *>(data.constData()), data.size());
        if (!image) {
            return 1;
        }
        image->readMetadata();
        const auto &tags = image->exifData();
        const auto it = tags.findKey(Exiv2::ExifKey("Exif.Image.Orientation"));
        if (it != tags.end() && it->count() == 1 && it->typeId() == Exiv2::unsignedShort) {
            const int value = it->toUint32();
            if (value >= 2 && value <= 8) {
                return value;
            }
        }
    } catch (const std::exception &) {
        // Both Exiv2::Error and checked arithmetic/range errors can occur in
        // camera metadata. Keep the native orientation and continue the batch.
    }
    return 1;
}

NSData *encode(const QByteArray &data)
{
    NSData *input = [NSData dataWithBytesNoCopy:const_cast<char *>(data.constData()) length:data.size() freeWhenDone:NO];
    CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)input, nullptr);
    if (!source) {
        return nil;
    }
    const auto releaseSource = qScopeGuard([source] { CFRelease(source); });
    NSString *type = (__bridge NSString *)CGImageSourceGetType(source);
    if (![type isEqualToString:@"public.heic"] && ![type isEqualToString:@"public.heif"]) {
        return nil;
    }
    const size_t index = CGImageSourceGetPrimaryImageIndex(source);
    NSDictionary *properties = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, index, nullptr));
    const size_t width = [properties[(__bridge NSString *)kCGImagePropertyPixelWidth] unsignedIntegerValue];
    const size_t height = [properties[(__bridge NSString *)kCGImagePropertyPixelHeight] unsignedIntegerValue];
    if (!width || !height || width > 65535 || height > 65535 || width * height > 128'000'000) {
        return nil;
    }

    // Render only the primary image into a fresh 8-bit sRGB buffer. Avoid
    // raising Qt's global image allocation limit for high-resolution 10-bit HIF.
    NSDictionary *decode = @{(__bridge NSString *)kCGImageSourceShouldCacheImmediately: @YES};
    CGImageRef image = CGImageSourceCreateImageAtIndex(source, index, (__bridge CFDictionaryRef)decode);
    if (!image) {
        return nil;
    }
    const auto releaseImage = qScopeGuard([image] { CGImageRelease(image); });
    if (CGImageGetWidth(image) != width || CGImageGetHeight(image) != height || CGImageSourceGetStatusAtIndex(source, index) != kCGImageStatusComplete) {
        return nil;
    }
    // With only the named system space, ImageIO can omit the JPEG ICC profile.
    const QByteArray profile = QColorSpace(QColorSpace::SRgb).iccProfile();
    NSData *icc = [NSData dataWithBytes:profile.constData() length:profile.size()];
    CGColorSpaceRef space = CGColorSpaceCreateWithICCData((__bridge CFDataRef)icc);
    if (!space) {
        return nil;
    }
    CGContextRef ctx = CGBitmapContextCreate(nullptr, width, height, 8, 0, space, kCGImageAlphaNoneSkipLast);
    CGColorSpaceRelease(space);
    if (!ctx) {
        return nil;
    }
    CGContextDrawImage(ctx, CGRectMake(0, 0, width, height), image);
    CGImageRef rgb = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    if (!rgb) {
        return nil;
    }
    const auto releaseRGB = qScopeGuard([rgb] { CGImageRelease(rgb); });

    // Build a fresh metadata dictionary. In particular, never copy GPS, maker
    // notes, the original thumbnail or arbitrary XMP into the shareable JPEG.
    NSDictionary *exif = properties[(__bridge NSString *)kCGImagePropertyExifDictionary];
    NSMutableDictionary *time = [NSMutableDictionary dictionary];
    for (NSString *key in @[(__bridge NSString *)kCGImagePropertyExifDateTimeOriginal,
                            (__bridge NSString *)kCGImagePropertyExifOffsetTimeOriginal,
                            (__bridge NSString *)kCGImagePropertyExifSubsecTimeOriginal]) {
        NSString *value = exif[key];
        if ([value isKindOfClass:[NSString class]] && value.length <= 64) {
            time[key] = value;
        }
    }
    NSDictionary *options = @{
        (__bridge NSString *)kCGImageDestinationLossyCompressionQuality: @0.95,
        (__bridge NSString *)kCGImagePropertyOrientation: @(orientation(data, properties)),
        (__bridge NSString *)kCGImagePropertyExifDictionary: time
    };
    NSMutableData *jpeg = [NSMutableData data];
    CGImageDestinationRef output = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)jpeg, CFSTR("public.jpeg"), 1, nullptr);
    if (!output) {
        return nil;
    }
    CGImageDestinationAddImage(output, rgb, (__bridge CFDictionaryRef)options);
    const bool ok = CGImageDestinationFinalize(output);
    CFRelease(output);
    return ok ? jpeg : nil;
}

bool writeJpeg(QFile &file, NSData *jpeg)
{
    const qint64 size = jpeg.length;
    const bool complete = file.write(static_cast<const char *>(jpeg.bytes), size) == size && file.flush();
    file.close();
    return complete && file.error() == QFileDevice::NoError;
}

bool convertOne(const QString &path)
{
    // A nonblocking open and fstat avoid hanging a worker on a named pipe.
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    const auto closeInput = qScopeGuard([fd] { ::close(fd); });
    struct stat st;
    QFile input;
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 512 * 1024 * 1024 || !input.open(fd, QIODevice::ReadOnly)) {
        return false;
    }
    const auto data = input.read(st.st_size);
    if (data.size() != st.st_size) {
        return false;
    }
    NSData *jpeg = encode(data);
    if (!jpeg.length) {
        return false;
    }

    const QFileInfo info(path);
    const QDir dir = info.absoluteDir();
    // NewOnly respects the user's umask. Limit group/other access to what
    // the source allowed, without inheriting executable or special bits.
    const auto shared = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther | QFileDevice::WriteOther;
    const auto permissions = QFileDevice::ReadOwner | QFileDevice::WriteOwner | (input.permissions() & shared);
    QFile temp(dir.filePath(QStringLiteral(".dolphin-%1.tmp").arg(QUuid::createUuid().toString(QUuid::Id128))));
    if (!temp.open(QIODevice::WriteOnly | QIODevice::NewOnly, permissions)) {
        return false;
    }
    auto cleanup = qScopeGuard([&temp] { temp.remove(); });
    if (!writeJpeg(temp, jpeg)) {
        return false;
    }
    const auto from = QFile::encodeName(temp.fileName());
    bool useRename = true;
    // Publish the completed file without a check/rename race, even if another
    // batch creates a JPEG (or a dangling link) with the same name.
    for (qint64 n = 1; ; ++n) {
        const QString suffix = n == 1 ? QStringLiteral(".jpg") : QStringLiteral(" (%1).jpg").arg(n);
        const auto target = dir.filePath(info.completeBaseName() + suffix);
        if (useRename) {
            const auto encoded = QFile::encodeName(target);
            if (::renamex_np(from.constData(), encoded.constData(), RENAME_EXCL) == 0) {
                cleanup.dismiss();
                return true;
            }
            const int error = errno;
            if (error == EEXIST) {
                continue;
            }
            if (error != ENOTSUP && error != EINVAL) {
                return false;
            }
            // Camera cards formatted as exFAT do not support RENAME_EXCL.
            // Release the staging space, then create only a brand-new file.
            if (!temp.remove()) {
                return false;
            }
            cleanup.dismiss();
            useRename = false;
        }
        QFile output(target);
        if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly, permissions)) {
            const QFileInfo collision(target);
            if (collision.exists() || collision.isSymLink()) {
                continue;
            }
            return false;
        }
        if (!writeJpeg(output, jpeg)) {
            output.remove();
            return false;
        }
        return true;
    }
}
}

bool MacHeif::supports(const QString &path)
{
    const auto suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("hif") || suffix == QLatin1String("heic") || suffix == QLatin1String("heif");
}

QStringList MacHeif::convert(const QStringList &paths)
{
    QStringList failed;
    for (const auto &path : paths) {
        // Two menu invocations can overlap. Keep only one large camera image
        // in memory and serialize Exiv2's lazy metadata initialization.
        static QMutex conversionMutex;
        QMutexLocker lock(&conversionMutex);
        @autoreleasepool {
            if (!supports(path) || !convertOne(path)) {
                failed.append(QFileInfo(path).fileName());
            }
        }
    }
    return failed;
}
