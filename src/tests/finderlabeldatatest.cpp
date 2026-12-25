/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "../kitemviews/private/finderlabeldata.h"

#include "../kitemviews/private/finderlabelbatch.h"

#include <QElapsedTimer>
#include <QSemaphore>
#include <QTest>

class FinderLabelDataTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void stalledBatch();
    void cancelledBatch();
    void finderInfo_data();
    void finderInfo();
    void malformedFinderInfoReturnsZero();
    void xmlTags();
    void malformedXmlReturnsZero();
    void binaryTags();
    void malformedBinaryReturnsZero();
};

void FinderLabelDataTest::stalledBatch()
{
    using namespace FinderLabelReader;
    const QUrl source(QStringLiteral("file:///delayed/"));
    const auto gate = std::make_shared<QSemaphore>();
    QObject view;
    QList<int> colors;
    int calls = 0;
    int delay = 0;
    int ticks = 0;
    QTimer pulse;
    connect(&pulse, &QTimer::timeout, &view, [&]() {
        ++ticks;
    });
    pulse.start(10);
    runBatch(
        &view,
        source,
        300,
        [gate](const auto &report) {
            report(6);
            gate->tryAcquire(1, 3000);
            report(4);
        },
        [&](const QList<int> &result, int wait) {
            ++calls;
            colors = result;
            delay = wait;
        });
    QTRY_COMPARE_WITH_TIMEOUT(calls, 1, 1500);
    QCOMPARE(colors, QList<int>{6});
    QCOMPARE(delay, retryAfterTimeout);
    QVERIFY(ticks > 2);

    int retry = 0;
    runBatch(
        &view,
        source,
        300,
        [](const auto &) { },
        [&](const auto &, int wait) {
            retry = wait;
        });
    QVERIFY(retry > 0);
    int other = -1;
    runBatch(
        &view,
        QUrl(QStringLiteral("file:///other/")),
        500,
        [](const auto &report) {
            report(3);
        },
        [&](const QList<int> &result, int) {
            other = result.value(0);
        });
    QTRY_COMPARE_WITH_TIMEOUT(other, 3, 1000);
    gate->release();
    QTRY_COMPARE_WITH_TIMEOUT(gate->available(), 0, 1000);
    QTest::qWait(50);
    QCOMPARE(calls, 1);
}

void FinderLabelDataTest::cancelledBatch()
{
    const auto gate = std::make_shared<QSemaphore>();
    auto view = std::make_unique<QObject>();
    auto calls = std::make_shared<int>(0);
    FinderLabelReader::runBatch(
        view.get(),
        QUrl(QStringLiteral("file:///cancelled/")),
        500,
        [gate](const auto &report) {
            gate->tryAcquire(1, 3000);
            report(2);
        },
        [calls](const auto &, int) {
            ++*calls;
        });
    QElapsedTimer timer;
    timer.start();
    view.reset();
    QVERIFY(timer.elapsed() < 500);
    gate->release();
    QTRY_COMPARE_WITH_TIMEOUT(gate->available(), 0, 1000);
    QTest::qWait(50);
    QCOMPARE(*calls, 0);
}

void FinderLabelDataTest::finderInfo_data()
{
    QTest::addColumn<int>("label");
    for (int label = 0; label <= 7; ++label) {
        QTest::newRow(qPrintable(QString::number(label))) << label;
    }
}

void FinderLabelDataTest::finderInfo()
{
    QFETCH(int, label);
    QByteArray info(32, '\0');
    info[9] = static_cast<char>(label << 1);
    QCOMPARE(FinderLabelData::fromFinderInfo(info), label);

    QByteArray afp(60, '\0');
    afp.replace(0, 4, QByteArray("AFP\0", 4));
    afp.replace(4, 4, QByteArray("\0\0\1\0", 4));
    afp[25] = static_cast<char>(label << 1);
    QCOMPARE(FinderLabelData::fromFinderInfo(afp), label);
}

void FinderLabelDataTest::malformedFinderInfoReturnsZero()
{
    QCOMPARE(FinderLabelData::fromFinderInfo(QByteArray(31, '\0')), 0);
    QCOMPARE(FinderLabelData::fromFinderInfo(QByteArray(33, '\0')), 0);
    QByteArray wrongVersion(60, '\0');
    wrongVersion.replace(0, 4, QByteArray("AFP\0", 4));
    QCOMPARE(FinderLabelData::fromFinderInfo(wrongVersion), 0);
}

void FinderLabelDataTest::xmlTags()
{
    const QByteArray xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><array>"
        "<string>Plain</string><string>Green &amp; gold\n2</string><string>Red\n6</string></array></plist>";
    QCOMPARE(FinderLabelData::fromTags(xml), 2);
    const QByteArray xmlWithBom = QByteArray("\xEF\xBB\xBF") + xml;
    QCOMPARE(FinderLabelData::fromTags(xmlWithBom), 2);
    const QByteArray unicode = "<plist><array><string>\xE3\x82\xBF\xE3\x82\xB0\n7</string></array></plist>";
    QCOMPARE(FinderLabelData::fromTags(unicode), 7);
}

void FinderLabelDataTest::malformedXmlReturnsZero()
{
    QCOMPARE(FinderLabelData::fromTags(QByteArray("<plist><array><string>Broken\n3</array></plist>")), 0);
    QCOMPARE(FinderLabelData::fromTags(QByteArray("<plist><dict/></plist>")), 0);
    QCOMPARE(FinderLabelData::fromTags(QByteArray("<plist><array><integer>4</integer></array></plist>")), 0);
}

void FinderLabelDataTest::binaryTags()
{
    // bplist with 2-byte offsets/references, an extended-length array and UTF-16BE tag text.
    const auto data = QByteArray::fromHex(
        "62706c6973743030af100300010002000355506c61696e620047000a670047007200650065006e000a0032"
        "000800110017001c000000000000020200000000000000040000000000000000000000000000002b");
    const auto red = QByteArray::fromHex("62706c6973743030a1016530ec30c330c9000a0036080a0000000000000101000000000000000200000000000000000000000000000015");
    QCOMPARE(FinderLabelData::fromTags(red), 6);
    QCOMPARE(FinderLabelData::fromTags(data), 2);
}

void FinderLabelDataTest::malformedBinaryReturnsZero()
{
    QCOMPARE(FinderLabelData::fromTags(QByteArray("bplist00")), 0);
    QByteArray truncated("bplist00", 8);
    truncated.append(QByteArray(32, '\0'));
    QCOMPARE(FinderLabelData::fromTags(truncated), 0);
}

QTEST_GUILESS_MAIN(FinderLabelDataTest)

#include "finderlabeldatatest.moc"
