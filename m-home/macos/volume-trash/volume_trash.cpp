// SPDX-License-Identifier: GPL-2.0-or-later
#include <KIO/CopyJob>
#include <KIO/Global>
#include <KIO/Job>
#include <KIO/RestoreJob>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QThread>
#include <QUrl>

#include <iostream>

namespace
{
int fail(const QString &message)
{
    std::cerr << "FAIL: " << message.toStdString() << '\n';
    return 1;
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    const QString fixture = qEnvironmentVariable("DOLPHIN_TRASH_FIXTURE");
    const QByteArray marker = qgetenv("DOLPHIN_TRASH_GUARD");
    const QFileInfo source(fixture);
    QFile guard(source.dir().filePath(QStringLiteral(".dolphin-volume-trash-guard")));
    if (args.size() != 3 || !source.isAbsolute() || !source.fileName().startsWith(QLatin1String("dolphin-volume-trash-"))
        || !marker.startsWith("DOLPHIN-OWNED-APFS-IMAGE-") || !guard.open(QIODevice::ReadOnly) || guard.readAll().trimmed() != marker) {
        return fail(QStringLiteral("Run this probe through test_macos_volume_trash.sh on a fresh image."));
    }
    guard.close();
    const bool expectMissing = args.at(1) == QLatin1String("--expect-missing");
    const bool restoring = expectMissing || args.at(1) == QLatin1String("--restore");
    const bool testLink = args.at(1) == QLatin1String("--trash") && fixture.endsWith(QLatin1String(".link")) && source.isSymLink()
        && source.symLinkTarget() == fixture + QLatin1String(".target") && source.isDir();
    if (!restoring && (args.at(2) != fixture || (!testLink && (!source.isFile() || source.isSymLink())))) {
        return fail(QStringLiteral("Expected only the synthetic source file"));
    }
    if (args.at(1) == QLatin1String("--expect-collision")) {
        auto *job = KIO::trash(QUrl::fromLocalFile(fixture), KIO::HideProgressInfo);
        job->setUiDelegate(nullptr);
        if (job->exec() || job->error() == 0 || !QFileInfo::exists(fixture)) {
            return fail(QStringLiteral("Trash must not replace an existing unmanaged file"));
        }
        std::cout << "PASS: refused collision with an unregistered payload\n";
        return 0;
    }
    if (args.at(1) == QLatin1String("--expect-unavailable")) {
        const QString path = QFileInfo(args.at(2)).absoluteFilePath();
        auto *job = KIO::trash(QUrl::fromLocalFile(path), KIO::HideProgressInfo);
        if (job->exec() || job->error() != KIO::ERR_TRASH_NOT_AVAILABLE || !QFileInfo::exists(path)) {
            std::cerr << "TRASH_ERROR=" << job->error() << ' ' << job->errorString().toStdString() << '\n';
            return fail(QStringLiteral("missing .Trashes must return ERR_TRASH_NOT_AVAILABLE and preserve source"));
        }
        std::cout << "PASS: ERR_TRASH_NOT_AVAILABLE; source preserved\n";
        return 0;
    }
    const bool resident = args.at(1) == QLatin1String("--resident");
    if (resident || args.at(1) == QLatin1String("--trash")) {
        const QString path = QFileInfo(args.at(2)).absoluteFilePath();
        auto *job = KIO::trash(QUrl::fromLocalFile(path), KIO::HideProgressInfo);
        QUrl destination;
        QObject::connect(job, &KIO::CopyJob::copyingDone, &app, [&](KIO::Job *, const QUrl &src, const QUrl &dest) {
            if (src == QUrl::fromLocalFile(path)) {
                destination = dest;
            }
        });
        if (!job->exec()) {
            std::cerr << "TRASH_ERROR=" << job->error() << '\n';
            return fail(job->errorString());
        }
        if (QFileInfo::exists(path)) {
            return fail(QStringLiteral("KIO succeeded but source remains"));
        }
        if (destination.scheme() != QLatin1String("trash") || !destination.fileName().endsWith(QFileInfo(path).fileName())) {
            return fail(QStringLiteral("KIO did not return the new trash item URL"));
        }
        std::cout << destination.toEncoded().constData() << std::endl;
        if (!resident) {
            return 0;
        }
        // Keep the same KIO scheduler alive while the harness remounts our image.
        QDir parent(source.absolutePath());
        if (!parent.cdUp()) {
            return fail(QStringLiteral("Missing private test directory"));
        }
        const QString moved = parent.filePath(QStringLiteral("moved"));
        QFile remountGuard(QDir(moved).filePath(QStringLiteral(".dolphin-volume-trash-guard")));
        QElapsedTimer timeout;
        timeout.start();
        while (!remountGuard.open(QIODevice::ReadOnly)) {
            if (timeout.hasExpired(30000)) {
                return fail(QStringLiteral("Timed out waiting for owned test image"));
            }
            QThread::msleep(40);
        }
        if (remountGuard.readAll().trimmed() != marker) {
            return fail(QStringLiteral("Unexpected volume after remount"));
        }
        auto *restore = KIO::restoreFromTrash({destination}, KIO::HideProgressInfo);
        if (!restore->exec() || !QFileInfo::exists(QDir(moved).filePath(source.fileName()))) {
            return fail(QStringLiteral("Resident worker restore failed: ") + restore->errorString());
        }
        return 0;
    }
    if (restoring) {
        const QUrl itemUrl(args.at(2));
        if (itemUrl.scheme() != QLatin1String("trash") || itemUrl.path().count(QLatin1Char('/')) != 1
            || !itemUrl.fileName().endsWith(QLatin1Char('-') + source.fileName())) {
            return fail(QStringLiteral("restore accepts only one generated top-level trash item URL"));
        }
        auto *job = KIO::restoreFromTrash({itemUrl}, KIO::HideProgressInfo);
        if (expectMissing) {
            if (job->exec() || job->error() == 0 || QFileInfo::exists(fixture)) {
                return fail(QStringLiteral("An unmounted volume must not resolve to a different volume"));
            }
            std::cout << "PASS: rejected other volume with same name and mount path\n";
            return 0;
        }
        if (!job->exec()) {
            return fail(QStringLiteral("KIO restore failed: ") + job->errorString());
        }
        std::cout << "RESTORED\n";
        return 0;
    }
    return fail(QStringLiteral("usage: probe --trash <file> | --restore <single-trash-item-url>"));
}
