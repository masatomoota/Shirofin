/*
 * SPDX-FileCopyrightText: 2011 Peter Penz <peter.penz19@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kfileitemclipboard.h"

#include <KUrlMimeData>
#include <KIO/Paste>
#include <KIO/PasteJob>

#include <QApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QUrl>
#include <QtEndian>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace
{
constexpr auto KdeCutSelectionFormat = "application/x-kde-cutselection";
#ifdef Q_OS_WIN
constexpr auto WindowsPreferredDropEffectFormat = "application/x-qt-windows-mime;value=\"Preferred DropEffect\"";
constexpr quint32 WindowsDropEffectCopy = 1;
constexpr quint32 WindowsDropEffectMove = 2;

quint32 windowsPreferredDropEffect(const QMimeData *mimeData)
{
    const QByteArray value = mimeData->data(QString::fromLatin1(WindowsPreferredDropEffectFormat));
    if (value.size() != static_cast<qsizetype>(sizeof(quint32))) {
        return 0;
    }
    return qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(value.constData()));
}
#endif
}

class KFileItemClipboardSingleton
{
public:
    KFileItemClipboard instance;
};
Q_GLOBAL_STATIC(KFileItemClipboardSingleton, s_KFileItemClipboard)

KFileItemClipboard *KFileItemClipboard::instance()
{
    return &s_KFileItemClipboard->instance;
}

bool KFileItemClipboard::isCut(const QUrl &url) const
{
    return m_cutItems.contains(url);
}

QList<QUrl> KFileItemClipboard::cutItems() const
{
    return m_cutItems.values();
}

bool KFileItemClipboard::isCutSelection(const QMimeData *mimeData)
{
    if (!mimeData) {
        return false;
    }
    if (mimeData->hasFormat(QString::fromLatin1(KdeCutSelectionFormat))) {
        const QByteArray data = mimeData->data(QString::fromLatin1(KdeCutSelectionFormat));
        return !data.isEmpty() && data.at(0) == '1';
    }
#ifdef Q_OS_WIN
    return windowsPreferredDropEffect(mimeData) == WindowsDropEffectMove;
#else
    return false;
#endif
}

void KFileItemClipboard::setCutSelection(QMimeData *mimeData, bool cut)
{
    if (!mimeData) {
        return;
    }
    mimeData->setData(QString::fromLatin1(KdeCutSelectionFormat), cut ? QByteArrayLiteral("1") : QByteArrayLiteral("0"));
#ifdef Q_OS_WIN
    QByteArray effect(sizeof(quint32), '\0');
    qToLittleEndian(cut ? WindowsDropEffectMove : WindowsDropEffectCopy, reinterpret_cast<uchar *>(effect.data()));
    mimeData->setData(QString::fromLatin1(WindowsPreferredDropEffectFormat), effect);
#endif
}

KIO::PasteJob *KFileItemClipboard::paste(const QMimeData *mimeData, const QUrl &destination)
{
#ifdef Q_OS_WIN
    const bool useWindowsClipboardSequence = QGuiApplication::platformName() == QStringLiteral("windows");
    const DWORD sequenceBefore = useWindowsClipboardSequence ? GetClipboardSequenceNumber() : 0;
#endif
    // KIO reads the URLs on the next event-loop turn. On macOS the clipboard
    // can replace the original QMimeData before that happens, even for KDE cuts.
#ifdef Q_OS_MACOS
    if (!mimeData || !mimeData->hasUrls() || !isCutSelection(mimeData)) {
#else
    if (!mimeData || !mimeData->hasUrls() || mimeData->hasFormat(QString::fromLatin1(KdeCutSelectionFormat)) || !isCutSelection(mimeData)) {
#endif
        return KIO::paste(mimeData, destination);
    }

    // KIO only understands the KDE cut marker. Copy only URL payloads, avoiding
    // repeated retrieval of unrelated native/OLE clipboard formats.
    auto *normalizedMimeData = new QMimeData;
    KUrlMimeData::setUrls(KUrlMimeData::urlsFromMimeData(mimeData, KUrlMimeData::PreferKdeUrls),
                          KUrlMimeData::urlsFromMimeData(mimeData, KUrlMimeData::PreferLocalUrls),
                          normalizedMimeData);
    normalizedMimeData->setData(QString::fromLatin1(KdeCutSelectionFormat), QByteArrayLiteral("1"));
#ifdef Q_OS_WIN
    QClipboard *clipboard = QApplication::clipboard();
    const bool cameFromClipboard = clipboard->mimeData() == mimeData;
    const DWORD clipboardSequence = useWindowsClipboardSequence ? GetClipboardSequenceNumber() : 0;
    const bool clipboardSnapshotWasStable = cameFromClipboard && (!useWindowsClipboardSequence || (sequenceBefore && sequenceBefore == clipboardSequence));
#endif

    KIO::PasteJob *job = KIO::paste(normalizedMimeData, destination);
    if (!job) {
        delete normalizedMimeData;
        return nullptr;
    }
    normalizedMimeData->setParent(job);
#ifdef Q_OS_WIN
    if (clipboardSnapshotWasStable) {
        QObject::connect(job, &KJob::result, job, [clipboard, mimeData, clipboardSequence, useWindowsClipboardSequence](KJob *finishedJob) {
            if (finishedJob->error() != KJob::NoError) {
                return;
            }
            const DWORD currentSequence = useWindowsClipboardSequence ? GetClipboardSequenceNumber() : 0;
            const bool sequenceUnchanged = !useWindowsClipboardSequence || currentSequence == clipboardSequence;
            if (sequenceUnchanged && clipboard->mimeData() == mimeData) {
                clipboard->clear();
            }
        });
    }
#endif
    return job;
}

KFileItemClipboard::~KFileItemClipboard() = default;

void KFileItemClipboard::updateCutItems()
{
    const QMimeData *mimeData = QApplication::clipboard()->mimeData();

    // mimeData can be 0 according to https://bugs.kde.org/show_bug.cgi?id=335053
    if (!mimeData) {
        m_cutItems.clear();
        Q_EMIT cutItemsChanged();
        return;
    }

    const bool isCut = isCutSelection(mimeData);
    if (isCut) {
        const auto urlsFromMimeData = KUrlMimeData::urlsFromMimeData(mimeData);
        m_cutItems = QSet<QUrl>(urlsFromMimeData.constBegin(), urlsFromMimeData.constEnd());
    } else {
        m_cutItems.clear();
    }
    Q_EMIT cutItemsChanged();
}

KFileItemClipboard::KFileItemClipboard()
    : QObject(nullptr)
    , m_cutItems()
{
    updateCutItems();

    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &KFileItemClipboard::updateCutItems);
}

#include "moc_kfileitemclipboard.cpp"
