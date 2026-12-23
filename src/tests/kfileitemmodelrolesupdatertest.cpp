/*
 * SPDX-FileCopyrightText: 2026 Méven Car <meven@kde.org>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/kfileitemmodelrolesupdater.h"
#include "dolphin_contentdisplaysettings.h"
#include "kitemviews/kfileitemmodel.h"
#include "testdir.h"

#include <KIO/PreviewJob>
#include <KSambaShare>

#include <QScopeGuard>
#include <QTimer>

#include <QSignalSpy>
#include <QTest>

#ifdef Q_OS_MACOS
#include "macos/listedfileitem.h"

#include <KCoreDirLister>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPixmap>
#include <QRegularExpression>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "kitemviews/private/kdirectorycontentscounterworker.h"

class KFileItemModelRolesUpdaterTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testSharesChangedUpdatesOverlays();
    void testDirectoryContentsCounterWorkerDoesNotChangeCwd();
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    void testNetworkDirectoryCountsAreSkipped();
#endif
#ifdef Q_OS_MACOS
    void testMountedNetworkFolderCountIsUnknown();
    void testMountedSmbDirListerLifecycle();
    void testVisibleWatcherSkipsDirectoriesAndFifos();
    void testVisibleWatcherReusesSlotsAfterScrolling();
    void testVisibleWatcherFollowsAtomicReplacement();
    void testViewportChangeReprioritizesPreviews();
    void testMacProtectedHomeDirectoriesDeferAutomaticListing_data();
    void testMacProtectedHomeDirectoriesDeferAutomaticListing();
#endif
    void testAFileThatKeepsChangingGetsItsPreviewOnceItIsQuiet();
    void testFolderItemCountFollowsHiddenFiles_data();
    void testFolderItemCountFollowsHiddenFiles();
};

void KFileItemModelRolesUpdaterTest::testSharesChangedUpdatesOverlays()
{
#ifdef Q_OS_WIN
    QSKIP("KFileItem::overlays() does not look at the samba shares on Windows");
#endif
    TestDir testDir;
    testDir.createDir(QStringLiteral("folder"));

    KFileItemModel model;
    KFileItemModelRolesUpdater updater(&model);
    updater.setRoles({"text", "type"});
    QSignalSpy loadingCompletedSpy(&model, &KFileItemModel::directoryLoadingCompleted);
    model.loadDirectory(testDir.url());
    QVERIFY(loadingCompletedSpy.wait());
    QCOMPARE(model.count(), 1);
    updater.setVisibleIndexRange(0, 1);
    // rolesData() resolved the folder, which connects to KSambaShare.
    QTRY_VERIFY(model.data(0).contains("type"));

    // An overlay that KSambaShare no longer reports, written without the updater seeing it.
    SmallHash data = model.data(0);
    data.insert("iconOverlays", QStringList{QStringLiteral("emblem-shared")});
    model.blockSignals(true);
    model.setData(0, data);
    model.blockSignals(false);

    KSambaShare *const shares = KSambaShare::instance();
    Q_EMIT shares->changed();
    QTRY_VERIFY(!model.data(0).value("iconOverlays").toStringList().contains(QStringLiteral("emblem-shared")));
}

#ifdef Q_OS_MACOS
void KFileItemModelRolesUpdaterTest::testMountedSmbDirListerLifecycle()
{
    const QString mount = QDir::cleanPath(qEnvironmentVariable("DOLPHIN_TEST_REMOTE_MOUNT"));
    if (!QDir::isAbsolutePath(mount)) {
        QSKIP("Set DOLPHIN_TEST_REMOTE_MOUNT to the read-only loopback DolFixture mount");
    }

    const QRegularExpression fixtureSource(QStringLiteral(R"(^//(?:[^/@]+@)?127\.0\.0\.1(?::[0-9]{1,5})?/DolFixture$)"),
                                           QRegularExpression::CaseInsensitiveOption);
    struct statfs *mounts = nullptr;
    const int mountCount = getmntinfo_r_np(&mounts, MNT_NOWAIT);
    bool fixtureMounted = false;
    for (int i = 0; i < mountCount; ++i) {
        const auto &entry = mounts[i];
        if (QFile::decodeName(entry.f_mntonname) == mount && (entry.f_flags & MNT_RDONLY) && std::strcmp(entry.f_fstypename, "smbfs") == 0
            && fixtureSource.match(QFile::decodeName(entry.f_mntfromname)).hasMatch()) {
            fixtureMounted = true;
            break;
        }
    }
    std::free(mounts);
    if (!fixtureMounted) {
        QSKIP("DOLPHIN_TEST_REMOTE_MOUNT must be the read-only loopback DolFixture SMB mount");
    }

    const QUrl fixture = QUrl::fromLocalFile(QDir(mount).filePath(QStringLiteral("fixture")));
    const auto hasFixtureItem = [](const KCoreDirLister &lister) {
        const auto items = lister.items();
        return lister.isFinished() && items.size() == 1
            && items.constFirst().name().normalized(QString::NormalizationForm_C) == QStringLiteral("確認 #100% 🚀.txt");
    };

    {
        KCoreDirLister first;
        KCoreDirLister second;
        QVERIFY(first.openUrl(fixture));
        QVERIFY(!first.isFinished());
        QVERIFY(second.openUrl(fixture));
        QTRY_VERIFY_WITH_TIMEOUT(hasFixtureItem(first) && hasFixtureItem(second), 5000);

        first.setAutoUpdate(false);
        second.setAutoUpdate(false);
        first.setAutoUpdate(true);
        QVERIFY(first.openUrl(fixture, KCoreDirLister::Reload));
        QTRY_VERIFY_WITH_TIMEOUT(hasFixtureItem(first) && hasFixtureItem(second), 5000);
    }

    {
        KCoreDirLister cached;
        QVERIFY(cached.openUrl(fixture));
        QTRY_VERIFY_WITH_TIMEOUT(hasFixtureItem(cached), 5000);

        // With no other lister attached, Reload starts a fresh list job instead of serving the cache.
        QVERIFY(cached.openUrl(fixture, KCoreDirLister::Reload));
        QVERIFY(!cached.isFinished());
    }

    KCoreDirLister reopened;
    QVERIFY(reopened.openUrl(fixture));
    QTRY_VERIFY_WITH_TIMEOUT(hasFixtureItem(reopened), 5000);
}

void KFileItemModelRolesUpdaterTest::testMountedNetworkFolderCountIsUnknown()
{
    const QString mount = qEnvironmentVariable("DOLPHIN_TEST_REMOTE_MOUNT");
    if (mount.isEmpty()) {
        QSKIP("Set DOLPHIN_TEST_REMOTE_MOUNT to the isolated mounted network volume");
    }
    QVERIFY(KDirectoryContentsCounterWorker::isNetworkPath(mount));
    const auto previousMode = ContentDisplaySettings::directorySizeMode();
    ContentDisplaySettings::setDirectorySizeMode(ContentDisplaySettings::EnumDirectorySizeMode::ContentCount);
    const auto restoreMode = qScopeGuard([previousMode] {
        ContentDisplaySettings::setDirectorySizeMode(previousMode);
    });

    KFileItemModel model;
    model.setRoles({"text", "iconName", "type", "size"});
    KFileItemModelRolesUpdater updater(&model);
    updater.setRoles(model.roles());

    QSignalSpy loadingCompleted(&model, &KFileItemModel::directoryLoadingCompleted);
    model.loadDirectory(QUrl::fromLocalFile(mount));
    QVERIFY(loadingCompleted.wait());
    updater.setVisibleIndexRange(0, model.count());

    bool foundFolder = false;
    for (int row = 0; row < model.count(); ++row) {
        if (model.fileItem(row).isDir()) {
            foundFolder = true;
            QTRY_COMPARE(model.data(row).value("size").toInt(), -1);
            QVERIFY(!model.data(row).value("count").isValid());
            QVERIFY(!model.data(row).value("iconName").toString().isEmpty());
            QVERIFY(!model.data(row).value("type").toString().isEmpty());
        }
    }
    QVERIFY(foundFolder);
}

// Count only vnode notification descriptors for this exact test inode.
// KIO and Qt can independently hold a watch on the parent directory.
static int watches(const QString &path)
{
    struct stat target {};
    if (::lstat(QFile::encodeName(path).constData(), &target) != 0) {
        return -1;
    }
    int count = 0;
    const int limit = ::getdtablesize();
    for (int fd = 0; fd < limit; ++fd) {
        const int flags = ::fcntl(fd, F_GETFL);
        struct stat file {};
        if (flags >= 0 && (flags & O_EVTONLY) && ::fstat(fd, &file) == 0 && target.st_dev == file.st_dev && target.st_ino == file.st_ino) {
            ++count;
        }
    }
    return count;
}

void KFileItemModelRolesUpdaterTest::testVisibleWatcherSkipsDirectoriesAndFifos()
{
    TestDir testDir;
    testDir.createDir(QStringLiteral("folder"));
    testDir.createFile(QStringLiteral("regular.txt"), "a");
    const QString fifoPath = testDir.path() + QStringLiteral("/pipe");
    QCOMPARE(::mkfifo(QFile::encodeName(fifoPath).constData(), 0600), 0);

    // Keep both ends connected so even a regressed blocking open can fail this test cleanly.
    const int pipe = ::open(QFile::encodeName(fifoPath).constData(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    QVERIFY(pipe >= 0);
    const auto closePipe = qScopeGuard([pipe] { ::close(pipe); });

    KFileItemModel model;
    model.setRoles({"text", "size", "type"});
    KFileItemModelRolesUpdater updater(&model);
    QSignalSpy loadingCompletedSpy(&model, &KFileItemModel::directoryLoadingCompleted);
    model.loadDirectory(testDir.url());
    QVERIFY(loadingCompletedSpy.wait());
    QCOMPARE(model.count(), 3);

    const QString regularPath = testDir.filePath(QStringLiteral("regular.txt"));
    const QString folderPath = testDir.filePath(QStringLiteral("folder"));
    const int regularIndex = model.index(QUrl::fromLocalFile(regularPath));
    QVERIFY(regularIndex >= 0);
    const int foldersBefore = watches(folderPath);
    QVERIFY(foldersBefore >= 0);
    QCOMPARE(watches(fifoPath), 0);
    updater.setVisibleIndexRange(0, model.count());
    QTRY_VERIFY(watches(regularPath) > 0);
    QCOMPARE(watches(folderPath), foldersBefore);
    QCOMPARE(watches(fifoPath), 0);

    QFile regular(regularPath);
    QVERIFY(regular.open(QIODevice::Append));
    QCOMPARE(regular.write("more"), qint64(4));
    regular.close();
    QTRY_COMPARE_WITH_TIMEOUT(model.data(regularIndex).value("size").toLongLong(), qint64(5), 5000);
}

void KFileItemModelRolesUpdaterTest::testVisibleWatcherReusesSlotsAfterScrolling()
{
    // Hard links let us count every descriptor for the first screen with a
    // single inode comparison. The last item must get a slot on scroll.
    TestDir testDir;
    testDir.createFile(QStringLiteral("a.txt"));
    testDir.createFile(QStringLiteral("z.txt"));
    const auto first = testDir.filePath(QStringLiteral("a.txt"));
    const auto last = testDir.filePath(QStringLiteral("z.txt"));
    for (int i = 0; i < 100; ++i) {
        const auto copy = testDir.filePath(QStringLiteral("a%1.txt").arg(i));
        QCOMPARE(::link(QFile::encodeName(first).constData(), QFile::encodeName(copy).constData()), 0);
    }

    KFileItemModel model;
    QSignalSpy loaded(&model, &KFileItemModel::directoryLoadingCompleted);
    model.loadDirectory(testDir.url());
    QVERIFY(loaded.wait());
    QCOMPARE(model.count(), 102);
    QCOMPARE(model.fileItem(101).localPath(), last);
    {
        KFileItemModelRolesUpdater updater(&model);
        updater.setVisibleIndexRange(0, 101);
        QTRY_COMPARE(watches(first), 96);
        QCOMPARE(watches(last), 0);
        updater.setVisibleIndexRange(101, 1);
        QTRY_COMPARE(watches(first), 0);
        QTRY_COMPARE(watches(last), 1);
        updater.setVisibleIndexRange(0, 101);
        QTRY_VERIFY(watches(first) > 0);
    }
    QTRY_COMPARE(watches(first), 0);
    QTRY_COMPARE(watches(last), 0);
}

void KFileItemModelRolesUpdaterTest::testVisibleWatcherFollowsAtomicReplacement()
{
    TestDir dir;
    TestDir staging;
    dir.createFile(QStringLiteral("download.txt"), "old");
    staging.createFile(QStringLiteral("replacement"), "new file");
    const auto path = dir.filePath(QStringLiteral("download.txt"));
    const auto replacement = staging.filePath(QStringLiteral("replacement"));

    KFileItemModel model;
    model.setRoles({"text", "size"});
    KFileItemModelRolesUpdater updater(&model);
    QSignalSpy loaded(&model, &KFileItemModel::directoryLoadingCompleted);
    model.loadDirectory(dir.url());
    QVERIFY(loaded.wait());
    updater.setVisibleIndexRange(0, 1);
    QTRY_COMPARE(watches(path), 1);

    // Replace the inode without inserting a new row or scrolling the view.
    QCOMPARE(::rename(QFile::encodeName(replacement).constData(), QFile::encodeName(path).constData()), 0);
    QTRY_COMPARE(watches(path), 1);
    QFile growing(path);
    QVERIFY(growing.open(QIODevice::Append));
    QCOMPARE(growing.write("+"), qint64(1));
    QVERIFY(growing.flush());
    QTRY_COMPARE(model.data(0).value("size").toLongLong(), qint64(9));
}

void KFileItemModelRolesUpdaterTest::testViewportChangeReprioritizesPreviews()
{
    constexpr int itemCount = 40;
    TestDir dir;
    QImage image(96, 96, QImage::Format_RGB32);
    for (int i = 0; i < itemCount; ++i) {
        image.fill(QColor::fromHsv(i * 7, 200, 230));
        QVERIFY(image.save(dir.filePath(QStringLiteral("%1.png").arg(i, 2, 10, QLatin1Char('0')))));
    }

    KFileItemModel model;
    model.setRoles({"text", "type"});
    KFileItemModelRolesUpdater updater(&model);
    updater.setPaused(true);
    updater.setPreviewsShown(true);
    updater.setIconSize(QSize(64, 64));
    QSignalSpy loaded(&model, &KFileItemModel::directoryLoadingCompleted);
    model.loadDirectory(dir.url());
    QVERIFY(loaded.wait());
    QCOMPARE(model.count(), itemCount);

    QList<int> previewOrder;
    connect(&model, &KFileItemModel::itemsChanged, this, [&](const KItemRangeList &ranges, const QSet<QByteArray> &roles) {
        if (!roles.contains("iconPixmap")) {
            return;
        }
        for (const auto &range : ranges) {
            for (int i = range.index; i < range.index + range.count; ++i) {
                if (!model.data(i).value("iconPixmap").value<QPixmap>().isNull() && !previewOrder.contains(i)) {
                    previewOrder.append(i);
                    if (previewOrder.size() == 1) {
                        // Move after the initial batch has started supplying previews.
                        QTimer::singleShot(0, &updater, [&updater] {
                            updater.setVisibleIndexRange(itemCount - 1, 1);
                        });
                    }
                }
            }
        }
    });

    updater.setMaximumVisibleItems(4);
    updater.setVisibleIndexRange(0, 1);
    updater.setPaused(false);
    QTRY_COMPARE_WITH_TIMEOUT(previewOrder.size(), itemCount, 15000);
    // The initial batch completes, then the new viewport takes precedence over queued items.
    const qsizetype lastVisible = previewOrder.indexOf(itemCount - 1);
    QVERIFY(lastVisible >= 8);
    QVERIFY(lastVisible < previewOrder.indexOf(itemCount / 2));
}

void KFileItemModelRolesUpdaterTest::testMacProtectedHomeDirectoriesDeferAutomaticListing_data()
{
    QTest::addColumn<bool>("showPreviews");
    QTest::newRow("details") << false;
    QTest::newRow("folder-previews") << true;
}

void KFileItemModelRolesUpdaterTest::testMacProtectedHomeDirectoriesDeferAutomaticListing()
{
    QFETCH(bool, showPreviews);
    const auto plugins = KIO::PreviewJob::defaultPlugins();
    if (showPreviews && !plugins.contains(QStringLiteral("directorythumbnail"))) {
        QSKIP("The folder preview test requires the directorythumbnail plugin");
    }

    TestDir home;
    QVERIFY(home.isValid());
    const QString homePath = QDir(home.path()).canonicalPath();
    QVERIFY(!homePath.isEmpty());
    const auto previousHome = qgetenv("HOME");
    const auto restoreHome = qScopeGuard([previousHome] {
        if (previousHome.isNull()) {
            qunsetenv("HOME");
        } else {
            qputenv("HOME", previousHome);
        }
    });
    QVERIFY(qputenv("HOME", QFile::encodeName(homePath)));
    QCOMPARE(QDir::homePath(), homePath);

    // Match just the top-level folders, including their macOS data-volume spelling.
    QVERIFY(Dolphin::isProtectedHomeFolder(homePath + QStringLiteral("/documents/")));
    QVERIFY(Dolphin::isProtectedHomeFolder(QStringLiteral("/System/Volumes/Data") + homePath + QStringLiteral("/Music")));
    QVERIFY(!Dolphin::isProtectedHomeFolder(homePath + QStringLiteral("/Projects/Documents")));
    QVERIFY(!Dolphin::isProtectedHomeFolder(homePath + QStringLiteral("-copy/Desktop")));

    const QStringList protectedNames{QStringLiteral("Desktop"),
                                     QStringLiteral("Documents"),
                                     QStringLiteral("Downloads"),
                                     QStringLiteral("Music"),
                                     QStringLiteral("Pictures"),
                                     QStringLiteral("Movies")};
    const auto ordinaryName = QStringLiteral("Downloads archive");
    const auto childName = QStringLiteral("example.png");
    QImage image(96, 96, QImage::Format_RGB32);
    image.fill(Qt::red);
    const QDir homeDir(homePath);
    const auto urlFor = [&homeDir](const QString &relativePath) {
        return QUrl::fromLocalFile(homeDir.filePath(relativePath));
    };
    for (const auto &name : protectedNames + QStringList{ordinaryName}) {
        home.createDir(name);
        QVERIFY(image.save(homeDir.filePath(name + QLatin1Char('/') + childName), "PNG"));
    }

    const auto relativeLink = QStringLiteral("Relative link");
    const auto absoluteLink = QStringLiteral("Absolute link");
    const auto relativeTarget = QStringLiteral("./Desktop");
    const auto absoluteTarget = homeDir.filePath(QStringLiteral("Documents"));
    QCOMPARE(::symlink(QFile::encodeName(relativeTarget).constData(), QFile::encodeName(homeDir.filePath(relativeLink)).constData()), 0);
    QCOMPARE(::symlink(QFile::encodeName(absoluteTarget).constData(), QFile::encodeName(homeDir.filePath(absoluteLink)).constData()), 0);
    const auto protectedRows = protectedNames + QStringList{relativeLink, absoluteLink};

    const auto previousMode = ContentDisplaySettings::directorySizeMode();
    ContentDisplaySettings::setDirectorySizeMode(ContentDisplaySettings::EnumDirectorySizeMode::ContentCount);
    const auto restoreMode = qScopeGuard([previousMode] {
        ContentDisplaySettings::setDirectorySizeMode(previousMode);
    });

    QSet<QUrl> automaticListRequests;
    KFileItemModel model;
    model.setRoles({"text", "iconName", "size", "isExpandable", "isExpanded", "expandedParentsCount"});
    KFileItemModelRolesUpdater updater(&model);
    updater.setPaused(true);
    updater.setRoles(model.roles());
    updater.setIconSize(QSize(64, 64));
    updater.setEnabledPlugins(plugins);
    updater.setPreviewsShown(showPreviews);

    // Record entry into the in-progress state even when the job finishes before a poll.
    connect(&model, &KFileItemModel::itemsChanged, this, [&](const KItemRangeList &ranges, const QSet<QByteArray> &roles) {
        if (!roles.contains("size")) {
            return;
        }
        for (const auto &range : ranges) {
            for (int i = range.index; i < range.index + range.count; ++i) {
                if (model.data(i).value("size").toInt() == -2) {
                    automaticListRequests.insert(model.url(i));
                }
            }
        }
    });
    QSignalSpy loaded(&model, &KFileItemModel::directoryLoadingCompleted);
    model.loadDirectory(QUrl::fromLocalFile(homePath));
    QVERIFY(loaded.count() > 0 || loaded.wait());
    QCOMPARE(model.count(), protectedRows.size() + 1);
    QCOMPARE(model.fileItem(urlFor(relativeLink)).entry().stringValue(KIO::UDSEntry::UDS_LINK_DEST), relativeTarget);
    QCOMPARE(model.fileItem(urlFor(absoluteLink)).entry().stringValue(KIO::UDSEntry::UDS_LINK_DEST), absoluteTarget);
    updater.setVisibleIndexRange(0, model.count());
    updater.setPaused(false);

    const auto ordinaryUrl = urlFor(ordinaryName);
    const int ordinaryRow = model.index(ordinaryUrl);
    QVERIFY(ordinaryRow >= 0);
    QTRY_COMPARE(model.data(ordinaryRow).value("count").toInt(), 1);
    if (showPreviews) {
        QTRY_VERIFY(!model.data(ordinaryRow).value("iconPixmap").value<QPixmap>().isNull());
    }

    for (const auto &name : protectedRows) {
        const auto url = urlFor(name);
        const int row = model.index(url);
        QVERIFY(row >= 0);
        QTRY_COMPARE(model.data(row).value("size").toInt(), -1);
        QVERIFY(!model.data(row).value("count").isValid());
        QVERIFY(model.isExpandable(row));
        if (showPreviews) {
            QTRY_VERIFY(model.data(row).contains("iconPixmap"));
            QVERIFY(model.data(row).value("iconPixmap").value<QPixmap>().isNull());

            // A hover request initializes the sequence role before it queues a preview job.
            QVERIFY(!model.data(row).contains("hoverSequencePixmaps"));
            updater.setHoverSequenceState(url, 1);
            QVERIFY(!model.data(row).contains("hoverSequencePixmaps"));
        }
    }
    QCOMPARE(automaticListRequests, QSet<QUrl>{ordinaryUrl});
    if (showPreviews) {
        QVERIFY(!model.data(ordinaryRow).contains("hoverSequencePixmaps"));
        updater.setHoverSequenceState(ordinaryUrl, 1);
        QVERIFY(model.data(ordinaryRow).contains("hoverSequencePixmaps"));
        updater.setHoverSequenceState(QUrl(), 0);
    }

    updater.setPaused(true);
    const int desktopRow = model.index(urlFor(QStringLiteral("Desktop")));
    QVERIFY(model.setExpanded(desktopRow, true));
    const auto desktopChild = urlFor(QStringLiteral("Desktop/") + childName);
    QTRY_VERIFY(model.index(desktopChild) >= 0);
    QCOMPARE(model.expandedParentsCount(model.index(desktopChild)), 1);

    loaded.clear();
    model.loadDirectory(urlFor(QStringLiteral("Documents")));
    QVERIFY(loaded.count() > 0 || loaded.wait());
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.url(0), urlFor(QStringLiteral("Documents/") + childName));

    if (!showPreviews) {
        KDirectoryContentsCounterWorker worker;
        QSignalSpy result(&worker, &KDirectoryContentsCounterWorker::result);
        worker.countDirectoryContents(homePath, KDirectoryContentsCounterWorker::NoOptions, 10);
        QCOMPARE(result.size(), 1);
        QCOMPARE(result.first().at(1).toInt(), protectedRows.size() + 1);
        QCOMPARE(result.first().at(2).toLongLong(), -1);

        result.clear();
        worker.countDirectoryContents(ordinaryUrl.toLocalFile(), KDirectoryContentsCounterWorker::NoOptions, 10);
        const QFileInfo ordinaryChild(homeDir.filePath(ordinaryName + QLatin1Char('/') + childName));
        QCOMPARE(result.size(), 1);
        QCOMPARE(result.first().at(1).toInt(), 1);
        QCOMPARE(result.first().at(2).toLongLong(), ordinaryChild.size());
    }
}
#endif

void KFileItemModelRolesUpdaterTest::testAFileThatKeepsChangingGetsItsPreviewOnceItIsQuiet()
{
    // A file that is being downloaded changes about every 500 ms. Its preview used to be
    // generated again for each change, which kept a worker busy for the whole download. Another
    // file that changes once in the meantime still gets its preview at once.
    TestDir testDir;
    testDir.createFile(QStringLiteral("growing.txt"), "start\n");
    testDir.createFile(QStringLiteral("other.txt"), "other\n");

    KFileItemModel model;
    model.setRoles({"text", "size"});
    KFileItemModelRolesUpdater updater(&model);
    updater.setEnabledPlugins(KIO::PreviewJob::availablePlugins());
    updater.setIconSize(QSize(128, 128));
    updater.setPreviewsShown(true);
    QSignalSpy loadingCompletedSpy(&model, &KFileItemModel::directoryLoadingCompleted);
    model.loadDirectory(testDir.url());
    QVERIFY(loadingCompletedSpy.wait());
    QCOMPARE(model.count(), 2);
    updater.setVisibleIndexRange(0, model.count());
    QTRY_VERIFY(model.data(model.index(QUrl::fromLocalFile(testDir.path() + QStringLiteral("/growing.txt")))).contains("iconPixmap"));
    QTRY_VERIFY(model.data(model.index(QUrl::fromLocalFile(testDir.path() + QStringLiteral("/other.txt")))).contains("iconPixmap"));

    QHash<QString, int> previews;
    QHash<QString, int> sizeReports;
    connect(&model, &KFileItemModel::itemsChanged, this, [&](const KItemRangeList &ranges, const QSet<QByteArray> &roles) {
        for (const KItemRange &range : ranges) {
            for (int i = range.index; i < range.index + range.count; ++i) {
                if (roles.contains("iconPixmap")) {
                    ++previews[model.fileItem(i).name()];
                }
                if (roles.contains("size")) {
                    ++sizeReports[model.fileItem(i).name()];
                }
            }
        }
    });

    QFile growing(testDir.path() + QStringLiteral("/growing.txt"));
    QVERIFY(growing.open(QIODevice::Append));
    QTimer writer;
    writer.setInterval(100);
    connect(&writer, &QTimer::timeout, this, [&growing]() {
        growing.write("more data\n");
        growing.flush();
    });
    writer.start();
    QTRY_VERIFY_WITH_TIMEOUT(sizeReports.value(QStringLiteral("growing.txt")) >= 3, 10000);

    QFile other(testDir.path() + QStringLiteral("/other.txt"));
    QVERIFY(other.open(QIODevice::Append));
    other.write("changed once\n");
    other.close();
    QTRY_COMPARE_WITH_TIMEOUT(previews.value(QStringLiteral("other.txt")), 1, 1500);

    const int reportsBefore = sizeReports.value(QStringLiteral("growing.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(sizeReports.value(QStringLiteral("growing.txt")) >= reportsBefore + 3, 10000);
    writer.stop();
    // The first change is resolved at once, the others wait until the file is quiet.
    QVERIFY2(previews.value(QStringLiteral("growing.txt")) <= 1, qPrintable(QString::number(previews.value(QStringLiteral("growing.txt")))));
    const int whileWriting = previews.value(QStringLiteral("growing.txt"));
    QTRY_COMPARE_WITH_TIMEOUT(previews.value(QStringLiteral("growing.txt")), whileWriting + 1, 5000);
}

void KFileItemModelRolesUpdaterTest::testFolderItemCountFollowsHiddenFiles_data()
{
    QTest::addColumn<bool>("showHiddenFiles");
    QTest::addColumn<int>("expectedCount");

    QTest::newRow("hidden files shown") << true << 3;
    QTest::newRow("hidden files not shown") << false << 1;
}

void KFileItemModelRolesUpdaterTest::testFolderItemCountFollowsHiddenFiles()
{
    // With "Show number of items", a folder shows how many items it holds. The hidden items
    // count only when the view shows hidden files, see BUG 528198.
    QFETCH(bool, showHiddenFiles);
    QFETCH(int, expectedCount);

    const auto previousMode = ContentDisplaySettings::directorySizeMode();
    ContentDisplaySettings::setDirectorySizeMode(ContentDisplaySettings::EnumDirectorySizeMode::ContentCount);
    const auto restoreMode = qScopeGuard([previousMode] {
        ContentDisplaySettings::setDirectorySizeMode(previousMode);
    });

    TestDir testDir;
    testDir.createFile(QStringLiteral("folder/visible.txt"));
    testDir.createFile(QStringLiteral("folder/.hidden.txt"));
    testDir.createDir(QStringLiteral("folder/.hiddenfolder"));

    KFileItemModel model;
    model.setShowHiddenFiles(showHiddenFiles);
    KFileItemModelRolesUpdater updater(&model);
    updater.setRoles({"text", "size"});
    QSignalSpy loadingCompletedSpy(&model, &KFileItemModel::directoryLoadingCompleted);
    model.loadDirectory(testDir.url());
    QVERIFY(loadingCompletedSpy.wait());
    QCOMPARE(model.count(), 1);
    updater.setVisibleIndexRange(0, 1);

    QTRY_COMPARE(model.data(0).value("count").toInt(), expectedCount);
}

void KFileItemModelRolesUpdaterTest::testDirectoryContentsCounterWorkerDoesNotChangeCwd()
{
#ifdef Q_OS_WIN
    QSKIP("fts is not used on Windows");
#endif
    TestDir testDir;
    testDir.createDir(QStringLiteral("dir1/dir2/dir3"));
    testDir.createFile(QStringLiteral("dir1/dir2/dir3/file1.txt"), "content1");
    testDir.createFile(QStringLiteral("dir1/file2.txt"), "content2");

    const QString initialCwd = QDir::currentPath();

    KDirectoryContentsCounterWorker worker;
    QSignalSpy resultSpy(&worker, &KDirectoryContentsCounterWorker::result);
    QSignalSpy intermediateSpy(&worker, &KDirectoryContentsCounterWorker::intermediateResult);

    QString intermediateCwd;
    connect(&worker, &KDirectoryContentsCounterWorker::intermediateResult, this, [&intermediateCwd]() {
        intermediateCwd = QDir::currentPath();
    });

    worker.countDirectoryContents(testDir.url().toLocalFile(), KDirectoryContentsCounterWorker::NoOptions, 10);

    QCOMPARE(resultSpy.count(), 1);
    const QList<QVariant> arguments = resultSpy.takeFirst();
    QCOMPARE(arguments.at(1).toInt(), 1); // 1 item directly inside testDir (dir1)
    if (!intermediateCwd.isEmpty()) {
        QCOMPARE(intermediateCwd, initialCwd);
    }
    QCOMPARE(QDir::currentPath(), initialCwd);
}

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
void KFileItemModelRolesUpdaterTest::testNetworkDirectoryCountsAreSkipped()
{
#ifdef Q_OS_MACOS
    const QString remote = qEnvironmentVariable("DOLPHIN_TEST_REMOTE_MOUNT");
    if (remote.isEmpty()) {
        QSKIP("Set DOLPHIN_TEST_REMOTE_MOUNT to a mounted network volume");
    }
    QVERIFY(KDirectoryContentsCounterWorker::isNetworkPath(remote));
    QVERIFY(KDirectoryContentsCounterWorker::isNetworkPath(remote + QStringLiteral("/child")));
    QVERIFY(!KDirectoryContentsCounterWorker::isNetworkPath(remote + QStringLiteral("-not-a-mount")));
#else
    QVERIFY(KDirectoryContentsCounterWorker::isNetworkPath(QStringLiteral("\\\\server\\share\\folder")));
    QVERIFY(KDirectoryContentsCounterWorker::isNetworkPath(QStringLiteral("//server/share/folder")));
    const QString remote = QStringLiteral(R"(\\unavailable-server.invalid\share)");
#endif
    QVERIFY(!KDirectoryContentsCounterWorker::isNetworkPath(QDir::tempPath()));

    KDirectoryContentsCounterWorker worker;
    QSignalSpy resultSpy(&worker, &KDirectoryContentsCounterWorker::result);
    QSignalSpy finishedSpy(&worker, &KDirectoryContentsCounterWorker::finished);
    worker.countDirectoryContents(remote, KDirectoryContentsCounterWorker::NoOptions, 1);
    QCOMPARE(resultSpy.count(), 1);
    QCOMPARE(resultSpy.first().at(1).toInt(), -1);
    QCOMPARE(finishedSpy.count(), 1);
}
#endif

QTEST_MAIN(KFileItemModelRolesUpdaterTest)

#include "kfileitemmodelrolesupdatertest.moc"
