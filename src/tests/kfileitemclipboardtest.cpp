/*
 * SPDX-FileCopyrightText: 2026 Dolphin contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/private/kfileitemclipboard.h"

#include <KIO/Paste>
#include <KIO/PasteJob>

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMimeData>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

class KFileItemClipboardTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void windowsPreferredDropEffectIsCutSelection()
    {
        QMimeData kdeCut;
        KFileItemClipboard::setCutSelection(&kdeCut, true);
        QVERIFY(KFileItemClipboard::isCutSelection(&kdeCut));
        QVERIFY(KIO::isClipboardDataCut(&kdeCut));

        QMimeData kdeCopy;
        KFileItemClipboard::setCutSelection(&kdeCopy, false);
        QVERIFY(!KFileItemClipboard::isCutSelection(&kdeCopy));
        QVERIFY(!KIO::isClipboardDataCut(&kdeCopy));
#ifdef Q_OS_WIN
        const QString effectFormat = QStringLiteral("application/x-qt-windows-mime;value=\"Preferred DropEffect\"");
        QByteArray moveEffect(4, '\0');
        moveEffect[0] = '\x02';

        QMimeData explorerCut;
        explorerCut.setData(effectFormat, moveEffect);
        QVERIFY(KFileItemClipboard::isCutSelection(&explorerCut));
        QVERIFY(!KIO::isClipboardDataCut(&explorerCut));

        QByteArray combinedEffect(4, '\0');
        combinedEffect[0] = '\x03';
        QMimeData ambiguousEffect;
        ambiguousEffect.setData(effectFormat, combinedEffect);
        QVERIFY(!KFileItemClipboard::isCutSelection(&ambiguousEffect));

        QMimeData explicitCopy;
        explicitCopy.setData(effectFormat, moveEffect);
        explicitCopy.setData(QStringLiteral("application/x-kde-cutselection"), QByteArrayLiteral("0"));
        QVERIFY(!KFileItemClipboard::isCutSelection(&explicitCopy));
        QCOMPARE(kdeCut.data(effectFormat), moveEffect);
        QByteArray copyEffect(4, '\0');
        copyEffect[0] = '\x01';
        QCOMPARE(kdeCopy.data(effectFormat), copyEffect);
#else
        QVERIFY(!kdeCut.hasFormat(QStringLiteral("application/x-qt-windows-mime;value=\"Preferred DropEffect\"")));
#endif
    }

    void pasteFromExplorerCutMovesFiles()
    {
        QVERIFY2(QGuiApplication::platformName() == QStringLiteral("offscreen"), "Clipboard regression test must run with QT_QPA_PLATFORM=offscreen");
        QTemporaryDir temporaryDirectory;
        QVERIFY(temporaryDirectory.isValid());
        const QDir root(temporaryDirectory.path());
        QVERIFY(root.mkdir(QStringLiteral("destination")));
        const QString sourcePath = root.filePath(QStringLiteral("Explorer cut.txt"));
        QFile source(sourcePath);
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(QByteArrayLiteral("payload")), qsizetype(7));
        source.close();

        auto *cutData = new QMimeData;
        cutData->setUrls({QUrl::fromLocalFile(sourcePath)});
#ifdef Q_OS_WIN
        QByteArray moveEffect(4, '\0');
        moveEffect[0] = '\x02';
        cutData->setData(QStringLiteral("application/x-qt-windows-mime;value=\"Preferred DropEffect\""), moveEffect);
#else
        KFileItemClipboard::setCutSelection(cutData, true);
#endif
        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setMimeData(cutData);
        QVERIFY(KFileItemClipboard::instance()->isCut(QUrl::fromLocalFile(sourcePath)));

        KIO::PasteJob *job = KFileItemClipboard::paste(clipboard->mimeData(), QUrl::fromLocalFile(root.filePath(QStringLiteral("destination"))));
        QSignalSpy resultSpy(job, &KJob::result);
        QVERIFY(resultSpy.wait(10000));
        QCOMPARE(job->error(), int(KJob::NoError));
        QVERIFY(!QFile::exists(sourcePath));
        QFile destination(QDir(root.filePath(QStringLiteral("destination"))).filePath(QStringLiteral("Explorer cut.txt")));
        QVERIFY(destination.open(QIODevice::ReadOnly));
        QCOMPARE(destination.readAll(), QByteArrayLiteral("payload"));
        // KIO's ClipboardUpdater may replace the source with a plain copy
        // of the destination before the PasteJob finishes. Neither outcome
        // should leave the deleted source or an active move on the clipboard.
        const auto *afterMove = clipboard->mimeData();
        QVERIFY(!KFileItemClipboard::isCutSelection(afterMove));
        if (afterMove && afterMove->hasUrls()) {
            QCOMPARE(afterMove->urls(), QList<QUrl>{QUrl::fromLocalFile(destination.fileName())});
        }
        QVERIFY(!KFileItemClipboard::instance()->isCut(QUrl::fromLocalFile(sourcePath)));
    }

    void ambiguousPreferredDropEffectCopiesAndPreservesClipboard()
    {
        QVERIFY2(QGuiApplication::platformName() == QStringLiteral("offscreen"), "Clipboard regression test must run with QT_QPA_PLATFORM=offscreen");
        QTemporaryDir temporaryDirectory;
        QVERIFY(temporaryDirectory.isValid());
        const QDir root(temporaryDirectory.path());
        QVERIFY(root.mkdir(QStringLiteral("destination")));
        const QString sourcePath = root.filePath(QStringLiteral("copy-move.txt"));
        QFile source(sourcePath);
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(QByteArrayLiteral("payload")), qsizetype(7));
        source.close();

        auto *ambiguousData = new QMimeData;
        ambiguousData->setUrls({QUrl::fromLocalFile(sourcePath)});
#ifdef Q_OS_WIN
        QByteArray combinedEffect(4, '\0');
        combinedEffect[0] = '\x03'; // COPY | MOVE is ambiguous and must not be treated as cut.
        ambiguousData->setData(QStringLiteral("application/x-qt-windows-mime;value=\"Preferred DropEffect\""), combinedEffect);
#endif
        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setMimeData(ambiguousData);
        const QMimeData *originalClipboardData = clipboard->mimeData();

        KIO::PasteJob *job = KFileItemClipboard::paste(originalClipboardData, QUrl::fromLocalFile(root.filePath(QStringLiteral("destination"))));
        QSignalSpy resultSpy(job, &KJob::result);
        QVERIFY(resultSpy.wait(10000));
        QCOMPARE(job->error(), int(KJob::NoError));
        QVERIFY(QFile::exists(sourcePath));
        QFile destination(QDir(root.filePath(QStringLiteral("destination"))).filePath(QStringLiteral("copy-move.txt")));
        QVERIFY(destination.open(QIODevice::ReadOnly));
        QCOMPARE(destination.readAll(), QByteArrayLiteral("payload"));
        QCOMPARE(clipboard->mimeData(), originalClipboardData);
        QVERIFY(clipboard->mimeData()->hasUrls());
    }

    void newerClipboardSurvivesCompletionOfMove()
    {
        QVERIFY2(QGuiApplication::platformName() == QStringLiteral("offscreen"), "Clipboard regression test must run with QT_QPA_PLATFORM=offscreen");
        QTemporaryDir temporaryDirectory;
        QVERIFY(temporaryDirectory.isValid());
        const QDir root(temporaryDirectory.path());
        QVERIFY(root.mkdir(QStringLiteral("destination")));
        const QString sourcePath = root.filePath(QStringLiteral("move.txt"));
        QFile source(sourcePath);
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(QByteArrayLiteral("payload")), qsizetype(7));
        source.close();

        auto *cutData = new QMimeData;
        cutData->setUrls({QUrl::fromLocalFile(sourcePath)});
#ifdef Q_OS_WIN
        QByteArray moveEffect(4, '\0');
        moveEffect[0] = '\x02';
        cutData->setData(QStringLiteral("application/x-qt-windows-mime;value=\"Preferred DropEffect\""), moveEffect);
#else
        KFileItemClipboard::setCutSelection(cutData, true);
#endif
        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setMimeData(cutData);
        KIO::PasteJob *job = KFileItemClipboard::paste(clipboard->mimeData(), QUrl::fromLocalFile(root.filePath(QStringLiteral("destination"))));

        auto *newerData = new QMimeData;
        newerData->setData(QStringLiteral("application/x-test-new-clipboard-owner"), QByteArrayLiteral("newer"));
        clipboard->setMimeData(newerData);

        QSignalSpy resultSpy(job, &KJob::result);
        QVERIFY(resultSpy.wait(10000));
        QCOMPARE(job->error(), int(KJob::NoError));
        QCOMPARE(clipboard->mimeData(), newerData);
        QCOMPARE(clipboard->mimeData()->data(QStringLiteral("application/x-test-new-clipboard-owner")), QByteArrayLiteral("newer"));
        QVERIFY(!QFile::exists(sourcePath));
    }
};

QTEST_MAIN(KFileItemClipboardTest)

#include "kfileitemclipboardtest.moc"
