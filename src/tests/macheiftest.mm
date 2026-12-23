// SPDX-License-Identifier: GPL-2.0-or-later

#include "macos/macheif.h"

#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <sys/stat.h>

class MacHeifTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void batch();
    void accessPermissions();
    void existingLinkAndInvalidInputs();
    void highResolution();
    void metadata_data();
    void metadata();
};

static QByteArray contents(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void MacHeifTest::batch()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto fixture = QFINDTESTDATA("data/exif-orientation.hif");
    const auto original = contents(fixture);
    QVERIFY(!original.isEmpty());

    const auto stem = dir.filePath(QStringLiteral("写真.1 % & #"));
    const QString hif = stem + QStringLiteral(".HIF");
    const QString heif = stem + QStringLiteral(".hEiF");
    const QString existing = stem + QStringLiteral(".jpg");
    const auto broken = dir.filePath(QStringLiteral("broken.heic"));
    QVERIFY(QFile::copy(fixture, hif));
    QVERIFY(QFile::copy(fixture, heif));
    for (const auto &path : {existing, broken}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QCOMPARE(file.write("keep"), 4);
    }
    QVERIFY(MacHeif::supports(hif));
    QVERIFY(MacHeif::supports(heif));
    QVERIFY(MacHeif::supports(broken));
    QVERIFY(!MacHeif::supports(existing));
    QCOMPARE(MacHeif::convert({hif, broken, heif}), QStringList{QStringLiteral("broken.heic")});
    QCOMPARE(contents(hif), original);
    QCOMPARE(contents(heif), original);
    QCOMPARE(contents(existing), QByteArray("keep"));
    QCOMPARE(contents(broken), QByteArray("keep"));
    QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("broken.jpg"))));

    for (const auto n : {2, 3}) {
        QImageReader reader(stem + QStringLiteral(" (%1).jpg").arg(n));
        QCOMPARE(reader.format(), QByteArray("jpeg"));
        QVERIFY(!reader.read().isNull());
    }
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 6);
}

void MacHeifTest::accessPermissions()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // Compare against a normal new file under the test process's real umask.
    QFile ordinary(dir.filePath(QStringLiteral("ordinary")));
    QVERIFY(ordinary.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    struct stat normal;
    QVERIFY(::fstat(ordinary.handle(), &normal) == 0);
    for (const int mode : {0644, 0600, 0777}) {
        const auto name = dir.filePath(QString::number(mode));
        const auto source = name + QStringLiteral(".HIF");
        QVERIFY(QFile::copy(QFINDTESTDATA("data/exif-orientation.hif"), source));
        QVERIFY(::chmod(QFile::encodeName(source).constData(), mode) == 0);
        QVERIFY(MacHeif::convert({source}).isEmpty());
        struct stat output;
        QVERIFY(::stat(QFile::encodeName(name + QStringLiteral(".jpg")).constData(), &output) == 0);
        QCOMPARE(output.st_mode & 0777, mode & normal.st_mode & 0666);
    }
}

void MacHeifTest::existingLinkAndInvalidInputs()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString input = dir.filePath(QStringLiteral("photo.HIF"));
    const QString link = dir.filePath(QStringLiteral("photo.jpg"));
    const QString missing = dir.filePath(QStringLiteral("missing.heic"));
    const QString renamed = dir.filePath(QStringLiteral("renamed.heif"));
    const QString pipe = dir.filePath(QStringLiteral("pipe.HIF"));
    QVERIFY(QFile::copy(QFINDTESTDATA("data/exif-orientation.hif"), input));
    QVERIFY(QFile::link(missing, link));
    QVERIFY(::mkfifo(QFile::encodeName(pipe).constData(), 0600) == 0);
    QImage png(4, 4, QImage::Format_RGB32);
    png.fill(Qt::red);
    QVERIFY(png.save(renamed, "PNG"));

    const QStringList expected{QStringLiteral("missing.heic"), QStringLiteral("renamed.heif"), QStringLiteral("pipe.HIF")};
    QCOMPARE(MacHeif::convert({missing, renamed, pipe, input}), expected);
    QCOMPARE(QFile::symLinkTarget(link), missing);
    QVERIFY(!QFile::exists(missing));
    QVERIFY(QFile::exists(dir.filePath(QStringLiteral("photo (2).jpg"))));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden | QDir::System).size(), 5);
}

void MacHeifTest::highResolution()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto input = dir.filePath(QStringLiteral("45MP.HIF"));
    QVERIFY(QFile::copy(QFINDTESTDATA("data/45mp-10bit.hif"), input));
    const int previousLimit = QImageReader::allocationLimit();
    QVERIFY(MacHeif::convert({input}).isEmpty());
    QCOMPARE(QImageReader::allocationLimit(), previousLimit);

    QImageReader reader(dir.filePath(QStringLiteral("45MP.jpg")));
    QCOMPARE(reader.format(), QByteArray("jpeg"));
    QCOMPARE(reader.size(), QSize(8192, 5464));
    reader.setScaledSize(QSize(1024, 683));
    const auto sample = reader.read();
    QVERIFY(!sample.isNull());
    const auto color = sample.pixelColor(512, 341);
    QVERIFY2(qAbs(color.red() - 214) < 10 && qAbs(color.green() - 110) < 10 && qAbs(color.blue() - 80) < 10, qPrintable(color.name()));
}

void MacHeifTest::metadata_data()
{
    QTest::addColumn<QString>("fixture");
    QTest::newRow("exif only") << QFINDTESTDATA("data/exif-orientation.hif");
    QTest::newRow("container rotation and exif") << QFINDTESTDATA("data/container-rotation.heic");
}

void MacHeifTest::metadata()
{
    QFETCH(QString, fixture);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QFileInfo info(fixture);
    const auto input = dir.filePath(info.fileName());
    const auto output = dir.filePath(info.completeBaseName() + QStringLiteral(".jpg"));
    QVERIFY(QFile::copy(fixture, input));
    QVERIFY(MacHeif::convert({input}).isEmpty());

    QImageReader reader(output);
    reader.setAutoTransform(true);
    const auto image = reader.read();
    QCOMPARE(image.size(), QSize(48, 80));
    QVERIFY(image.pixelColor(20, 10).green() > image.pixelColor(20, 70).green());
    QVERIFY(image.colorSpace().isValid());
    QCOMPARE(image.colorSpace().primaries(), QColorSpace::Primaries::SRgb);
    QCOMPARE(image.colorSpace().transferFunction(), QColorSpace::TransferFunction::SRgb);

    const auto url = QUrl::fromLocalFile(output).toCFURL();
    QVERIFY(url);
    const auto source = CGImageSourceCreateWithURL(url, nullptr);
    CFRelease(url);
    QVERIFY(source);
    NSDictionary *properties = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr));
    CFRelease(source);
    QVERIFY(properties);
    NSDictionary *exif = properties[(__bridge NSString *)kCGImagePropertyExifDictionary];
    QVERIFY(exif);
    QCOMPARE(QString::fromNSString(exif[(__bridge NSString *)kCGImagePropertyExifDateTimeOriginal]), QStringLiteral("2026:12:19 13:14:15"));
    QCOMPARE(QString::fromNSString(exif[(__bridge NSString *)kCGImagePropertyExifOffsetTimeOriginal]), QStringLiteral("+09:00"));
    QCOMPARE(QString::fromNSString(exif[(__bridge NSString *)kCGImagePropertyExifSubsecTimeOriginal]), QStringLiteral("123"));
    QVERIFY(!properties[(__bridge NSString *)kCGImagePropertyGPSDictionary]);
    const auto jpeg = contents(output);
    QVERIFY(!jpeg.contains("Private"));
    QVERIFY(!jpeg.contains("Latitude"));
}

QTEST_GUILESS_MAIN(MacHeifTest)
#include "macheiftest.moc"
