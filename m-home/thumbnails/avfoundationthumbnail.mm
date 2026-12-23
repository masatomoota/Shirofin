// SPDX-License-Identifier: GPL-2.0-or-later
#import <AVFoundation/AVFoundation.h>

#include <KIO/ThumbnailCreator>
#include <KPluginFactory>

#include <QColorSpace>
#include <QFile>
#include <QImage>

#include <cmath>
#include <memory>
#include <sys/stat.h>

namespace
{
constexpr int maximumExtent = 1024;
constexpr int sequenceLength = 12;
constexpr int timeoutSeconds = 5;

QImage toImage(CGImageRef frame, const QSize &bounds)
{
    const auto width = CGImageGetWidth(frame);
    const auto height = CGImageGetHeight(frame);
    if (width > static_cast<size_t>(bounds.width()) || height > static_cast<size_t>(bounds.height())) {
        return {};
    }

    QImage image(static_cast<int>(width), static_cast<int>(height), QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        return {};
    }

    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!colorSpace) {
        return {};
    }
    CGContextRef context = CGBitmapContextCreate(image.bits(),
                                                  width,
                                                  height,
                                                  8,
                                                  static_cast<size_t>(image.bytesPerLine()),
                                                  colorSpace,
                                                  kCGBitmapByteOrder32Host | kCGImageAlphaPremultipliedFirst);
    CGColorSpaceRelease(colorSpace);
    if (!context) {
        return {};
    }

    CGContextSetBlendMode(context, kCGBlendModeCopy);
    CGContextDrawImage(context, CGRectMake(0, 0, width, height), frame);
    CGContextRelease(context);
    image.setColorSpace(QColorSpace::SRgb);
    return image;
}

KIO::ThumbnailResult generatePreview(AVURLAsset *asset, QSize bounds, double index)
{
    const auto deadline = dispatch_time(DISPATCH_TIME_NOW, timeoutSeconds * NSEC_PER_SEC);
    const auto durationReady = dispatch_semaphore_create(0);
    [asset loadValuesAsynchronouslyForKeys:@[@"duration"] completionHandler:^{
        dispatch_semaphore_signal(durationReady);
    }];
    if (dispatch_semaphore_wait(durationReady, deadline) != 0) {
        [asset cancelLoading];
        return KIO::ThumbnailResult::fail();
    }
    if ([asset statusOfValueForKey:@"duration" error:nullptr] != AVKeyValueStatusLoaded) {
        return KIO::ThumbnailResult::fail();
    }
    const double duration = CMTimeGetSeconds(asset.duration);
    if (!std::isfinite(duration) || duration <= 0) {
        return KIO::ThumbnailResult::fail();
    }

    AVAssetImageGenerator *generator = [AVAssetImageGenerator assetImageGeneratorWithAsset:asset];
    generator.appliesPreferredTrackTransform = YES;
    generator.maximumSize = CGSizeMake(bounds.width(), bounds.height());
    const double phase = std::fmod(index, sequenceLength) / sequenceLength;
    const CMTime time = CMTimeMakeWithSeconds(duration * phase, 600);
    const auto frameReady = dispatch_semaphore_create(0);
    // The block can still run after cancellation, so its result must outlive this call.
    const auto image = std::make_shared<QImage>();
    [generator generateCGImageAsynchronouslyForTime:time completionHandler:^(CGImageRef frame, CMTime, NSError *) {
        if (frame) {
            *image = toImage(frame, bounds);
        }
        dispatch_semaphore_signal(frameReady);
    }];
    if (dispatch_semaphore_wait(frameReady, deadline) != 0) {
        [generator cancelAllCGImageGeneration];
        return KIO::ThumbnailResult::fail();
    }
    if (image->isNull()) {
        return KIO::ThumbnailResult::fail();
    }

    auto result = KIO::ThumbnailResult::pass(*image);
    result.setSequenceIndexWraparoundPoint(sequenceLength);
    return result;
}
}

class AVFoundationThumbnailCreator : public KIO::ThumbnailCreator
{
    Q_OBJECT
public:
    using KIO::ThumbnailCreator::ThumbnailCreator;

    KIO::ThumbnailResult create(const KIO::ThumbnailRequest &request) override
    {
        const QUrl url = request.url();
        const QSize size = request.targetSize();
        const double index = request.sequenceIndex();
        if (!url.isLocalFile() || !url.host().isEmpty() || size.isEmpty() || !std::isfinite(index) || index < 0) {
            return KIO::ThumbnailResult::fail();
        }

        const QByteArray path = QFile::encodeName(url.toLocalFile());
        struct stat info {};
        if (path.contains('\0') || ::stat(path.constData(), &info) != 0 || !S_ISREG(info.st_mode) || (info.st_flags & SF_DATALESS)) {
            return KIO::ThumbnailResult::fail();
        }

        @autoreleasepool {
            // QuickTime reference movies can point outside the selected file.
            AVURLAsset *asset = [AVURLAsset URLAssetWithURL:url.toNSURL()
                                                   options:@{AVURLAssetReferenceRestrictionsKey : @(AVAssetReferenceRestrictionForbidAll)}];
            return generatePreview(asset, size.boundedTo(QSize(maximumExtent, maximumExtent)), index);
        }
    }
};

K_PLUGIN_CLASS_WITH_JSON(AVFoundationThumbnailCreator, "avfoundationthumbnail.json")

#include "avfoundationthumbnail.moc"
