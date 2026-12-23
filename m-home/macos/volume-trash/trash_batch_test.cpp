// SPDX-License-Identifier: GPL-2.0-or-later

#include "../file/trash_batch.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdlib>
#include <thread>

namespace
{
void require(bool condition, const char *message)
{
    if (!condition) {
        qFatal("trash batch test failed: %s", message);
    }
}

void createFile(const QString &filePath, const QByteArray &contents = "test")
{
    QFile file(filePath);
    require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly), "could not create synthetic file");
    require(file.write(contents) == contents.size(), "could not write synthetic file");
    file.close();
}

bool exists(const QString &filePath)
{
    return QFile::exists(filePath);
}

void testSnapshotAndIdentityRevalidation(const QDir &directory)
{
    const QString selectedPayload = directory.filePath("selected.payload");
    const QString selectedMetadata = directory.filePath("selected.metadata");
    const QString pendingPayload = directory.filePath("pending.payload");
    const QString pendingMetadata = directory.filePath("pending.metadata");
    const QString unrelatedPayload = directory.filePath("unrelated.payload");
    const QString secondPayload = directory.filePath("second.payload");
    const QString secondMetadata = directory.filePath("second.metadata");
    const QString preservedOldPayload = directory.filePath("second.old");
    const QString addedPayload = directory.filePath("added.payload");
    const QString addedMetadata = directory.filePath("added.metadata");

    createFile(selectedPayload);
    createFile(selectedMetadata);
    createFile(pendingMetadata);
    createFile(unrelatedPayload);
    createFile(secondPayload, "old payload");
    createFile(secondMetadata);

    MacTrashBatch batch;
    batch.add(1, "selected", selectedPayload, selectedMetadata);
    batch.add(2, "pending", pendingPayload, pendingMetadata);
    batch.add(3, "unrelated", unrelatedPayload, QString());
    batch.add(4, "second", secondPayload, secondMetadata);

    bool mutationSucceeded = false;
    const bool removed = batch.remove([&](quint64, const QString &fileId, const QString &payload) {
        if (fileId == QLatin1String("selected")) {
            std::thread mutate([&] {
                createFile(pendingPayload);
                createFile(addedPayload);
                createFile(addedMetadata);
                // New arrivals are on disk only. The worker never appends to a running batch.
                mutationSucceeded = QFile::rename(secondPayload, preservedOldPayload);
                if (mutationSucceeded) {
                    createFile(secondPayload, "replacement payload");
                }
            });
            mutate.join();
        }
        return QFile::remove(payload);
    });

    require(removed, "successful removal batch returned false");
    require(mutationSucceeded, "could not replace the second payload");
    require(!exists(selectedPayload) && !exists(selectedMetadata), "selected pair was not removed");
    require(exists(pendingPayload) && exists(pendingMetadata), "pending pair was lost");
    require(exists(unrelatedPayload), "payload without metadata was removed");
    require(exists(preservedOldPayload) && exists(secondPayload) && exists(secondMetadata),
            "changed payload identity or its metadata was removed");
    require(exists(addedPayload) && exists(addedMetadata), "pair added during removal was removed");
}

void testFailedPayloadRemovalRetainsPair(const QDir &directory)
{
    const QString payload = directory.filePath("failed.payload");
    const QString metadata = directory.filePath("failed.metadata");
    createFile(payload);
    createFile(metadata);

    MacTrashBatch batch;
    batch.add(10, "failed", payload, metadata);
    const bool removed = batch.remove([](quint64, const QString &, const QString &) { return false; });

    require(!removed, "failed payload deletion returned true");
    require(exists(payload) && exists(metadata), "failed deletion did not retain both files");
}
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    QTemporaryDir temporaryDirectory(QDir::tempPath() + QStringLiteral("/trash-batch-test-XXXXXX"));
    require(temporaryDirectory.isValid(), "could not create temporary test directory");

    const QDir directory(temporaryDirectory.path());
    testSnapshotAndIdentityRevalidation(directory);
    testFailedPayloadRemovalRetainsPair(directory);
    qInfo("PASS: snapshot, concurrent arrivals, replaced files, failed deletion and pending reservations.");
    return EXIT_SUCCESS;
}
