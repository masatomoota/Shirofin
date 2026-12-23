// SPDX-License-Identifier: GPL-2.0-or-later

#include "windows/windowsheif.h"

#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QTemporaryDir>
#include <QTest>

#include <libexif/exif-data.h>

#include <memory>

class WindowsHeifTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void batch();
    void highResolution();
    void metadata_data();
    void metadata();
};

static QByteArray contents(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void WindowsHeifTest::batch()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString base = dir.filePath(QStringLiteral("写真.1 % & #"));
    const QString hif = base + QStringLiteral(".HIF");
    const QString heif = base + QStringLiteral(".hEiF");
    const QString broken = dir.filePath(QStringLiteral("broken.hif"));
    const QString existing = base + QStringLiteral(".jpg");
    const QString fixture = QFINDTESTDATA("data/exif-orientation.hif");
    QVERIFY(QFile::copy(fixture, hif));
    QVERIFY(QFile::copy(fixture, heif));
    for (const QString &path : {broken, existing}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        QCOMPARE(file.write("keep"), 4);
    }
    QCOMPARE(WindowsHeif::convert({hif, broken, heif}), QStringList{QStringLiteral("broken.hif")});
    QCOMPARE(contents(hif), contents(fixture));
    QCOMPARE(contents(heif), contents(fixture));
    QCOMPARE(contents(existing), QByteArray("keep"));
    QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("broken.jpg"))));
    for (const auto n : {2, 3}) {
        QImageReader jpeg(base + QStringLiteral(" (%1).jpg").arg(n));
        QCOMPARE(jpeg.format(), QByteArray("jpeg"));
        QVERIFY(!jpeg.read().isNull());
    }
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 6);
}

void WindowsHeifTest::highResolution()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto hif = dir.filePath(QStringLiteral("45MP.HIF"));
    QVERIFY(QFile::copy(QFINDTESTDATA("data/45mp-10bit.hif"), hif));
    const int limit = QImageReader::allocationLimit();
    QVERIFY(WindowsHeif::convert({hif}).isEmpty());
    QCOMPARE(QImageReader::allocationLimit(), limit);
    QImageReader reader(dir.filePath(QStringLiteral("45MP.jpg")));
    QCOMPARE(reader.size(), QSize(8192, 5464));
    reader.setScaledSize(QSize(1024, 683));
    const auto sample = reader.read();
    QVERIFY(!sample.isNull());
    const auto color = sample.pixelColor(512, 341);
    QVERIFY(qAbs(color.red() - 214) < 5 && qAbs(color.green() - 110) < 5 && qAbs(color.blue() - 80) < 5);
}

void WindowsHeifTest::metadata_data()
{
    // Two synthetic 80x48 colour bars, both tagged Orientation=6, but only
    // the second has an additional container transform. Neither is a photo.
    QTest::addColumn<QString>("fixture");
    QTest::newRow("exif only") << QFINDTESTDATA("data/exif-orientation.hif");
    QTest::newRow("irot and exif") << QFINDTESTDATA("data/container-rotation.heic");
}

void WindowsHeifTest::metadata()
{
    QFETCH(QString, fixture);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QFileInfo(fixture).fileName());
    QVERIFY(QFile::copy(fixture, path));
    QVERIFY(WindowsHeif::convert({path}).isEmpty());
    const QString target = dir.filePath(QFileInfo(path).completeBaseName() + QStringLiteral(".jpg"));
    QImageReader reader(target);
    reader.setAutoTransform(true);
    const QImage image = reader.read();
    QCOMPARE(image.size(), QSize(48, 80));
    QVERIFY(image.pixelColor(20, 10).green() > image.pixelColor(20, 70).green());
    QCOMPARE(image.colorSpace(), QColorSpace(QColorSpace::SRgb));

    const QByteArray bytes = contents(target);
    const std::unique_ptr<ExifData, decltype(&exif_data_unref)> meta(
        exif_data_new_from_data(reinterpret_cast<const unsigned char *>(bytes.constData()), bytes.size()), exif_data_unref);
    QVERIFY(meta);
    const auto tag = [&](ExifTag key) {
        const auto *entry = exif_content_get_entry(meta->ifd[EXIF_IFD_EXIF], key);
        return entry ? QByteArray(reinterpret_cast<const char *>(entry->data), entry->size) : QByteArray();
    };
    QCOMPARE(tag(EXIF_TAG_DATE_TIME_ORIGINAL), QByteArray("2026:12:19 13:14:15\0", 20));
    QCOMPARE(tag(EXIF_TAG_OFFSET_TIME_ORIGINAL), QByteArray("+09:00\0", 7));
    QCOMPARE(tag(EXIF_TAG_SUB_SEC_TIME_ORIGINAL), QByteArray("123\0", 4));
    QCOMPARE(meta->ifd[EXIF_IFD_GPS]->count, 0u);
    QVERIFY(!bytes.contains("Private"));
    QVERIFY(!bytes.contains("Latitude"));
}

QTEST_GUILESS_MAIN(WindowsHeifTest)
#include "windowsheiftest.moc"
