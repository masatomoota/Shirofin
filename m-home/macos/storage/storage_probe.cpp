// SPDX-License-Identifier: GPL-2.0-or-later
#include <KFileItem>
#include <KIO/CopyJob>
#include <KIO/FileCopyJob>
#include <KIO/Global>
#include <KIO/ListJob>
#include <KIO/StatJob>
#include <KIO/StoredTransferJob>

#include <QBitArray>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QStorageInfo>
#include <QTimer>
#include <QUrl>

#include <sys/resource.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

int testTransfer(const QString &rootPath, int mib);
int testCancel(const QString &rootPath, int mib);

namespace
{
bool writeFile(const QString &path, const QByteArray &contents = {})
{
    QFile file(path);
    return file.open(QIODevice::NewOnly | QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.flush();
}

QByteArray fileHash(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    while (!file.atEnd()) {
        const auto size = file.read(buffer.data(), buffer.size());
        if (size <= 0)
            return {};
        hash.addData(QByteArrayView(buffer.constData(), size));
    }
    return hash.result();
}

bool writeRepeated(const QString &path, qint64 size, char value, QByteArray *digest)
{
    QFile file(path);
    const qint64 planned = size;
    const auto fail = [&](const char *stage) {
        std::fprintf(stderr, "writeRepeated failed: stage=%s planned=%lld completed=%lld Qt error=%s\n",
                     stage, planned, planned - size, qPrintable(file.errorString()));
        return false;
    };
    if (!file.open(QIODevice::NewOnly | QIODevice::WriteOnly))
        return fail("open");
    QByteArray block(1024 * 1024, Qt::Uninitialized);
    quint32 state = quint8(value) + 1;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (size > 0) {
        const qint64 amount = std::min<qint64>(size, block.size());
        for (qint64 i = 0; i < amount; ++i) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            block[i] = char(state & 0xff);
        }
        const qint64 result = file.write(block.constData(), amount);
        if (result > 0)
            size -= result;
        if (result != amount)
            return fail("write");
        hash.addData(QByteArrayView(block.constData(), amount));
    }
    if (!file.flush())
        return fail("flush");
    file.close();
    if (file.error() != QFileDevice::NoError)
        return fail("close");
    *digest = hash.result();
    return true;
}

int testEnospcOverwrite(const QString &requestedRoot, const QByteArray &guardToken)
{
    constexpr qint64 PayloadSize = 32LL * 1024 * 1024;
    // Leave room for APFS allocations between sampling free space and
    // writing the filler. The actual free space must still fail the copy.
    constexpr qint64 Reserve = PayloadSize / 2;
    const QFileInfo rootInfo(requestedRoot);
    const QString root = rootInfo.canonicalFilePath();
    QStorageInfo storage(root);
    storage.refresh();
    if (root.isEmpty() || !rootInfo.isDir() || !storage.isValid() || !storage.isReady() || storage.rootPath() != root
        || storage.fileSystemType() != QByteArrayLiteral("apfs") || storage.bytesTotal() <= 0 || storage.bytesTotal() >= 128LL * 1024 * 1024) {
        std::fprintf(stderr, "FAIL: ENOSPC requires the exact mount root of a ready APFS image under 128 MiB\n");
        return 2;
    }
    const QByteArray guardContents = QByteArrayLiteral("DOLPHIN-ENOSPC-IMAGE\n") + guardToken + '\n';
    QFile guard(QDir(root).filePath(QStringLiteral(".dolphin-enospc-image-guard")));
    const bool validGuardToken = guardToken.size() == 32 && std::all_of(guardToken.cbegin(), guardToken.cend(), [](char ch) {
                                     return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
                                 });
    if (!validGuardToken || QFileInfo(guard).isSymLink() || !guard.open(QIODevice::ReadOnly) || guard.readAll() != guardContents || !guard.remove()) {
        std::fprintf(stderr, "FAIL: missing one-run disk-image guard token; refusing to write to this mount\n");
        return 2;
    }

    QTemporaryDir sourceDir;
    QTemporaryDir fixture(QDir(root).filePath(QStringLiteral("dolphin-enospc-XXXXXX")));
    if (!sourceDir.isValid() || !fixture.isValid()) {
        std::fprintf(stderr, "FAIL: create isolated ENOSPC fixture directories\n");
        return 1;
    }
    QByteArray sourceHash;
    const QString source = sourceDir.filePath(QStringLiteral("source.bin"));
    if (!writeRepeated(source, PayloadSize, 'S', &sourceHash)) {
        std::fprintf(stderr, "FAIL: create bounded overwrite source\n");
        return 1;
    }
    const QString target = fixture.filePath(QStringLiteral("existing-target.bin"));
    const QString unrelatedPart = target + QStringLiteral(".part");
    const QString capacity = fixture.filePath(QStringLiteral("capacity-fixture.bin"));
    const QByteArray oldTarget("original target bytes must survive ENOSPC\n");
    const QByteArray partBytes("unrelated .part must remain untouched\n");
    if (!writeFile(target, oldTarget) || !writeFile(unrelatedPart, partBytes)) {
        std::fprintf(stderr, "FAIL: create original target and unrelated .part\n");
        return 1;
    }
    const QByteArray targetHash = QCryptographicHash::hash(oldTarget, QCryptographicHash::Sha256);
    const QByteArray partHash = QCryptographicHash::hash(partBytes, QCryptographicHash::Sha256);
    storage.refresh();
    const qint64 available = storage.bytesAvailable();
    std::fprintf(stderr, "ENOSPC capacity setup: available=%lld bytes reserve=%lld bytes\n", available, Reserve);
    if (available <= PayloadSize + Reserve) {
        std::fprintf(stderr, "FAIL: image capacity too small for safe bounded fixture setup (%lld bytes free)\n", available);
        return 1;
    }
    QByteArray capacityHash;
    if (!writeRepeated(capacity, available - Reserve, 'F', &capacityHash)) {
        std::fprintf(stderr, "FAIL: bounded capacity fixture fill stopped before image limit\n");
        return 1;
    }
    storage.refresh();
    if (storage.bytesAvailable() >= PayloadSize) {
        std::fprintf(stderr, "FAIL: bounded image still has room for full overwrite (%lld bytes free)\n", storage.bytesAvailable());
        return 1;
    }
    std::fprintf(stderr,
                 "ENOSPC image: total=%lld bytes available=%lld bytes; overwrite=%lld bytes\n",
                 storage.bytesTotal(),
                 storage.bytesAvailable(),
                 PayloadSize);

    auto runCopy = [&](const char *label, int *error = nullptr) {
        auto *job = KIO::file_copy(QUrl::fromLocalFile(source), QUrl::fromLocalFile(target), -1, KIO::Overwrite | KIO::HideProgressInfo);
        job->setUiDelegate(nullptr);
        const bool succeeded = job->exec();
        if (error)
            *error = job->error();
        std::fprintf(stderr, "%s: %s (error %d)\n", succeeded ? "PASS" : "INFO", label, job->error());
        return succeeded;
    };
    const auto onlyExpectedFiles = [&](bool hasFiller) {
        QStringList expected{QFileInfo(target).fileName(), QFileInfo(unrelatedPart).fileName()};
        if (hasFiller)
            expected.append(QFileInfo(capacity).fileName());
        expected.sort();
        const auto entries = QDir(fixture.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
        if (entries != expected) {
            std::fprintf(stderr, "FAIL: unexpected files after overwrite (expected %lld, found %lld)\n", qlonglong(expected.size()), qlonglong(entries.size()));
            return false;
        }
        return true;
    };
    int copyError = 0;
    if (runCopy("ENOSPC overwrite attempt", &copyError) || copyError != KIO::ERR_DISK_FULL || !onlyExpectedFiles(true)
        || fileHash(target) != targetHash || fileHash(source) != sourceHash
        || fileHash(unrelatedPart) != partHash || fileHash(capacity) != capacityHash) {
        std::fprintf(stderr,
                     "FAIL: expected KIO disk-full and preservation of original target, source, unrelated .part, and capacity fixture (error %d)\n",
                     copyError);
        return 1;
    }
    std::fprintf(stderr, "PASS: ENOSPC preserved original target, source, unrelated .part, and capacity fixture\n");

    if (fileHash(capacity) != capacityHash || !QFile::remove(capacity)) {
        std::fprintf(stderr, "FAIL: remove only the verified capacity fixture for retry\n");
        return 1;
    }
    storage.refresh();
    if (storage.bytesAvailable() < PayloadSize || !runCopy("overwrite retry after freeing image capacity") || fileHash(target) != sourceHash
        || !onlyExpectedFiles(false) || fileHash(source) != sourceHash || fileHash(unrelatedPart) != partHash) {
        std::fprintf(stderr, "FAIL: retry failed or changed source/unrelated .part\n");
        return 1;
    }
    std::fprintf(stderr, "PASS: retry succeeded and unrelated .part remained intact\n");
    return 0;
}

bool listingContains(const QString &directory, const QString &name, KIO::UDSEntry *result = nullptr)
{
    bool found = false;
    auto *job = KIO::listDir(QUrl::fromLocalFile(directory), KIO::HideProgressInfo);
    QObject::connect(job, &KIO::ListJob::entries, job, [&](KIO::Job *, const KIO::UDSEntryList &batch) {
        for (const auto &entry : batch) {
            if (entry.stringValue(KIO::UDSEntry::UDS_NAME) == name) {
                found = true;
                if (result) {
                    *result = entry;
                }
            }
        }
    });
    return job->exec() && found;
}

bool unsupportedXattrError(int error)
{
    return error == ENOTSUP || error == EOPNOTSUPP || error == ENOSYS;
}

bool setXattr(const QString &path, const char *name, const QByteArray &value, int *error)
{
    const QByteArray encodedPath = QFile::encodeName(path);
    if (::setxattr(encodedPath.constData(), name, value.constData(), size_t(value.size()), 0, 0) == 0) {
        return true;
    }
    *error = errno;
    return false;
}

bool checkXattr(const QString &path, const char *name, const QByteArray &expected)
{
    const QByteArray encodedPath = QFile::encodeName(path);
    QByteArray actual(expected.size(), Qt::Uninitialized);
    const ssize_t size = ::getxattr(encodedPath.constData(), name, actual.data(), size_t(actual.size()), 0, 0);
    return size == expected.size() && actual == expected;
}

bool validateMetadataCopy(const QDir &directory)
{
    const QString sourcePath = directory.filePath(QStringLiteral("metadata-source.bin"));
    const QString copiedPath = directory.filePath(QStringLiteral("metadata-copy.bin"));
    if (!writeFile(sourcePath, QByteArrayLiteral("isolated metadata payload"))) {
        std::fprintf(stderr, "FAIL: create metadata-copy source fixture\n");
        return false;
    }

    struct Attribute {
        const char *name;
        const char *label;
        QByteArray value;
        bool supported = false;
    } attributes[] = {
        {"com.apple.ResourceFork", "resource fork", QByteArray::fromHex("00015265736f7572636520666f726b00"), false},
        {"com.dolphin.mhome.test", "extended metadata", QByteArrayLiteral("m-home metadata fixture"), false},
    };
    for (auto &attribute : attributes) {
        int error = 0;
        if (setXattr(sourcePath, attribute.name, attribute.value, &error)) {
            attribute.supported = true;
        } else if (unsupportedXattrError(error)) {
            std::fprintf(stderr, "SKIP: local filesystem does not support %s xattrs (errno %d)\n", attribute.label, error);
        } else {
            std::fprintf(stderr, "FAIL: set %s xattr (errno %d: %s)\n", attribute.label, error, std::strerror(error));
            return false;
        }
    }
    if (!attributes[0].supported && !attributes[1].supported) {
        std::fprintf(stderr, "SKIP: no resource-fork or extended-metadata preservation check; local filesystem supports neither xattr\n");
        return true;
    }

    auto *copy = KIO::copy(QUrl::fromLocalFile(sourcePath), QUrl::fromLocalFile(copiedPath), KIO::HideProgressInfo);
    if (!copy->exec()) {
        std::fprintf(stderr, "FAIL: KIO local metadata fixture copy (error %d)\n", copy->error());
        return false;
    }
    for (const auto &attribute : attributes) {
        if (attribute.supported && !checkXattr(copiedPath, attribute.name, attribute.value)) {
            std::fprintf(stderr, "FAIL: KIO local copy did not preserve %s xattr\n", attribute.label);
            return false;
        }
        if (attribute.supported) {
            std::fprintf(stderr, "PASS: KIO local copy preserved %s xattr\n", attribute.label);
        }
    }
    return true;
}

bool validateDeepUnicodePathAndLinks(const QDir &directory)
{
    QString deepPath = directory.path();
    int layer = 0;
    while (QFile::encodeName(QFileInfo(deepPath).canonicalFilePath()).size() <= 320 && layer < 24) {
        const QString component = QStringLiteral("階層-%1-").arg(layer) + QString(12, QChar(0x754c));
        if (QFile::encodeName(component).size() >= 200 || !QDir(deepPath).mkdir(component)) {
            std::fprintf(stderr, "FAIL: create nested Unicode path component %d\n", layer);
            return false;
        }
        deepPath = QDir(deepPath).filePath(component);
        ++layer;
    }
    const QString canonicalDeepPath = QFileInfo(deepPath).canonicalFilePath();
    const auto pathBytes = QFile::encodeName(canonicalDeepPath).size();
    if (canonicalDeepPath.isEmpty() || pathBytes <= 260 || pathBytes >= 900) {
        std::fprintf(stderr, "FAIL: deep Unicode path must be >260 and <900 filesystem bytes (got %lld)\n", pathBytes);
        return false;
    }

    const QString deepFile = QDir(deepPath).filePath(QStringLiteral("深い場所-確認.txt"));
    if (!writeFile(deepFile, QByteArrayLiteral("deep unicode path")) || !listingContains(deepPath, QFileInfo(deepFile).fileName())) {
        std::fprintf(stderr, "FAIL: KIO list on deep Unicode path (%lld bytes)\n", pathBytes);
        return false;
    }
    auto *deepRead = KIO::storedGet(QUrl::fromLocalFile(deepFile), KIO::Reload, KIO::HideProgressInfo);
    if (!deepRead->exec() || deepRead->data() != QByteArrayLiteral("deep unicode path")) {
        std::fprintf(stderr, "FAIL: KIO read on deep Unicode path (%lld bytes, error %d)\n", pathBytes, deepRead->error());
        return false;
    }
    std::fprintf(stderr, "PASS: KIO list/read on nested Unicode path (%lld filesystem bytes)\n", pathBytes);

    const QString targetDirectory = directory.filePath(QStringLiteral("directory-link-target/nested"));
    if (!QDir().mkpath(targetDirectory)) {
        std::fprintf(stderr, "FAIL: create nested directory-link target\n");
        return false;
    }
    const QString nestedTarget = QDir(targetDirectory).filePath(QStringLiteral("link-target.txt"));
    const QString directoryLink = QDir(deepPath).filePath(QStringLiteral("nested-directory-link"));
    const QString brokenLink = QDir(deepPath).filePath(QStringLiteral("broken-link"));
    if (!writeFile(nestedTarget, QByteArrayLiteral("nested link target")) || !QFile::link(targetDirectory, directoryLink)
        || !QFile::link(directory.filePath(QStringLiteral("missing-target")), brokenLink)) {
        std::fprintf(stderr, "FAIL: create nested directory link or broken symlink fixture\n");
        return false;
    }
    const QFileInfo directoryLinkInfo(directoryLink);
    const QFileInfo brokenLinkInfo(brokenLink);
    KIO::UDSEntry directoryLinkEntry;
    KIO::UDSEntry brokenLinkEntry;
    if (!directoryLinkInfo.isSymLink() || !listingContains(deepPath, QStringLiteral("nested-directory-link"), &directoryLinkEntry)
        || !KFileItem(directoryLinkEntry, QUrl::fromLocalFile(deepPath), true, true).isLink() || !brokenLinkInfo.isSymLink() || brokenLinkInfo.exists()
        || !listingContains(deepPath, QStringLiteral("broken-link"), &brokenLinkEntry)
        || !KFileItem(brokenLinkEntry, QUrl::fromLocalFile(deepPath), true, true).isLink()) {
        std::fprintf(stderr, "FAIL: KIO listing/classification for directory or broken symlink\n");
        return false;
    }
    const QString throughLink = QDir(directoryLink).filePath(QStringLiteral("link-target.txt"));
    auto *linkRead = KIO::storedGet(QUrl::fromLocalFile(throughLink), KIO::Reload, KIO::HideProgressInfo);
    if (!linkRead->exec() || linkRead->data() != QByteArrayLiteral("nested link target")) {
        std::fprintf(stderr, "FAIL: KIO traversal through nested directory link (error %d)\n", linkRead->error());
        return false;
    }
    if (!QFile::remove(directoryLink) || !QFile::remove(brokenLink) || !QFileInfo::exists(nestedTarget)) {
        std::fprintf(stderr, "FAIL: removing nested links affected their target or left link entries\n");
        return false;
    }
    std::fprintf(stderr, "PASS: nested directory link traversal and broken symlink listing/removal\n");
    return true;
}

bool validateSymlinkAndHiddenUpdate(const QDir &root)
{
    const QString directoryPath = root.filePath(QStringLiteral("filesystem-semantics"));
    if (!root.mkdir(QStringLiteral("filesystem-semantics"))) {
        return false;
    }
    const QDir directory(directoryPath);
    const QString targetPath = directory.filePath(QStringLiteral("target.txt"));
    const QString linkPath = directory.filePath(QStringLiteral("target-link.txt"));
    const QString visiblePath = directory.filePath(QStringLiteral("visible.txt"));
    const QString hiddenPath = directory.filePath(QStringLiteral(".visible.txt"));
    if (!writeFile(targetPath, QByteArrayLiteral("symlink target")) || !writeFile(visiblePath, QByteArrayLiteral("visible"))
        || !QFile::link(targetPath, linkPath)) {
        std::fprintf(stderr, "FAIL: create local symlink and hidden-state fixtures\n");
        return false;
    }

    const QFileInfo linkInfo(linkPath);
    KIO::UDSEntry listedLink;
    if (!linkInfo.isSymLink() || !listingContains(directoryPath, QStringLiteral("target-link.txt"), &listedLink)) {
        std::fprintf(stderr, "FAIL: symlink missing from native/KIO listing\n");
        return false;
    }

    if (!validateDeepUnicodePathAndLinks(directory) || !validateMetadataCopy(directory)) {
        return false;
    }
    auto *linkRead = KIO::storedGet(QUrl::fromLocalFile(linkPath), KIO::Reload, KIO::HideProgressInfo);
    if (!linkRead->exec() || linkRead->data() != QByteArrayLiteral("symlink target")) {
        std::fprintf(stderr, "FAIL: KIO cannot read the symlink target (error %d)\n", linkRead->error());
        return false;
    }
    auto *linkStat = KIO::stat(QUrl::fromLocalFile(linkPath), KIO::HideProgressInfo);
    if (!linkStat->exec()) {
        std::fprintf(stderr, "FAIL: KIO stat failed on symlink (error %d)\n", linkStat->error());
        return false;
    }

    KIO::UDSEntry visibleEntry;
    if (!listingContains(directoryPath, QStringLiteral("visible.txt"), &visibleEntry)
        || KFileItem(visibleEntry, QUrl::fromLocalFile(directoryPath), true, true).isHidden() || !QFile::rename(visiblePath, hiddenPath)) {
        std::fprintf(stderr, "FAIL: visible file state or rename to hidden name\n");
        return false;
    }
    KIO::UDSEntry hiddenEntry;
    const bool hiddenListed = listingContains(directoryPath, QStringLiteral(".visible.txt"), &hiddenEntry);
    auto *hiddenStat = KIO::stat(QUrl::fromLocalFile(hiddenPath), KIO::HideProgressInfo);
    const bool hiddenStatSucceeded = hiddenStat->exec();
    const auto listedHidden = hiddenEntry.numberValue(KIO::UDSEntry::UDS_HIDDEN, 0);
    const auto listedSize = hiddenEntry.numberValue(KIO::UDSEntry::UDS_SIZE, -1);
    const auto statSize = hiddenStat->statResult().numberValue(KIO::UDSEntry::UDS_SIZE, -2);
    const KFileItem hiddenItem(hiddenEntry, QUrl::fromLocalFile(directoryPath), true, true);
    if (!hiddenListed || !hiddenStatSucceeded || !hiddenItem.isHidden() || listedSize != statSize) {
        std::fprintf(stderr, "FAIL: hidden listing=%d stat=%d hidden=%lld listed_size=%lld stat_size=%lld\n", hiddenListed, hiddenStatSucceeded,
                     listedHidden, listedSize, statSize);
        return false;
    }
    if (listedHidden != 1) {
        std::fprintf(stderr, "INFO: KIO UDS_HIDDEN=%lld; KFileItem::isHidden()=%d for dot-prefixed file\n", listedHidden, hiddenItem.isHidden());
    }
    if (!QFile::remove(linkPath) || !QFileInfo::exists(targetPath) || QFileInfo::exists(linkPath)) {
        std::fprintf(stderr, "FAIL: removing symlink changed or retained its target/link\n");
        return false;
    }
    std::fprintf(stderr, "PASS: symlink read/list/delete and hidden-file refresh\n");
    return true;
}

// Keep real file creation and cleanup bounded, including when invoked via --all.
constexpr int ListingCount = 5000;

void logListingPhase(const char *phase)
{
    std::fprintf(stderr, "%s %d entries\n", phase, ListingCount);
    std::fflush(stderr);
    // The runner redirects stderr to a file. Flush only the phase boundaries.
    struct stat info{};
    if (fstat(STDERR_FILENO, &info) == 0 && S_ISREG(info.st_mode) && fsync(STDERR_FILENO) != 0) {
        std::perror("Could not sync listing log");
    }
}

int listingProbe(const QDir &root)
{
    constexpr int count = ListingCount;
    const QString directoryName = QStringLiteral("listing-%1").arg(count);
    logListingPhase("BEGIN: create");
    if (!root.mkdir(directoryName)) {
        std::fprintf(stderr, "FAIL: create listing fixture directory\n");
        return 1;
    }
    QDir directory(root.filePath(directoryName));
    for (int i = 0; i < count; ++i) {
        const QString name = QStringLiteral("entry-%1.dat").arg(i, 6, 10, QLatin1Char('0'));
        if (!writeFile(directory.filePath(name))) {
            std::fprintf(stderr, "FAIL: create listing fixture at entry %d\n", i);
            return 1;
        }
    }

    logListingPhase("END: create");
    logListingPhase("BEGIN: list");
    QBitArray present(count);
    int seen = 0;
    int invalid = 0;
    QElapsedTimer timer;
    QTimer heartbeat;
    qint64 lastBeat = 0;
    qint64 maxEventGap = 0;
    QObject::connect(&heartbeat, &QTimer::timeout, &heartbeat, [&] {
        const qint64 now = timer.elapsed();
        maxEventGap = std::max(maxEventGap, now - lastBeat);
        lastBeat = now;
    });
    auto *job = KIO::listDir(QUrl::fromLocalFile(directory.path()), KIO::HideProgressInfo);
    QObject::connect(job, &KIO::ListJob::entries, job, [&](KIO::Job *, const KIO::UDSEntryList &batch) {
        for (const auto &entry : batch) {
            const QString name = entry.stringValue(KIO::UDSEntry::UDS_NAME);
            if (name == QLatin1String(".") || name == QLatin1String("..")) {
                continue;
            }
            ++seen;
            if (!name.startsWith(QLatin1String("entry-")) || !name.endsWith(QLatin1String(".dat"))) {
                ++invalid;
                continue;
            }
            bool converted = false;
            const int index = QStringView(name).sliced(6).chopped(4).toInt(&converted);
            if (!converted || index < 0 || index >= count || present.testBit(index)) {
                ++invalid;
                continue;
            }
            present.setBit(index);
        }
    });
    timer.start();
    heartbeat.start(16);
    const bool succeeded = job->exec();
    const qint64 elapsedMs = timer.elapsed();
    heartbeat.stop();
    maxEventGap = std::max(maxEventGap, elapsedMs - lastBeat);
    rusage usage{};
    const bool haveUsage = getrusage(RUSAGE_SELF, &usage) == 0;
    const qint64 maxRssKiB = haveUsage ? usage.ru_maxrss / 1024 : -1;
    if (!succeeded || seen != count || invalid != 0 || present.count(true) != count) {
        std::fprintf(stderr, "FAIL: list %d entries saw=%d unique=%d invalid=%d error=%d\n", count, seen, int(present.count(true)), invalid, job->error());
        return 1;
    }
    logListingPhase("END: list");
    std::printf("PASS: list count=%d elapsed_ms=%lld max_event_gap_ms=%lld max_rss_kib=%lld\n", count, elapsedMs, maxEventGap, maxRssKiB);
    std::fflush(stdout);
    // Record cleanup separately. An enumeration pass alone does not prove removal finished.
    logListingPhase("BEGIN: remove");
    if (!directory.removeRecursively()) {
        std::fprintf(stderr, "FAIL: remove listing fixture\n");
        return 1;
    }
    logListingPhase("END: remove");
    return 0;
}

// Run only against the separate copy-errors build of the worker.
int delayedWriteErrors(const QDir &root)
{
    const QString source = root.filePath(QStringLiteral("source"));
    const QString target = root.filePath(QStringLiteral("target"));
    const QString neighbor = target + QStringLiteral(".part");
    const auto sync = root.filePath(QStringLiteral("fail-sync"));
    const auto close = root.filePath(QStringLiteral("fail-close"));
    if (!writeFile(source, "incoming") || !writeFile(neighbor, "neighbor")
        || !qputenv("DOLPHIN_COPY_TEST_ROOT", QFile::encodeName(root.canonicalPath()))) {
        return 1;
    }
    const auto payload = fileHash(source);
    const auto previous = fileHash(neighbor);
    const auto copy = [&] {
        auto *job = KIO::file_copy(QUrl::fromLocalFile(source), QUrl::fromLocalFile(target), -1, KIO::Overwrite | KIO::HideProgressInfo);
        job->setUiDelegate(nullptr);
        const bool ok = job->exec();
        return ok ? 0 : (job->error() ? job->error() : -1);
    };
    const auto clean = [&] {
        return fileHash(source) == payload && fileHash(neighbor) == previous
            && root.entryList({QStringLiteral(".dolphin-copy-*.part")}, QDir::AllEntries | QDir::Hidden | QDir::System).isEmpty();
    };
    if (payload.isEmpty() || previous.isEmpty() || payload == previous) {
        return 1;
    }
    enum Destination { New, Existing, Symlink };
    for (auto dest : {New, Existing, Symlink}) {
        for (const int failure : {1, 2, 3}) {
            const bool failSync = failure & 1;
            const bool failClose = failure & 2;
            if ((dest == Existing && !writeFile(target, "neighbor")) || (dest == Symlink && !QFile::link(neighbor, target))
                || (failSync && !writeFile(sync)) || (failClose && !writeFile(close))) {
                return 1;
            }
            const int error = copy();
            const QFileInfo result(target);
            const bool preserved = dest == New ? !result.exists() && !result.isSymLink()
                                               : result.isSymLink() == (dest == Symlink) && fileHash(target) == previous;
            if (error != (failSync ? KIO::ERR_DISK_FULL : KIO::ERR_CANNOT_WRITE) || !preserved || !clean()) {
                std::fprintf(stderr, "FAIL: delayed write, target %d, fault %d, error %d, preserved %d\n", int(dest), failure, error, preserved);
                return 1;
            }
            if ((failSync && !QFile::remove(sync)) || (failClose && !QFile::remove(close)) || copy() != 0 || QFileInfo(target).isSymLink()
                || fileHash(target) != payload || !clean() || !QFile::remove(target)) {
                std::fprintf(stderr, "FAIL: retry after delayed write, target %d, fault %d\n", int(dest), failure);
                return 1;
            }
            std::fprintf(stderr, "PASS: delayed write, target %d, sync %d, close %d, preserved and retried\n", int(dest), failSync, failClose);
        }
    }
    const QString replacement = root.filePath(QStringLiteral("replace-output"));
    if (!writeFile(replacement, "neighbor") || !writeFile(close) || copy() != KIO::ERR_CANNOT_WRITE || !clean()
        || QFileInfo::exists(replacement) || fileHash(target) != previous || !QFile::remove(close)) {
        std::fprintf(stderr, "FAIL: cleanup must leave a newer file at the destination intact\n");
        return 1;
    }
    std::fprintf(stderr, "PASS: preserved a concurrently replaced destination after a close error\n");

    const QString shortOutput = root.filePath(QStringLiteral("short-output"));
    if (!writeFile(shortOutput) || copy() != KIO::ERR_CANNOT_WRITE || !clean() || fileHash(target) != previous || !QFile::remove(shortOutput)
        || copy() != 0 || fileHash(target) != payload || !clean()) {
        std::fprintf(stderr, "FAIL: reject short output after successful sync and close, then retry\n");
        return 1;
    }
    std::fprintf(stderr, "PASS: rejected short output before overwrite, preserved original and retried\n");
    const QString newTarget = root.filePath(QStringLiteral("replace-target"));
    if (!writeFile(newTarget, "neighbor") || copy() != KIO::ERR_CANNOT_WRITE || !clean() || QFileInfo::exists(newTarget)
        || fileHash(target) != previous) {
        std::fprintf(stderr, "FAIL: must not replace a file that arrived during an overwrite\n");
        return 1;
    }
    std::fprintf(stderr, "PASS: preserved replacement that arrived before publication\n");
    return 0;
}

int transferMountedRoot(const QString &requestedRoot)
{
    const QFileInfo rootInfo(requestedRoot);
    if (!rootInfo.exists() || !rootInfo.isDir()) {
        std::fprintf(stderr, "FAIL: transfer root must be an existing mounted directory\n");
        return 2;
    }
    const QString rootPath = rootInfo.canonicalFilePath();
    const QStorageInfo storage(rootPath);
    if (rootPath.isEmpty() || !storage.isValid() || !storage.isReady() || storage.rootPath() != rootPath
        || storage.fileSystemType() != QByteArrayLiteral("smbfs")) {
        std::fprintf(stderr, "FAIL: transfer root is not the mount point of a ready SMB filesystem\n");
        return 2;
    }

    QString temporaryRootPath;
    int result = 0;
    {
        QTemporaryDir temporaryRoot(QDir(rootPath).filePath(QStringLiteral("dolphin-transfer-smoke-XXXXXX")));
        temporaryRoot.setAutoRemove(false); // Never recursively delete unrecognized files from a share.
        if (!temporaryRoot.isValid()) {
            std::fprintf(stderr, "FAIL: cannot create an isolated temporary directory on the SMB mount\n");
            return 1;
        }
        temporaryRootPath = temporaryRoot.path();
        if (testTransfer(temporaryRootPath, 64) != 0 || testTransfer(temporaryRootPath, 256) != 0
            || testCancel(temporaryRootPath, 64) != 0 || testCancel(temporaryRootPath, 256) != 0) {
            result = 1;
        } else if (!QDir(temporaryRootPath).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty()) {
            std::fprintf(stderr, "FAIL: test payloads remained in the isolated SMB directory\n");
            result = 1;
        }
    }
    const bool cleaned = QDir().rmdir(temporaryRootPath) && !QFileInfo::exists(temporaryRootPath);
    std::fprintf(stderr, "%s: isolated SMB test directory cleanup\n", cleaned ? "PASS" : "FAIL");
    return result || !cleaned ? 1 : 0;
}

void usage(const char *program)
{
    std::fprintf(
        stderr,
        "Usage: %s --local-validation | --delayed-write-errors | --transfer-suite | --transfer-root <mounted-root> | --enospc-overwrite <mounted-image-root> "
        "<one-run-guard-token> | --listing %d | --all\n",
        program,
        ListingCount);
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    const bool listing = args.value(1) == QLatin1String("--listing");
    if (listing && (args.size() != 3 || args[2] != QString::number(ListingCount))) {
        usage(argv[0]);
        return 2;
    }
    QTemporaryDir temporary;
    if (!temporary.isValid()) {
        std::fprintf(stderr, "FAIL: cannot create local temporary storage\n");
        return 2;
    }
    const QDir root(temporary.path());
    if (args.size() == 2 && args[1] == QLatin1String("--delayed-write-errors")) {
        return delayedWriteErrors(root);
    }
    if (args.size() == 2 && args[1] == QLatin1String("--local-validation")) {
        return validateSymlinkAndHiddenUpdate(root) ? 0 : 1;
    }
    if (args.size() == 2 && args[1] == QLatin1String("--transfer-suite")) {
        const QString transferRoot = root.filePath(QStringLiteral("transfer"));
        if (!QDir().mkpath(transferRoot)) return 2;
        if (testTransfer(transferRoot, 64) || testTransfer(transferRoot, 256)) return 1;
        return testCancel(transferRoot, 64) || testCancel(transferRoot, 256) ? 1 : 0;
    }
    if (listing) {
        return listingProbe(root);
    }
    if (args.size() == 3 && args[1] == QLatin1String("--transfer-root")) {
        return transferMountedRoot(QDir::fromNativeSeparators(args[2]));
    }
    if (args.size() == 4 && args[1] == QLatin1String("--enospc-overwrite")) {
        return testEnospcOverwrite(QDir::fromNativeSeparators(args[2]), args[3].toLatin1());
    }
    if (args.size() == 2 && args[1] == QLatin1String("--all")) {
        if (!validateSymlinkAndHiddenUpdate(root)) return 1;
        const QString transferRoot = root.filePath(QStringLiteral("transfer"));
        if (!QDir().mkpath(transferRoot) || testTransfer(transferRoot, 64) || testTransfer(transferRoot, 256) || testCancel(transferRoot, 64)
            || testCancel(transferRoot, 256)) return 1;
        return listingProbe(root);
    }
    usage(argv[0]);
    return 2;
}
