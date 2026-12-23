// SPDX-License-Identifier: GPL-2.0-or-later
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QImageWriter>
#include <QPainter>
#include <QPoint>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QUrl>

#ifdef Q_OS_MACOS
#include <CoreGraphics/CoreGraphics.h>
#include <KPluginMetaData>
#else
#include <QPdfWriter>
#endif

#include <KFileItem>
#include <KIO/PreviewJob>

#include <cstdio>
#include <cstdlib>

static bool previewFile(const QString &path,
                        const QString &mimeType,
                        const QString &pluginName,
                        const QString &fixtureDir,
                        QImage *resultImage = nullptr,
                        int exactExtent = 0,
                        int sequenceIndex = 0)
{
    const QStringList available = KIO::PreviewJob::availablePlugins();
    if (!available.contains(pluginName)) {
        std::fprintf(stderr, "FAIL: %s is not in KIO::PreviewJob::availablePlugins()\n", pluginName.toLocal8Bit().constData());
        return false;
    }
    const QStringList defaults = KIO::PreviewJob::defaultPlugins();
    if (!defaults.contains(pluginName)) {
        if (pluginName == QLatin1String("textthumbnail")) {
            std::printf("INFO: upstream KIO excludes textthumbnail by default; explicitly enabling it for this test\n");
        } else {
            std::fprintf(stderr, "FAIL: %s is not in KIO::PreviewJob::defaultPlugins()\n", pluginName.toLocal8Bit().constData());
            return false;
        }
    }

    // Folder previews delegate to the creator for each child (PNG here).
    // Match the app's enabled creators for that case, but isolate direct image tests.
    const QStringList enabled = pluginName == QLatin1String("directorythumbnail") ? defaults : QStringList{pluginName};
    const QUrl url = QUrl::fromLocalFile(path);
    const KFileItem item = mimeType.isEmpty() ? KFileItem(url, KFileItem::SkipMimeTypeFromContent) : KFileItem(url, mimeType);
    const QString fileName = item.name();
    const int extent = exactExtent > 0 ? exactExtent : 256;
    KIO::PreviewJob job(KFileItemList{item}, QSize(extent, extent), &enabled);
    job.setDevicePixelRatio(1.0);
    job.setIgnoreMaximumSize(true);
    job.setSequenceIndex(sequenceIndex);

    QImage preview;
    QObject::connect(&job, &KIO::PreviewJob::generated, &job, [&preview](const KFileItem &, const QImage &image) {
        preview = image;
    });
    QObject::connect(&job, &KIO::PreviewJob::failed, &job, [&job, pluginName](const KFileItem &) {
        std::fprintf(stderr, "FAIL: KIO::PreviewJob could not preview with %s: %s\n",
                     pluginName.toLocal8Bit().constData(), job.errorString().toLocal8Bit().constData());
    });

    if (!job.exec() || preview.isNull()) {
        std::fprintf(stderr,
                     "FAIL: no %s preview generated for %s (%s)\n",
                     pluginName.toLocal8Bit().constData(),
                     fileName.toLocal8Bit().constData(),
                     item.mimetype().toLocal8Bit().constData());
        return false;
    }
    if (exactExtent > 0 && qMax(preview.width(), preview.height()) != exactExtent) {
        std::fprintf(stderr,
                     "FAIL: %s preview was %dx%d, expected a %d px longest edge\n",
                     fileName.toLocal8Bit().constData(),
                     preview.width(),
                     preview.height(),
                     extent);
        return false;
    }
    if (sequenceIndex > 0 && (!job.handlesSequences() || job.sequenceIndexWraparoundPoint() <= sequenceIndex)) {
        std::fprintf(stderr, "FAIL: %s did not return a valid thumbnail sequence\n", fileName.toLocal8Bit().constData());
        return false;
    }

    const QString resultPath = QDir(fixtureDir).filePath(fileName + QStringLiteral(".preview.png"));
    if (!preview.save(resultPath, "PNG")) {
        std::fprintf(stderr, "FAIL: could not save result from %s\n", pluginName.toLocal8Bit().constData());
        return false;
    }
    if (resultImage) {
        *resultImage = preview;
    }
    std::printf("PASS: %s produced %dx%d preview for %s (%s)\n",
                pluginName.toLocal8Bit().constData(),
                preview.width(),
                preview.height(),
                fileName.toLocal8Bit().constData(),
                item.mimetype().toLocal8Bit().constData());
    return true;
}

static QString makePdf(const QString &path)
{
#ifdef Q_OS_MACOS
    const QByteArray encodedPath = QFile::encodeName(path);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
                                                           reinterpret_cast<const UInt8 *>(encodedPath.constData()),
                                                           static_cast<CFIndex>(encodedPath.size()),
                                                           false);
    if (!url) {
        return {};
    }
    const CGRect page = CGRectMake(0, 0, 200, 100);
    CGContextRef context = CGPDFContextCreateWithURL(url, &page, nullptr);
    CFRelease(url);
    if (!context) {
        return {};
    }
    int rotation = 90;
    CFNumberRef rotationNumber = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &rotation);
    const void *keys[] = {CFSTR("Rotate")};
    const void *values[] = {rotationNumber};
    CFDictionaryRef pageInfo = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1,
                                                  &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CGPDFContextBeginPage(context, pageInfo);
    CFRelease(pageInfo);
    CFRelease(rotationNumber);
    CGContextSetRGBFillColor(context, 1.0, 0.0, 0.0, 1.0);
    CGContextFillRect(context, CGRectMake(0, 0, 100, 50));
    CGContextSetRGBFillColor(context, 0.0, 1.0, 0.0, 1.0);
    CGContextFillRect(context, CGRectMake(0, 50, 100, 50));
    CGContextSetRGBFillColor(context, 0.0, 0.0, 1.0, 1.0);
    CGContextFillRect(context, CGRectMake(100, 0, 100, 50));
    CGContextSetRGBFillColor(context, 1.0, 1.0, 0.0, 1.0);
    CGContextFillRect(context, CGRectMake(100, 50, 100, 50));
    CGPDFContextEndPage(context);
    CGPDFContextClose(context);
    CFRelease(context);
    return path;
#else
    QPdfWriter writer(path);
    writer.setResolution(72);
    QPainter painter(&writer);
    if (!painter.isActive()) {
        return {};
    }
    painter.setFont(QFont(QStringLiteral("Arial"), 18));
    painter.drawText(QRect(40, 40, 500, 100), Qt::AlignLeft, QStringLiteral("PDF thumbnail smoke fixture"));
    painter.end();
    return path;
#endif
}

#ifdef Q_OS_MACOS
static bool verifyPdfPreviewPixels(const QImage &image)
{
    if (image.size() != QSize(128, 256)) {
        std::fprintf(stderr, "FAIL: rotated PDF preview size was %dx%d, expected 128x256\n", image.width(), image.height());
        return false;
    }
    const struct {
        QPoint point;
        QColor expected;
        const char *name;
    } checks[] = {
        {QPoint(1, 1), Qt::red, "top-left scale/rotation"},
        {QPoint(image.width() / 4, image.height() / 4), Qt::red, "top-left"},
        {QPoint(image.width() * 3 / 4, image.height() / 4), Qt::green, "top-right"},
        {QPoint(image.width() / 4, image.height() * 3 / 4), Qt::blue, "bottom-left"},
        {QPoint(image.width() * 3 / 4, image.height() * 3 / 4), Qt::yellow, "bottom-right"},
    };
    for (const auto &check : checks) {
        const QColor actual = image.pixelColor(check.point);
        if (std::abs(actual.red() - check.expected.red()) > 8
            || std::abs(actual.green() - check.expected.green()) > 8
            || std::abs(actual.blue() - check.expected.blue()) > 8) {
            std::fprintf(stderr, "FAIL: PDF %s pixel had rgb(%d,%d,%d)\n", check.name, actual.red(), actual.green(), actual.blue());
            return false;
        }
    }
    std::puts("PASS: pdfthumbnail color, rotation, and scale assertions");
    return true;
}

static bool verifyMacVideoPreview(const QString &path, const QString &fixtureDir)
{
    const QString pluginId = QStringLiteral("ffmpegthumbs");
    const auto plugin = KPluginMetaData::findPluginById(QStringLiteral("kf6/thumbcreator"), pluginId);
    if (plugin.rawData().value(QStringLiteral("KPlugin")).toObject().value(QStringLiteral("Name")).toString() != QStringLiteral("Video files (AVFoundation)")) {
        std::fprintf(stderr, "FAIL: the AVFoundation thumbnail plugin was not selected (%s)\n", qPrintable(plugin.fileName()));
        return false;
    }

    const QString mime = QStringLiteral("video/mp4");
    QImage first;
    QImage middle;
    if (!previewFile(path, mime, pluginId, fixtureDir, &first, 64) || !previewFile(path, mime, pluginId, fixtureDir, &middle, 64, 6)) {
        return false;
    }
    if (first.size() != QSize(64, 48) || middle.size() != first.size() || first == middle) {
        std::fprintf(stderr, "FAIL: expected two distinct 64x48 video frames\n");
        return false;
    }
    std::puts("PASS: AVFoundation video scale, aspect ratio and hover sequence");
    return true;
}
#endif

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    if (argc != 1) {
        std::fprintf(stderr, "thumbnail_preview_smoke takes no arguments\n");
        return 2;
    }

    QTemporaryDir fixture(QDir(QDir::tempPath()).filePath(QStringLiteral("dolphin-thumbnail-smoke-XXXXXX")));
    if (!fixture.isValid()) {
        std::fprintf(stderr, "could not create temporary fixture directory\n");
        return 2;
    }
    const QString dir = fixture.path();

    // Reuse the repository's logo as the source material instead of drawing a made-up image.
    const QImage sample(QStringLiteral(":/testassets/logo.png"));
    const QString imagePath = QDir(dir).filePath(QStringLiteral("sample.png"));
    if (sample.isNull() || !sample.save(imagePath, "PNG")) {
        std::fprintf(stderr, "embedded repository logo could not be loaded\n");
        return 2;
    }

    const QString webpPath = QDir(dir).filePath(QStringLiteral("sample.webp"));
    QImageWriter webpWriter(webpPath, "webp");
    webpWriter.setQuality(86);
    if (!webpWriter.write(sample)) {
        std::fprintf(stderr, "could not create WebP fixture with the installed Qt image plugin\n");
        return 2;
    }
    const QString heicPath = QDir(dir).filePath(QStringLiteral("sample.heic"));
    QImageWriter heicWriter(heicPath, "heic");
    heicWriter.setQuality(68);
    if (!heicWriter.write(sample)) {
        std::fprintf(stderr, "could not create HEIC fixture with the installed KImageFormats plugin\n");
        return 2;
    }
#ifdef Q_OS_WIN
    const QString jpegPath = QDir(dir).filePath(QStringLiteral("sample.jpg"));
    const QString hifPath = QDir(dir).filePath(QStringLiteral("sample.hif"));
    if (!sample.save(jpegPath, "JPEG") || !QFile::copy(heicPath, hifPath)) {
        std::fprintf(stderr, "could not create JPEG or HIF fixture\n");
        return 2;
    }
#endif

    const QString folderPath = QDir(dir).filePath(QStringLiteral("folder"));
    if (!QDir().mkpath(folderPath) || !QFile::copy(imagePath, QDir(folderPath).filePath(QStringLiteral("sample.png")))) {
        std::fprintf(stderr, "could not create the directory-preview fixture\n");
        return 2;
    }

    const QString textPath = QDir(dir).filePath(QStringLiteral("sample.txt"));
    QFile text(textPath);
    if (!text.open(QIODevice::WriteOnly) || text.write("Text thumbnail test data\nKIO and syntax highlighting\n") < 0) {
        std::fprintf(stderr, "could not create text fixture\n");
        return 2;
    }
    text.close();

    const QString pdfPath = makePdf(QDir(dir).filePath(QStringLiteral("確認 #100% 🚀.pdf")));
    if (pdfPath.isEmpty()) {
        std::fprintf(stderr, "could not create PDF fixture with QPdfWriter\n");
        return 2;
    }

#ifdef Q_OS_MACOS
    const QString videoPath = QDir(dir).filePath(QStringLiteral("確認 #100% 🚀.mp4"));
#else
    const QString videoPath = QDir(dir).filePath(QStringLiteral("sample.mp4"));
#endif
#ifdef DOLPHIN_MAC_VIDEO_FIXTURE
    QFile embeddedVideo(QStringLiteral(DOLPHIN_MAC_VIDEO_FIXTURE));
#else
    QFile embeddedVideo(QStringLiteral(":/testassets/thumbnail-smoke.mp4"));
#endif
    QFile videoFixture(videoPath);
    if (!embeddedVideo.open(QIODevice::ReadOnly) || !videoFixture.open(QIODevice::WriteOnly)
        || videoFixture.write(embeddedVideo.readAll()) < 1) {
        std::fprintf(stderr, "could not materialize the embedded video smoke fixture\n");
        return 2;
    }
    videoFixture.close();

    bool success = previewFile(imagePath, QStringLiteral("image/png"), QStringLiteral("imagethumbnail"), dir);
    success = previewFile(webpPath, QStringLiteral("image/webp"), QStringLiteral("imagethumbnail"), dir) && success;
#ifdef Q_OS_WIN
    // Exercise KFileItem's filename-based MIME detection without a content sniff.
    for (const QString &path : {jpegPath, heicPath, hifPath}) {
        success = previewFile(path, {}, QStringLiteral("imagethumbnail"), dir, nullptr, 22) && success;
    }
#else
    success = previewFile(heicPath, QStringLiteral("image/heif"), QStringLiteral("imagethumbnail"), dir) && success;
#endif
    success = previewFile(folderPath, QStringLiteral("inode/directory"), QStringLiteral("directorythumbnail"), dir) && success;
    success = previewFile(textPath, QStringLiteral("text/plain"), QStringLiteral("textthumbnail"), dir) && success;
    QImage pdfPreview;
    success = previewFile(pdfPath, QStringLiteral("application/pdf"), QStringLiteral("pdfthumbnail"), dir, &pdfPreview) && success;
#ifdef Q_OS_MACOS
    success = verifyPdfPreviewPixels(pdfPreview) && success;
#endif
#ifdef Q_OS_MACOS
    success = verifyMacVideoPreview(videoPath, dir) && success;
#else
    success = previewFile(videoPath, QStringLiteral("video/mp4"), QStringLiteral("videothumbnail"), dir) && success;
#endif
    return success ? 0 : 1;
}
