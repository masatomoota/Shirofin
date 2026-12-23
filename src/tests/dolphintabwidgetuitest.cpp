/*
 * SPDX-FileCopyrightText: 2026 KDE Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dolphinmainwindow.h"
#include "dolphintabwidget.h"
#include "dolphinviewcontainer.h"

#include <KConfig>
#include <KConfigGroup>
#include <KLocalizedString>

#include <QApplication>
#include <QDir>
#include <QPalette>
#include <QScreen>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

class DolphinTabWidgetUiTest : public QObject
{
    Q_OBJECT

public:
    DolphinTabWidgetUiTest();

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();
    void restoresJapanesePathsAndFallsBackForInvalidActiveTab();
    void followsLightAndDarkApplicationPalettes();
    void usesRequestedHighDpiScale();

private:
    DolphinMainWindow *m_mainWindow = nullptr;
    DolphinTabWidget *m_tabs = nullptr;
};

DolphinTabWidgetUiTest::DolphinTabWidgetUiTest() = default;

void DolphinTabWidgetUiTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    KLocalizedString::setApplicationDomain("dolphin");
    m_mainWindow = new DolphinMainWindow();
    m_tabs = m_mainWindow->findChild<DolphinTabWidget *>("tabWidget");
    QVERIFY(m_tabs);
}

void DolphinTabWidgetUiTest::cleanupTestCase()
{
    delete m_mainWindow;
    m_tabs = nullptr;
    m_mainWindow = nullptr;
}

void DolphinTabWidgetUiTest::restoresJapanesePathsAndFallsBackForInvalidActiveTab()
{
    QTemporaryDir japaneseDir(QDir::tempPath() + QStringLiteral("/Dolphin-日本語-XXXXXX"));
    QVERIFY(japaneseDir.isValid());
    const QUrl japaneseUrl = QUrl::fromLocalFile(japaneseDir.path());
    const QUrl secondUrl = QUrl::fromLocalFile(QDir::tempPath());

    KConfig emptyConfig(QString(), KConfig::SimpleConfig);
    m_tabs->readProperties(emptyConfig.group(QStringLiteral("Empty")));
    QCOMPARE(m_tabs->count(), 0);
    m_tabs->openNewActivatedTab(japaneseUrl);
    m_tabs->openNewActivatedTab(secondUrl);
    QCOMPARE(m_tabs->count(), 2);
    QVERIFY(m_tabs->tabText(0).contains(QStringLiteral("日本語")));

    QTemporaryDir configDir;
    QVERIFY(configDir.isValid());
    KConfig config(configDir.filePath(QStringLiteral("sessionrc")), KConfig::SimpleConfig);
    KConfigGroup session = config.group(QStringLiteral("Session"));
    m_tabs->saveProperties(session);
    session.writeEntry("Active Tab Index", 42);

    m_tabs->closeTab(1);
    m_tabs->readProperties(session);

    QCOMPARE(m_tabs->count(), 2);
    QCOMPARE(m_tabs->tabPageAt(0)->primaryViewContainer()->url(), japaneseUrl);
    QVERIFY(m_tabs->tabText(0).contains(QStringLiteral("日本語")));
    QCOMPARE(m_tabs->currentIndex(), 0);

    session.writeEntry("Active Tab Index", -1);
    m_tabs->setCurrentIndex(1);
    m_tabs->readProperties(session);
    QCOMPARE(m_tabs->currentIndex(), 0);
}

void DolphinTabWidgetUiTest::followsLightAndDarkApplicationPalettes()
{
    const QPalette previousPalette = qApp->palette();
    QPalette palette = previousPalette;
    palette.setColor(QPalette::Window, QColor(250, 250, 250));
    palette.setColor(QPalette::WindowText, QColor(20, 20, 20));
    qApp->setPalette(palette);
    QTRY_COMPARE(m_tabs->palette().color(QPalette::Window), QColor(250, 250, 250));

    palette.setColor(QPalette::Window, QColor(32, 32, 32));
    palette.setColor(QPalette::WindowText, QColor(240, 240, 240));
    qApp->setPalette(palette);
    QTRY_COMPARE(m_tabs->palette().color(QPalette::Window), QColor(32, 32, 32));
    QTRY_COMPARE(m_tabs->palette().color(QPalette::WindowText), QColor(240, 240, 240));
    qApp->setPalette(previousPalette);
}

void DolphinTabWidgetUiTest::usesRequestedHighDpiScale()
{
    if (qEnvironmentVariableIsEmpty("QT_SCALE_FACTOR")) {
        QSKIP("This check runs in the high-DPI test invocation.");
    }
    QVERIFY(qApp->primaryScreen());
    QVERIFY(qApp->primaryScreen()->devicePixelRatio() > 1.0);
}

QTEST_MAIN(DolphinTabWidgetUiTest)

#include "dolphintabwidgetuitest.moc"
