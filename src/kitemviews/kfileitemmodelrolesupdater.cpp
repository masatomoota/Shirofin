/*
 * SPDX-FileCopyrightText: 2011 Peter Penz <peter.penz19@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kfileitemmodelrolesupdater.h"

#ifdef Q_OS_MACOS
#include "macos/listedfileitem.h"
#endif

#ifdef MHOME_KUBUNTU
#include "kubuntu/smbpreview.h"
#endif

#include "dolphindebug.h"
#include "kfileitemmodel.h"
#include "private/finderlabelreader.h"
#include "private/kdirectorycontentscounter.h"
#include "private/kpixmapmodifier.h"

#include <algorithm>
#ifdef Q_OS_MACOS
#include "macos/directoryattributewatcher.h"
#include "macos/visiblefilewatcher.h"
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
#include "private/kdirectorycontentscounterworker.h"
#endif

#include <KConfig>
#include <KConfigGroup>
#include <KIO/ListJob>
#include <KIO/PreviewJob>
#include <KIconLoader>
#include <KIconUtils>
#include <KJobWidgets>
#include <KOverlayIconPlugin>
#include <KPluginMetaData>
#include <KSambaShare>
#include <KSharedConfig>

#include "dolphin_contentdisplaysettings.h"

#if HAVE_BALOO
#include "private/kbaloorolesprovider.h"
#include <Baloo/File>
#include <Baloo/FileMonitor>
#endif

#include <QApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QPluginLoader>
#include <QPointer>
#include <QScopedValueRollback>
#include <QTimer>
#include <chrono>
#ifdef Q_OS_WIN
#include <sys/stat.h>
#endif

using namespace std::chrono_literals;

namespace
{
// A file that changes again within this time, such as one being downloaded, is resolved once it
// has not changed for that long. The directory lister reports a file that is being written
// about every 500 ms.
constexpr auto ChangedItemQuietTime = 2s;
}

// #define KFILEITEMMODELROLESUPDATER_DEBUG

namespace
{
// Maximum time in ms that the KFileItemModelRolesUpdater
// may perform a blocking operation
const int MaxBlockTimeout = 200;

// If the number of items is smaller than ResolveAllItemsLimit,
// the roles of all items will be resolved.
const int ResolveAllItemsLimit = 500;

// Not only the visible area, but up to ReadAheadPages before and after
// this area will be resolved.
const int ReadAheadPages = 5;
}

static bool isOnlineOnly(const KFileItem &item)
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    return item.entry().stringValue(KIO::UDSEntry::UDS_EXTRA_END) == QLatin1String("m-home/online-only");
#else
    Q_UNUSED(item)
    return false;
#endif
}

static bool skipAutomaticPreview(const KFileItem &item)
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    if (isOnlineOnly(item)) {
        return true;
    }
    // SMB mounts and mapped drives can look like file: URLs to KIO. Check
    // the mount before submitting even a cache lookup or a stat to the worker.
    if (item.isLocalFile() && KDirectoryContentsCounterWorker::isNetworkPath(item.localPath())) {
        const KConfigGroup settings(KSharedConfig::openConfig(), QStringLiteral("PreviewSettings"));
        if (item.isDir()) {
            return !settings.readEntry("EnableRemoteFolderThumbnail", false);
        }
        // Only use listing metadata. A size lookup here could itself access the share.
        const auto limit = settings.readEntry<qulonglong>("MaximumRemoteSize", 0);
        const auto size = item.entry().numberValue(KIO::UDSEntry::UDS_SIZE, -1);
        return size <= 0 || static_cast<qulonglong>(size) > limit;
    }
#ifdef Q_OS_MACOS
    if (Dolphin::isProtectedHomeFolder(item)) {
        return true;
    }
#endif
#elif defined(MHOME_KUBUNTU)
    return Dolphin::skipSmbPreview(item);
#else
    Q_UNUSED(item)
#endif
    return false;
}

KFileItemModelRolesUpdater::KFileItemModelRolesUpdater(KFileItemModel *model, QObject *parent)
    : QObject(parent)
    , m_state(Idle)
    , m_previewChangedDuringPausing(false)
    , m_iconSizeChangedDuringPausing(false)
    , m_rolesChangedDuringPausing(false)
    , m_previewShown(false)
    , m_enlargeSmallPreviews(true)
    , m_clearPreviews(false)
    , m_finishedItems()
    , m_model(model)
    , m_iconSize()
    , m_devicePixelRatio(1.0)
    , m_firstVisibleIndex(0)
    , m_lastVisibleIndex(-1)
    , m_maximumVisibleItems(50)
    , m_roles()
    , m_resolvableRoles()
    , m_enabledPlugins()
    , m_pendingSortRoleItems()
    , m_pendingIndexes()
    , m_pendingPreviewItems()
    , m_previewJob()
    , m_hoverSequenceItem()
    , m_hoverSequenceIndex(0)
    , m_hoverSequencePreviewJob(nullptr)
    , m_hoverSequenceNumSuccessiveFailures(0)
    , m_recentlyChangedItemsTimer(nullptr)
    , m_recentlyChangedItems()
    , m_changedItems()
    , m_directoryContentsCounter(nullptr)
#if HAVE_BALOO
    , m_balooFileMonitor(nullptr)
#endif
{
    Q_ASSERT(model);

    const KConfigGroup globalConfig(KSharedConfig::openConfig(), QStringLiteral("PreviewSettings"));
    m_enabledPlugins = globalConfig.readEntry("Plugins", KIO::PreviewJob::defaultPlugins());

    connect(m_model, &KFileItemModel::itemsInserted, this, &KFileItemModelRolesUpdater::slotItemsInserted);
    connect(m_model, &KFileItemModel::itemsRemoved, this, &KFileItemModelRolesUpdater::slotItemsRemoved);
    connect(m_model, &KFileItemModel::itemsChanged, this, &KFileItemModelRolesUpdater::slotItemsChanged);
    connect(m_model, &KFileItemModel::itemsMoved, this, &KFileItemModelRolesUpdater::slotItemsMoved);
    connect(m_model, &KFileItemModel::sortRoleChanged, this, &KFileItemModelRolesUpdater::slotSortRoleChanged);

#ifdef Q_OS_MACOS
    // Directory watches report renames, but not writes to existing files on macOS.
    // Limit file watches to visible local items, and coalesce rapid scrolling.
    m_visibleFileWatchTimer = new QTimer(this);
    auto *watcher = new VisibleFileWatcher(m_visibleFileWatchTimer);
    auto *attributes = new DirectoryAttributeWatcher(this, [this](const QSet<QString> &paths) {
        invalidateMacLabels(paths);
    });
    m_visibleFileWatchTimer->setObjectName(QStringLiteral("visibleFileWatchTimer"));
    m_visibleFileWatchTimer->setSingleShot(true);
    m_visibleFileWatchTimer->setInterval(100);
    const auto schedule = [this]() { m_visibleFileWatchTimer->start(); };
    connect(m_model, &KFileItemModel::itemsInserted, this, schedule);
    connect(m_model, &KFileItemModel::itemsRemoved, this, schedule);
    connect(m_model, &KFileItemModel::itemsMoved, this, schedule);
    connect(m_visibleFileWatchTimer, &QTimer::timeout, this, [this, watcher, attributes]() {
        QSet<QString> paths;
        QSet<QString> directories;
        for (int i = qMax(0, m_firstVisibleIndex); i <= m_lastVisibleIndex && i < m_model->count(); ++i) {
            const auto item = m_model->fileItem(i);
            if (!item.isLocalFile() || item.isLink() || isOnlineOnly(item) || KDirectoryContentsCounterWorker::isNetworkPath(item.localPath())) {
                continue;
            }
            if (item.isRegularFile()) {
                paths.insert(item.localPath());
            } else if (item.isDir() && !Dolphin::isProtectedHomeFolder(item)) {
                directories.insert(item.localPath());
            }
        }
        watcher->update(paths);
        attributes->update(directories, m_roles.contains("macLabel") ? paths : QSet<QString>());
    });

#endif

    m_macLabelTimer = new QTimer(this);
    m_macLabelTimer->setSingleShot(true);
    connect(m_macLabelTimer, &QTimer::timeout, this, &KFileItemModelRolesUpdater::updateMacLabels);
    connect(m_model, &KFileItemModel::directoryRefreshing, this, [this]() {
        invalidateMacLabels();
    });

    m_recentlyChangedItemsTimer = new QTimer(this);
    m_recentlyChangedItemsTimer->setSingleShot(true);
    m_changeClock.start();
    connect(m_recentlyChangedItemsTimer, &QTimer::timeout, this, &KFileItemModelRolesUpdater::resolveRecentlyChangedItems);

    m_resolvableRoles.insert("size");
    m_resolvableRoles.insert("type");
    m_resolvableRoles.insert("isExpandable");
#if HAVE_BALOO
    m_resolvableRoles += KBalooRolesProvider::instance().roles();
#endif

    m_directoryContentsCounter = new KDirectoryContentsCounter(m_model, this);
    connect(m_directoryContentsCounter, &KDirectoryContentsCounter::result, this, &KFileItemModelRolesUpdater::slotDirectoryContentsCountReceived);

    const auto plugins = KPluginMetaData::findPlugins(QStringLiteral("kf6/overlayicon"), {}, KPluginMetaData::AllowEmptyMetaData);
    for (const KPluginMetaData &data : plugins) {
        auto instance = QPluginLoader(data.fileName()).instance();
        auto plugin = qobject_cast<KOverlayIconPlugin *>(instance);
        if (plugin) {
            m_overlayIconsPlugin.append(plugin);
            connect(plugin, &KOverlayIconPlugin::overlaysChanged, this, &KFileItemModelRolesUpdater::slotOverlaysChanged);
        } else {
            // not our/valid plugin, so delete the created object
            delete instance;
        }
    }
}

KFileItemModelRolesUpdater::~KFileItemModelRolesUpdater()
{
    killPreviewJob();
}

void KFileItemModelRolesUpdater::setIconSize(const QSize &size)
{
    if (size != m_iconSize) {
        m_iconSize = size;
        if (m_state == Paused) {
            m_iconSizeChangedDuringPausing = true;
        } else if (m_previewShown) {
            // An icon size change requires the regenerating of
            // all previews
            m_finishedItems.clear();
            startUpdating();
        }
    }
}

QSize KFileItemModelRolesUpdater::iconSize() const
{
    return m_iconSize;
}

void KFileItemModelRolesUpdater::setDevicePixelRatio(qreal devicePixelRatio)
{
    if (m_devicePixelRatio != devicePixelRatio) {
        m_devicePixelRatio = devicePixelRatio;
        if (m_state == Paused) {
            m_iconSizeChangedDuringPausing = true;
        } else if (m_previewShown) {
            // A dpr change requires the regenerating of all previews.
            m_finishedItems.clear();
            startUpdating();
        }
    }
}

qreal KFileItemModelRolesUpdater::devicePixelRatio() const
{
    return m_devicePixelRatio;
}

void KFileItemModelRolesUpdater::setVisibleIndexRange(int index, int count)
{
    if (index < 0) {
        index = 0;
    }
    if (count < 0) {
        count = 0;
    }

    if (index == m_firstVisibleIndex && count == m_lastVisibleIndex - m_firstVisibleIndex + 1) {
        // The range has not been changed
        return;
    }

    m_firstVisibleIndex = index;
    m_lastVisibleIndex = qMin(index + count - 1, m_model->count() - 1);

#ifdef Q_OS_MACOS
    m_visibleFileWatchTimer->start();
    startUpdating(true);
#else
    startUpdating();
#endif
}

void KFileItemModelRolesUpdater::setMaximumVisibleItems(int count)
{
    m_maximumVisibleItems = count;
}

void KFileItemModelRolesUpdater::setPreviewsShown(bool show)
{
    if (show == m_previewShown) {
        return;
    }

    m_previewShown = show;
    if (!show) {
        m_clearPreviews = true;
    }

    updateAllPreviews();
}

bool KFileItemModelRolesUpdater::previewsShown() const
{
    return m_previewShown;
}

void KFileItemModelRolesUpdater::setEnlargeSmallPreviews(bool enlarge)
{
    if (enlarge != m_enlargeSmallPreviews) {
        m_enlargeSmallPreviews = enlarge;
        if (m_previewShown) {
            updateAllPreviews();
        }
    }
}

bool KFileItemModelRolesUpdater::enlargeSmallPreviews() const
{
    return m_enlargeSmallPreviews;
}

void KFileItemModelRolesUpdater::setEnabledPlugins(const QStringList &list)
{
    if (m_enabledPlugins != list) {
        m_enabledPlugins = list;
        if (m_previewShown) {
            updateAllPreviews();
        }
    }
}

void KFileItemModelRolesUpdater::setPaused(bool paused)
{
    if (paused == (m_state == Paused)) {
        return;
    }

    if (paused) {
        m_state = Paused;
        killPreviewJob();
    } else {
        const bool updatePreviews = (m_iconSizeChangedDuringPausing && m_previewShown) || m_previewChangedDuringPausing;
        const bool resolveAll = updatePreviews || m_rolesChangedDuringPausing;
        if (resolveAll) {
            m_finishedItems.clear();
        }

        m_iconSizeChangedDuringPausing = false;
        m_previewChangedDuringPausing = false;
        m_rolesChangedDuringPausing = false;

        if (!m_pendingSortRoleItems.isEmpty()) {
            m_state = ResolvingSortRole;
            resolveNextSortRole();
        } else {
            m_state = Idle;
        }

        startUpdating();
    }
}

void KFileItemModelRolesUpdater::resetFolderPreviews()
{
    SmallHash resetData;
    resetData.insert("iconPixmap", QPixmap());
    resetData.insert("hoverSequencePixmaps", QVariant::fromValue(QVector<QPixmap>()));

    for (int index = 0; index <= m_model->count(); ++index) {
        if (m_model->fileItem(index).isDir()) {
            const auto data = m_model->data(index);
            if (data.contains("iconPixmap") || data.contains("hoverSequencePixmaps")) {
                setModelData(index, resetData);
            }
        }
    }

    updateAllPreviews();
}

void KFileItemModelRolesUpdater::setRoles(const QSet<QByteArray> &roles)
{
    if (m_roles != roles) {
        const QSet<QByteArray> addedRoles = roles - m_roles;
        for (const QByteArray &role : addedRoles) {
            if (m_resolvableRoles.contains(role)) {
                m_finishedItems.clear();
                break;
            }
        }

        m_pendingMacLabelRows.clear();
        m_macLabelRows.clear();
#ifdef Q_OS_MACOS
        if (roles.contains("macLabel") != m_roles.contains("macLabel")) {
            m_visibleFileWatchTimer->start();
        }
#endif
        m_roles = roles;

#if HAVE_BALOO
        // Check whether there is at least one role that must be resolved
        // with the help of Baloo. If this is the case, a (quite expensive)
        // resolving will be done in KFileItemModelRolesUpdater::rolesData() and
        // the role gets watched for changes.
        const KBalooRolesProvider &rolesProvider = KBalooRolesProvider::instance();
        bool hasBalooRole = false;
        QSetIterator<QByteArray> it(roles);
        while (it.hasNext()) {
            const QByteArray &role = it.next();
            if (rolesProvider.roles().contains(role)) {
                hasBalooRole = true;
                break;
            }
        }

        if (hasBalooRole && m_balooConfig.fileIndexingEnabled() && !m_balooFileMonitor) {
            m_balooFileMonitor = new Baloo::FileMonitor(this);
            connect(m_balooFileMonitor, &Baloo::FileMonitor::fileMetaDataChanged, this, &KFileItemModelRolesUpdater::applyChangedBalooRoles);
        } else if (!hasBalooRole && m_balooFileMonitor) {
            delete m_balooFileMonitor;
            m_balooFileMonitor = nullptr;
        }
#endif

        if (m_state == Paused) {
            m_rolesChangedDuringPausing = true;
        } else {
            startUpdating();
        }
    }
}

QSet<QByteArray> KFileItemModelRolesUpdater::roles() const
{
    return m_roles;
}

bool KFileItemModelRolesUpdater::isPaused() const
{
    return m_state == Paused;
}

QStringList KFileItemModelRolesUpdater::enabledPlugins() const
{
    return m_enabledPlugins;
}

void KFileItemModelRolesUpdater::setHoverSequenceState(const QUrl &itemUrl, int seqIdx)
{
    const KFileItem item = m_model->fileItem(itemUrl);

    if (item != m_hoverSequenceItem) {
        killHoverSequencePreviewJob();
    }

    m_hoverSequenceItem = item;
    m_hoverSequenceIndex = seqIdx;

    if (!m_previewShown) {
        return;
    }

    m_hoverSequenceNumSuccessiveFailures = 0;

    loadNextHoverSequencePreview();
}

void KFileItemModelRolesUpdater::slotItemsInserted(const KItemRangeList &itemRanges)
{
    QElapsedTimer timer;
    timer.start();

    // Determine the sort role synchronously for as many items as possible.
    if (m_resolvableRoles.contains(m_model->sortRole())) {
        QList<QUrl> dirsWithAddedItems;

        int insertedCount = 0;
        for (const KItemRange &range : itemRanges) {
            const int lastIndex = insertedCount + range.index + range.count - 1;
            for (int i = insertedCount + range.index; i <= lastIndex; ++i) {
                const auto fileItem = m_model->fileItem(i);
                const auto fileItemParentFolderUrl = fileItem.url().adjusted(QUrl::RemoveFilename);
                if (!dirsWithAddedItems.contains(fileItemParentFolderUrl)) {
                    dirsWithAddedItems.append(fileItemParentFolderUrl);
                }
                if (timer.elapsed() < MaxBlockTimeout) {
                    applySortRole(i);
                } else {
                    m_pendingSortRoleItems.insert(fileItem);
                }
            }
            insertedCount += range.count;
        }

        recountDirectoryItems(dirsWithAddedItems);

        applySortProgressToModel();

        // If there are still items whose sort role is unknown, check if the
        // asynchronous determination of the sort role is already in progress,
        // and start it if that is not the case.
        if (!m_pendingSortRoleItems.isEmpty() && m_state != ResolvingSortRole) {
            killPreviewJob();
            m_state = ResolvingSortRole;
            resolveNextSortRole();
        }
    }

    startUpdating();
}

void KFileItemModelRolesUpdater::slotItemsRemoved(const KItemRangeList &itemRanges)
{
    Q_UNUSED(itemRanges)

    const bool allItemsRemoved = (m_model->count() == 0);

    const auto wasRemoved = [this](const QUrl &url) {
        return m_model->index(url) < 0;
    };
    m_macLabelRows.removeIf([&wasRemoved](const QHash<QUrl, bool>::iterator &row) {
        return wasRemoved(row.key());
    });
    m_pendingMacLabelRows.removeIf(wasRemoved);

#if HAVE_BALOO
    if (m_balooFileMonitor) {
        // Don't let the FileWatcher watch for removed items
        if (allItemsRemoved) {
            m_balooFileMonitor->clear();
        } else {
            QStringList newFileList;
            const QStringList oldFileList = m_balooFileMonitor->files();
            for (const QString &file : oldFileList) {
                if (m_model->index(QUrl::fromLocalFile(file)) >= 0) {
                    newFileList.append(file);
                }
            }
            m_balooFileMonitor->setFiles(newFileList);
        }
    }
#endif

    if (allItemsRemoved) {
        m_state = Idle;

        m_finishedItems.clear();
        m_pendingSortRoleItems.clear();
        m_pendingIndexes.clear();
        m_pendingPreviewItems.clear();
        m_recentlyChangedItems.clear();
        m_lastChangeTimes.clear();
        m_recentlyChangedItemsTimer->stop();
        m_changedItems.clear();
        m_hoverSequenceLoadedItems.clear();

        killPreviewJob();
        if (!m_model->showDirectoriesOnly()) {
            m_directoryContentsCounter->stopWorker();
        }
    } else {
        QList<QUrl> dirsWithDeletedItems;
        // Only remove the items from m_finishedItems. They will be removed
        // from the other sets later on.
        QSet<KFileItem>::iterator it = m_finishedItems.begin();
        while (it != m_finishedItems.end()) {
            if (m_model->index(*it) < 0) {
                // Get the folder path of the file.
                const auto folderUrl = it->url().adjusted(QUrl::RemoveFilename);
                if (!dirsWithDeletedItems.contains(folderUrl)) {
                    dirsWithDeletedItems.append(folderUrl);
                }
                it = m_finishedItems.erase(it);
            } else {
                ++it;
            }
        }

        recountDirectoryItems(dirsWithDeletedItems);

        // Removed items won't have hover previews loaded anymore.
        for (const KItemRange &itemRange : itemRanges) {
            int index = itemRange.index;
            for (int count = itemRange.count; count > 0; --count) {
                const KFileItem item = m_model->fileItem(index);
                m_hoverSequenceLoadedItems.remove(item);
                ++index;
            }
        }

        // The visible items might have changed.
        startUpdating();
    }
}

void KFileItemModelRolesUpdater::slotItemsMoved(KItemRange itemRange, const QList<int> &movedToIndexes)
{
    Q_UNUSED(itemRange)
    Q_UNUSED(movedToIndexes)

    // The visible items might have changed.
    startUpdating();
}

void KFileItemModelRolesUpdater::slotItemsChanged(const KItemRangeList &itemRanges, const QSet<QByteArray> &roles)
{
    // Ignore changes this updater applied itself through setModelData(); they
    // are already resolved and must not trigger another round of resolving.
    if (m_applyingChangesToModel) {
        return;
    }

    if (roles.contains("macLabel")) {
        const auto wasChanged = [this, &itemRanges](const QUrl &url) {
            const int index = m_model->index(url);
            return index < 0
                || std::any_of(
                       itemRanges.cbegin(),
                       itemRanges.cend(),
                       [index](const KItemRange &range) {
                           return index >= range.index && index < range.index + range.count;
                       });
        };
        for (auto row = m_macLabelRows.begin(); row != m_macLabelRows.end(); ++row) {
            if (wasChanged(row.key())) {
                row.value() = true;
            }
        }
        m_pendingMacLabelRows.removeIf(wasChanged);
        scheduleMacLabels();
    }

#ifdef Q_OS_MACOS
    // A refresh may turn an online-only entry into a regular local file,
    // or replace an item without inserting a row. Do not postpone an active scan.
    if (!m_visibleFileWatchTimer->isActive()) {
        m_visibleFileWatchTimer->start();
    }
#endif

    const qint64 now = m_changeClock.elapsed();
    const qint64 quietTime = std::chrono::milliseconds(ChangedItemQuietTime).count();
    bool resolveNow = false;
    for (const KItemRange &itemRange : itemRanges) {
        int index = itemRange.index;
        for (int count = itemRange.count; count > 0; --count) {
            const KFileItem item = m_model->fileItem(index);
            const auto lastChange = m_lastChangeTimes.constFind(item.url());
            const bool changedRecently = lastChange != m_lastChangeTimes.constEnd() && now - *lastChange < quietTime;
            m_lastChangeTimes.insert(item.url(), now);
            if (changedRecently) {
                m_recentlyChangedItems.insert(item);
            } else {
                m_changedItems.insert(item);
                resolveNow = true;
            }
            ++index;
        }
    }

    if (!m_recentlyChangedItems.isEmpty() && !m_recentlyChangedItemsTimer->isActive()) {
        m_recentlyChangedItemsTimer->start(ChangedItemQuietTime);
    }
    if (resolveNow) {
        updateChangedItems();
    }
}

void KFileItemModelRolesUpdater::slotSortRoleChanged(const QByteArray &current, const QByteArray &previous)
{
    Q_UNUSED(current)
    Q_UNUSED(previous)

    if (m_resolvableRoles.contains(current)) {
        m_pendingSortRoleItems.clear();
        m_finishedItems.clear();

        const int count = m_model->count();
        QElapsedTimer timer;
        timer.start();

        // Determine the sort role synchronously for as many items as possible.
        for (int index = 0; index < count; ++index) {
            if (timer.elapsed() < MaxBlockTimeout) {
                applySortRole(index);
            } else {
                m_pendingSortRoleItems.insert(m_model->fileItem(index));
            }
        }

        applySortProgressToModel();

        if (!m_pendingSortRoleItems.isEmpty()) {
            // Trigger the asynchronous determination of the sort role.
            killPreviewJob();
            m_state = ResolvingSortRole;
            resolveNextSortRole();
        }
    } else {
        m_state = Idle;
        m_pendingSortRoleItems.clear();
        applySortProgressToModel();
    }
}

void KFileItemModelRolesUpdater::slotGotPreview(const KFileItem &item, const QImage &image)
{
    if (m_state != PreviewJobRunning) {
        return;
    }

    m_changedItems.remove(item);

    const int index = m_model->index(item);
    if (index < 0) {
        return;
    }

    SmallHash data = rolesData(item, index);
    data.insert("iconPixmap", transformPreviewImage(image));
    data.insert("supportsSequencing", m_previewJob->handlesSequences());

    setModelData(index, data);
    Q_EMIT previewJobFinished(); // For unit testing

    applyResolvedRoles(index, ResolveAll, item);
    m_finishedItems.insert(item);
}

void KFileItemModelRolesUpdater::slotPreviewFailed(const KFileItem &item)
{
    if (m_state != PreviewJobRunning) {
        return;
    }

    m_changedItems.remove(item);

    const int index = m_model->index(item);
    if (index >= 0) {
        SmallHash data;
        data.insert("iconPixmap", QPixmap());

        setModelData(index, data);

        applyResolvedRoles(index, ResolveAll, item);
        m_finishedItems.insert(item);
    }
}

void KFileItemModelRolesUpdater::slotPreviewJobFinished()
{
    m_previewJob = nullptr;

    if (m_state != PreviewJobRunning) {
        return;
    }

    m_state = Idle;

    if (!m_pendingPreviewItems.isEmpty()) {
        startPreviewJob();
    } else {
        if (!m_changedItems.isEmpty()) {
            updateChangedItems();
        }
    }
}

void KFileItemModelRolesUpdater::slotHoverSequenceGotPreview(const KFileItem &item, const QImage &image)
{
    const int index = m_model->index(item);
    if (index < 0) {
        return;
    }

    SmallHash data = m_model->data(index);
    QVector<QPixmap> pixmaps = data["hoverSequencePixmaps"].value<QVector<QPixmap>>();
    const int loadedIndex = pixmaps.size();

    float wap = m_hoverSequencePreviewJob->sequenceIndexWraparoundPoint();
    if (!m_hoverSequencePreviewJob->handlesSequences()) {
        wap = 1.0f;
    }
    if (wap >= 0.0f) {
        data["hoverSequenceWraparoundPoint"] = wap;
        setModelData(index, data);
    }

    // For hover sequence previews we never load index 0, because that's just the regular preview
    // in "iconPixmap". But that means we'll load index 1 even for thumbnailers that don't support
    // sequences, in which case we can just throw away the preview because it's the same as for
    // index 0. Unfortunately we can't find it out earlier :(
    if (wap < 0.0f || loadedIndex < static_cast<int>(wap)) {
        // Add the preview to the model data

        const QPixmap scaledPixmap = transformPreviewImage(image);

        pixmaps.append(scaledPixmap);
        data["hoverSequencePixmaps"] = QVariant::fromValue(pixmaps);

        setModelData(index, data);

        const auto loadedIt = std::find(m_hoverSequenceLoadedItems.begin(), m_hoverSequenceLoadedItems.end(), item);
        if (loadedIt == m_hoverSequenceLoadedItems.end()) {
            m_hoverSequenceLoadedItems.push_back(item);
            trimHoverSequenceLoadedItems();
        }
    }

    m_hoverSequenceNumSuccessiveFailures = 0;
}

void KFileItemModelRolesUpdater::slotHoverSequencePreviewFailed(const KFileItem &item)
{
    const int index = m_model->index(item);
    if (index < 0) {
        return;
    }

    static const int numRetries = 2;

    SmallHash data = m_model->data(index);
    QVector<QPixmap> pixmaps = data["hoverSequencePixmaps"].value<QVector<QPixmap>>();

    qCDebug(DolphinDebug).nospace() << "Failed to generate hover sequence preview #" << pixmaps.size() << " for file " << item.url().toString() << " (attempt "
                                    << (m_hoverSequenceNumSuccessiveFailures + 1) << "/" << (numRetries + 1) << ")";

    if (m_hoverSequenceNumSuccessiveFailures >= numRetries) {
        // Give up and simply duplicate the previous sequence image (if any)

        pixmaps.append(pixmaps.empty() ? QPixmap() : pixmaps.last());
        data["hoverSequencePixmaps"] = QVariant::fromValue(pixmaps);

        if (!data.contains("hoverSequenceWraparoundPoint")) {
            // hoverSequenceWraparoundPoint is only available when PreviewJob succeeds, so unless
            // it has previously succeeded, it's best to assume that it just doesn't handle
            // sequences instead of trying to load the next image indefinitely.
            data["hoverSequenceWraparoundPoint"] = 1.0f;
        }

        m_model->setData(index, data);

        m_hoverSequenceNumSuccessiveFailures = 0;
    } else {
        // Retry

        m_hoverSequenceNumSuccessiveFailures++;
    }

    // Next image in the sequence (or same one if the retry limit wasn't reached yet) will be
    // loaded automatically, because slotHoverSequencePreviewJobFinished() will be triggered
    // even when PreviewJob fails.
}

void KFileItemModelRolesUpdater::slotHoverSequencePreviewJobFinished()
{
    const int index = m_model->index(m_hoverSequenceItem);
    if (index < 0) {
        m_hoverSequencePreviewJob = nullptr;
        return;
    }

    // Since a PreviewJob can only have one associated sequence index, we can only generate
    // one sequence image per job, so we have to start another one for the next index.

    // Load the next image in the sequence
    m_hoverSequencePreviewJob = nullptr;
    loadNextHoverSequencePreview();
}

void KFileItemModelRolesUpdater::resolveNextSortRole()
{
    if (m_state != ResolvingSortRole) {
        return;
    }

    QSet<KFileItem>::iterator it = m_pendingSortRoleItems.begin();
    while (it != m_pendingSortRoleItems.end()) {
        const KFileItem item = *it;
        const int index = m_model->index(item);

        // Continue if the sort role has already been determined for the
        // item, and the item has not been changed recently.
        if (!m_changedItems.contains(item) && m_model->data(index).contains(m_model->sortRole())) {
            it = m_pendingSortRoleItems.erase(it);
            continue;
        }

        applySortRole(index);
        m_pendingSortRoleItems.erase(it);
        break;
    }

    if (!m_pendingSortRoleItems.isEmpty()) {
        applySortProgressToModel();
        QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextSortRole);
    } else {
        m_state = Idle;

        // Prevent that we try to update the items twice.
        disconnect(m_model, &KFileItemModel::itemsMoved, this, &KFileItemModelRolesUpdater::slotItemsMoved);
        applySortProgressToModel();
        connect(m_model, &KFileItemModel::itemsMoved, this, &KFileItemModelRolesUpdater::slotItemsMoved);
        startUpdating();
    }
}

void KFileItemModelRolesUpdater::resolveNextPendingRoles()
{
    if (m_state != ResolvingAllRoles) {
        return;
    }

    while (!m_pendingIndexes.isEmpty()) {
        const int index = m_pendingIndexes.takeFirst();
        const KFileItem item = m_model->fileItem(index);

        if (m_finishedItems.contains(item)) {
            continue;
        }

        applyResolvedRoles(index, ResolveAll);
        m_finishedItems.insert(item);
        m_changedItems.remove(item);
        break;
    }

    if (!m_pendingIndexes.isEmpty()) {
        QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextPendingRoles);
    } else {
        m_state = Idle;

        if (m_clearPreviews) {
            // Only go through the list if there are items which might still have previews.
            if (m_finishedItems.count() != m_model->count()) {
                SmallHash data;
                data.insert("iconPixmap", QPixmap());
                data.insert("hoverSequencePixmaps", QVariant::fromValue(QVector<QPixmap>()));

                for (int index = 0; index <= m_model->count(); ++index) {
                    if (m_model->data(index).contains("iconPixmap") || m_model->data(index).contains("hoverSequencePixmaps")) {
                        setModelData(index, data);
                    }
                }
            }
            m_clearPreviews = false;
        }

        if (!m_changedItems.isEmpty()) {
            updateChangedItems();
        }
    }
}

void KFileItemModelRolesUpdater::resolveRecentlyChangedItems()
{
    const qint64 now = m_changeClock.elapsed();
    const qint64 quietTime = std::chrono::milliseconds(ChangedItemQuietTime).count();
    qint64 nextCheck = quietTime;
    for (auto it = m_recentlyChangedItems.begin(); it != m_recentlyChangedItems.end();) {
        const qint64 quietFor = now - m_lastChangeTimes.value(it->url());
        if (quietFor >= quietTime) {
            m_changedItems.insert(*it);
            it = m_recentlyChangedItems.erase(it);
        } else {
            nextCheck = qMin(nextCheck, quietTime - quietFor);
            ++it;
        }
    }
    // A change after the quiet time counts as a first change again.
    m_lastChangeTimes.removeIf([now, quietTime](const auto &entry) {
        return now - entry.value() >= quietTime;
    });

    if (!m_recentlyChangedItems.isEmpty()) {
        m_recentlyChangedItemsTimer->start(std::chrono::milliseconds(nextCheck));
    }
    updateChangedItems();
}

void KFileItemModelRolesUpdater::applyChangedBalooRoles(const QString &file)
{
#if HAVE_BALOO
    const KFileItem item = m_model->fileItem(QUrl::fromLocalFile(file));

    if (item.isNull()) {
        // itemUrl is not in the model anymore, probably because
        // the corresponding file has been deleted in the meantime.
        return;
    }
    applyChangedBalooRolesForItem(item);
#else
    Q_UNUSED(file)
#endif
}

void KFileItemModelRolesUpdater::applyChangedBalooRolesForItem(const KFileItem &item)
{
#if HAVE_BALOO
    Baloo::File file(item.localPath());
    file.load();

    const KBalooRolesProvider &rolesProvider = KBalooRolesProvider::instance();
    SmallHash data;

    const auto roles = rolesProvider.roles();
    for (const QByteArray &role : roles) {
        // Overwrite all the role values with an empty QVariant, because the roles
        // provider doesn't overwrite it when the property value list is empty.
        // See bug 322348
        data.insert(role, QVariant());
    }

    const SmallHash roleValues = rolesProvider.roleValues(file, m_roles);
    for (const auto &[key, value] : roleValues) {
        data.insert(key, value);
    }

    const int index = m_model->index(item);
    setModelData(index, data);
#else
#ifndef Q_CC_MSVC
    Q_UNUSED(item)
#endif
#endif
}

void KFileItemModelRolesUpdater::slotDirectoryContentsCountReceived(const QString &path, int count, long long size)
{
    const bool getIsExpandableRole = m_roles.contains("isExpandable");
    const bool getSizeRole = m_roles.contains("size");

    if (getSizeRole || getIsExpandableRole) {
        const int index = m_model->index(QUrl::fromLocalFile(path));
        if (index >= 0) {
            SmallHash data;

            if (getSizeRole) {
                data.insert("count", count);
                data.insert("size", QVariant::fromValue(size));
            }
            if (getIsExpandableRole) {
                data.insert("isExpandable", count > 0);
            }

            setModelData(index, data);
        }
    }
}

void KFileItemModelRolesUpdater::startUpdating(bool keepPreviewJob)
{
    if (m_state == Paused) {
        return;
    }

    scheduleMacLabels();

    if (m_finishedItems.count() == m_model->count()) {
        // All roles have been resolved already.
        m_state = Idle;
        return;
    }

    // A viewport change can reprioritize the queued work without killing its active batch.
    if (!keepPreviewJob) {
        killPreviewJob();
    }
    m_pendingIndexes.clear();

    // Determine the icons for the visible items synchronously.
    updateVisibleIcons();

    // A detailed update of the items in and near the visible area
    // only makes sense if sorting is finished.
    if (m_state == ResolvingSortRole) {
        return;
    }

    // Start the preview job or the asynchronous resolving of all roles.
    QList<int> indexes = indexesToResolve();

    if (m_previewShown) {
        m_pendingPreviewItems.clear();
        m_pendingPreviewItems.reserve(indexes.count());

        for (int index : std::as_const(indexes)) {
            const KFileItem item = m_model->fileItem(index);
            if (!m_finishedItems.contains(item)) {
                m_pendingPreviewItems.append(item);
            }
        }

        if (!m_previewJob) {
            startPreviewJob();
        }
    } else {
        m_pendingIndexes = indexes;
        // Trigger the asynchronous resolving of all roles.
        m_state = ResolvingAllRoles;
        QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextPendingRoles);
    }
}

void KFileItemModelRolesUpdater::scheduleMacLabels()
{
    if (m_state != Paused && m_roles.contains("macLabel") && !m_readingMacLabels && (!m_macLabelTimer->isActive() || m_macLabelTimer->remainingTime() > 100)) {
        m_macLabelTimer->start(100);
    }
}

void KFileItemModelRolesUpdater::invalidateMacLabels(const QSet<QString> &paths)
{
    const auto wasChanged = [&paths](const QUrl &url) {
        return paths.isEmpty() || paths.contains(url.toLocalFile());
    };
    m_pendingMacLabelRows.removeIf(wasChanged);
    for (auto row = m_macLabelRows.begin(); row != m_macLabelRows.end(); ++row) {
        if (wasChanged(row.key())) {
            // Keep displaying the last value until a replacement is available.
            row.value() = true;
        }
    }
    scheduleMacLabels();
}

void KFileItemModelRolesUpdater::updateMacLabels()
{
    if (m_state == Paused || !m_roles.contains("macLabel") || m_readingMacLabels) {
        return;
    }

    // Discard values outside the viewport. A tag can change while the row
    // is out of view and its file no longer has a watcher.
    for (auto it = m_macLabelRows.begin(); it != m_macLabelRows.end();) {
        const int index = m_model->index(it.key());
        if (index >= m_firstVisibleIndex && index <= m_lastVisibleIndex) {
            ++it;
            continue;
        }
        it = m_macLabelRows.erase(it);
        SmallHash data;
        data.insert("macLabel", QVariant());
        if (index >= 0) {
            setModelData(index, data);
        }
    }

    const QUrl directory = m_model->directory();
    if (directory == m_labelRetryDirectory && !m_labelRetry.hasExpired()) {
        m_macLabelTimer->start(int(m_labelRetry.remainingTime()));
        return;
    }
    // Mounted network drives also use file: URLs. Never probe the
    // filesystem on the GUI thread to distinguish them from local files.
    constexpr int batchSize = 6;
    QList<QUrl> urls;
    const int last = qMin(m_lastVisibleIndex, m_model->count() - 1);
    for (int index = qMax(0, m_firstVisibleIndex); index <= last && urls.size() < batchSize; ++index) {
        const auto item = m_model->fileItem(index);
        const auto url = item.url();
        if (!m_macLabelRows.value(url, true)) {
            continue;
        }
        if (isOnlineOnly(item)) {
#ifdef Q_OS_WIN
            // Folder tag streams have their own no-recall reader. Use only
            // listing metadata here. Preview and child-count rules stay strict.
            if (!item.isLocalFile() || item.isLink() || item.entry().numberValue(KIO::UDSEntry::UDS_FILE_TYPE) != S_IFDIR) {
                continue;
            }
#else
            continue;
#endif
        }
#ifdef Q_OS_MACOS
        if (Dolphin::isProtectedHomeFolder(item)) {
            continue;
        }
#endif
        if (!url.isLocalFile() && (item.isLink() || (!item.isDir() && !item.isRegularFile()))) {
            continue;
        }
        if (FinderLabelReader::supports(url) && (urls.isEmpty() || urls.first().scheme() == url.scheme())) {
            urls.append(url);
        }
    }
    if (urls.isEmpty()) {
        return;
    }

    m_readingMacLabels = true;
    m_pendingMacLabelRows = QSet<QUrl>(urls.cbegin(), urls.cend());
    FinderLabelReader::read(this, urls, [this, directory, urls](const QList<int> &colors, int retryAfterMs) {
        if (retryAfterMs > 0) {
            m_labelRetryDirectory = directory;
            m_labelRetry = QDeadlineTimer(retryAfterMs);
        }
        for (qsizetype i = 0; i < colors.size(); ++i) {
            const auto &url = urls.at(i);
            if (!m_pendingMacLabelRows.remove(url)) {
                continue;
            }
            const int index = m_model->index(url);
            if (index >= 0 && index >= m_firstVisibleIndex && index <= m_lastVisibleIndex) {
                m_macLabelRows.insert(url, false);
                SmallHash data;
                data.insert("macLabel", colors.at(i));
                setModelData(index, data);
            }
        }
        m_pendingMacLabelRows.clear();
        m_readingMacLabels = false;
        if (!retryAfterMs && m_state != Paused && m_roles.contains("macLabel") && directory == m_model->directory()) {
            // Yield to input between batches without charging the initial
            // scroll debounce again for every six visible rows.
            m_macLabelTimer->start(0);
        } else {
            scheduleMacLabels();
        }
    });
}

void KFileItemModelRolesUpdater::updateVisibleIcons()
{
    int lastVisibleIndex = m_lastVisibleIndex;
    if (lastVisibleIndex <= 0) {
        // Guess a reasonable value for the last visible index if the view
        // has not told us about the real value yet.
        lastVisibleIndex = qMin(m_firstVisibleIndex + m_maximumVisibleItems, m_model->count() - 1);
        if (lastVisibleIndex <= 0) {
            lastVisibleIndex = qMin(200, m_model->count() - 1);
        }
    }

    QElapsedTimer timer;
    timer.start();

    // Try to determine the final icons for all visible items.
    int index;
    for (index = m_firstVisibleIndex; index <= lastVisibleIndex && timer.elapsed() < MaxBlockTimeout; ++index) {
        applyResolvedRoles(index, ResolveFast);
    }

    // KFileItemListView::initializeItemListWidget(KItemListWidget*) will load
    // preliminary icons (i.e., without mime type determination) for the
    // remaining items.
}

void KFileItemModelRolesUpdater::startPreviewJob()
{
    m_state = PreviewJobRunning;

#ifdef Q_OS_MACOS
    // Limit old work after scrolling. KIO can reuse its workers when a batch finishes,
    // while killing a running thumbnail job terminates its worker processes.
    constexpr qsizetype batchSize = 16;
    m_pendingPreviewItems.removeIf([this](const KFileItem &item) {
        return m_finishedItems.contains(item);
    });
    KFileItemList items = m_pendingPreviewItems.first(qMin(batchSize, m_pendingPreviewItems.size()));
    m_pendingPreviewItems.remove(0, items.size());
#else
    KFileItemList items;
    items.swap(m_pendingPreviewItems);
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS) || defined(MHOME_KUBUNTU)
    const auto offline = std::stable_partition(items.begin(), items.end(), [](const KFileItem &item) {
        return !skipAutomaticPreview(item);
    });
    for (auto it = offline; it != items.end(); ++it) {
        slotPreviewFailed(*it);
    }
    items.erase(offline, items.end());
#endif
    if (items.isEmpty()) {
        QTimer::singleShot(0, this, [this] {
            if (!m_previewJob) {
                slotPreviewJobFinished();
            }
        });
        return;
    }

    KIO::PreviewJob *job = new KIO::PreviewJob(items, cacheSize(), &m_enabledPlugins);
    job->setDevicePixelRatio(m_devicePixelRatio);
    if (job->uiDelegate()) {
        KJobWidgets::setWindow(job, qApp->activeWindow());
    }

    connect(job, &KIO::PreviewJob::generated, this, &KFileItemModelRolesUpdater::slotGotPreview);
    connect(job, &KIO::PreviewJob::failed, this, &KFileItemModelRolesUpdater::slotPreviewFailed);
    connect(job, &KIO::PreviewJob::finished, this, &KFileItemModelRolesUpdater::slotPreviewJobFinished);

    m_previewJob = job;
}

QPixmap KFileItemModelRolesUpdater::transformPreviewImage(const QImage &image)
{
    if (image.isNull()) {
        return QPixmap();
    }

    QImage scaledImage = image;

    if (!image.hasAlphaChannel() && m_iconSize.width() > KIconLoader::SizeSmallMedium && m_iconSize.height() > KIconLoader::SizeSmallMedium) {
        if (m_enlargeSmallPreviews) {
            KPixmapModifier::applyFrame(scaledImage, m_iconSize);
        } else {
            // Assure that small previews don't get enlarged. Instead they
            // should be shown centered within the frame.
            const QSize contentSize = KPixmapModifier::sizeInsideFrame(m_iconSize);
            const bool enlargingRequired = scaledImage.width() < contentSize.width() && scaledImage.height() < contentSize.height();
            if (enlargingRequired) {
                QSize frameSize = scaledImage.size() / scaledImage.devicePixelRatio();
                frameSize.scale(m_iconSize, Qt::KeepAspectRatio);

                QImage largeFrame(frameSize, QImage::Format_ARGB32_Premultiplied);
                largeFrame.fill(Qt::transparent);

                KPixmapModifier::applyFrame(largeFrame, frameSize);

                QPainter painter(&largeFrame);
                painter.drawImage((largeFrame.width() - scaledImage.width() / scaledImage.devicePixelRatio()) / 2,
                                  (largeFrame.height() - scaledImage.height() / scaledImage.devicePixelRatio()) / 2,
                                  scaledImage);
                painter.end();
                scaledImage = largeFrame;
            } else {
                // The image must be shrunk as it is too large to fit into
                // the available icon size
                KPixmapModifier::applyFrame(scaledImage, m_iconSize);
            }
        }
    } else {
        KPixmapModifier::scale(scaledImage, m_iconSize * m_devicePixelRatio);
        scaledImage.setDevicePixelRatio(m_devicePixelRatio);
    }

    QPixmap result = QPixmap::fromImage(scaledImage);
    result.setDevicePixelRatio(scaledImage.devicePixelRatio());
    return result;
}

QSize KFileItemModelRolesUpdater::cacheSize()
{
    // PreviewJob internally caches items always with the size of
    // 128 x 128 pixels or 256 x 256 pixels. A (slow) downscaling is done
    // by PreviewJob if a smaller size is requested. For images KFileItemModelRolesUpdater must
    // do a downscaling anyhow because of the frame, so in this case only the provided
    // cache sizes are requested.
    return (m_iconSize.width() > 128) || (m_iconSize.height() > 128) ? QSize(256, 256) : QSize(128, 128);
}

void KFileItemModelRolesUpdater::loadNextHoverSequencePreview()
{
    if (m_hoverSequenceItem.isNull() || m_hoverSequencePreviewJob || skipAutomaticPreview(m_hoverSequenceItem)) {
        return;
    }

    const int index = m_model->index(m_hoverSequenceItem);
    if (index < 0) {
        return;
    }

    // We generate the next few sequence indices in advance (buffering)
    const int maxSeqIdx = m_hoverSequenceIndex + 5;

    SmallHash data = m_model->data(index);

    if (!data.contains("hoverSequencePixmaps")) {
        // The pixmap at index 0 isn't used ("iconPixmap" will be used instead)
        data.insert("hoverSequencePixmaps", QVariant::fromValue(QVector<QPixmap>() << QPixmap()));
        setModelData(index, data);
    }

    const QVector<QPixmap> pixmaps = data["hoverSequencePixmaps"].value<QVector<QPixmap>>();

    const int loadSeqIdx = pixmaps.size();

    float wap = -1.0f;
    if (data.contains("hoverSequenceWraparoundPoint")) {
        wap = data["hoverSequenceWraparoundPoint"].toFloat();
    }
    if (wap >= 1.0f && loadSeqIdx >= static_cast<int>(wap)) {
        // Reached the wraparound point -> no more previews to load.
        return;
    }

    if (loadSeqIdx > maxSeqIdx) {
        // Wait until setHoverSequenceState() is called with a higher sequence index.
        return;
    }

    KIO::PreviewJob *job = new KIO::PreviewJob({m_hoverSequenceItem}, cacheSize(), &m_enabledPlugins);
    job->setDevicePixelRatio(m_devicePixelRatio);

    job->setSequenceIndex(loadSeqIdx);
    if (job->uiDelegate()) {
        KJobWidgets::setWindow(job, qApp->activeWindow());
    }

    connect(job, &KIO::PreviewJob::generated, this, &KFileItemModelRolesUpdater::slotHoverSequenceGotPreview);
    connect(job, &KIO::PreviewJob::failed, this, &KFileItemModelRolesUpdater::slotHoverSequencePreviewFailed);
    connect(job, &KIO::PreviewJob::finished, this, &KFileItemModelRolesUpdater::slotHoverSequencePreviewJobFinished);

    m_hoverSequencePreviewJob = job;
}

void KFileItemModelRolesUpdater::killHoverSequencePreviewJob()
{
    if (m_hoverSequencePreviewJob) {
        disconnect(m_hoverSequencePreviewJob, &KIO::PreviewJob::generated, this, &KFileItemModelRolesUpdater::slotHoverSequenceGotPreview);
        disconnect(m_hoverSequencePreviewJob, &KIO::PreviewJob::failed, this, &KFileItemModelRolesUpdater::slotHoverSequencePreviewFailed);
        disconnect(m_hoverSequencePreviewJob, &KIO::PreviewJob::finished, this, &KFileItemModelRolesUpdater::slotHoverSequencePreviewJobFinished);
        m_hoverSequencePreviewJob->kill();
        m_hoverSequencePreviewJob = nullptr;
    }
}

void KFileItemModelRolesUpdater::updateChangedItems()
{
    if (m_state == Paused) {
        return;
    }

    if (m_changedItems.isEmpty()) {
        return;
    }

    m_finishedItems -= m_changedItems;

    if (m_resolvableRoles.contains(m_model->sortRole())) {
        m_pendingSortRoleItems += m_changedItems;

        if (m_state != ResolvingSortRole) {
            // Stop the preview job if necessary, and trigger the
            // asynchronous determination of the sort role.
            killPreviewJob();
            m_state = ResolvingSortRole;
            QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextSortRole);
        }

        return;
    }

    QList<int> visibleChangedIndexes;
    QList<int> invisibleChangedIndexes;
    visibleChangedIndexes.reserve(m_changedItems.size());
    invisibleChangedIndexes.reserve(m_changedItems.size());

    auto changedItemsIt = m_changedItems.begin();
    while (changedItemsIt != m_changedItems.end()) {
        const auto &item = *changedItemsIt;
        const int index = m_model->index(item);

        if (index < 0) {
            changedItemsIt = m_changedItems.erase(changedItemsIt);
            continue;
        }
        ++changedItemsIt;

        if (index >= m_firstVisibleIndex && index <= m_lastVisibleIndex) {
            visibleChangedIndexes.append(index);
        } else {
            invisibleChangedIndexes.append(index);
        }
    }

    std::sort(visibleChangedIndexes.begin(), visibleChangedIndexes.end());

    if (m_previewShown) {
        for (int index : std::as_const(visibleChangedIndexes)) {
            m_pendingPreviewItems.append(m_model->fileItem(index));
        }

        for (int index : std::as_const(invisibleChangedIndexes)) {
            m_pendingPreviewItems.append(m_model->fileItem(index));
        }

        if (!m_previewJob) {
            startPreviewJob();
        }
    } else {
        const bool resolvingInProgress = !m_pendingIndexes.isEmpty();
        m_pendingIndexes = visibleChangedIndexes + m_pendingIndexes + invisibleChangedIndexes;
        if (!resolvingInProgress) {
            // Trigger the asynchronous resolving of the changed roles.
            m_state = ResolvingAllRoles;
            QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextPendingRoles);
        }
    }
}

void KFileItemModelRolesUpdater::setModelData(int index, const SmallHash &data)
{
    const QScopedValueRollback<bool> guard(m_applyingChangesToModel, true);
    m_model->setData(index, data);
}

void KFileItemModelRolesUpdater::applySortRole(int index)
{
    SmallHash data;
    const KFileItem item = m_model->fileItem(index);

    if (m_model->sortRole() == "type") {
#ifdef Q_OS_MACOS
        if (Dolphin::useListedFileMetadata(item)) {
            data.insert("type", Dolphin::listedFileType(item, item.entry()));
            setModelData(index, data);
            return;
        }
#endif
        if (!item.isMimeTypeKnown()) {
            item.determineMimeType();
        }

        data.insert("type", item.mimeComment());
    } else if (m_model->sortRole() == "size" && item.isLocalFile() && item.isDir()) {
        startDirectorySizeCounting(item, index);
        return;
    } else {
        // Probably the sort role is a baloo role - just determine all roles.
        data = rolesData(item, index);
    }

    setModelData(index, data);
}

void KFileItemModelRolesUpdater::applySortProgressToModel()
{
    // Inform the model about the progress of the resolved items,
    // so that it can give an indication when the sorting has been finished.
    const int resolvedCount = m_model->count() - m_pendingSortRoleItems.count();
    m_model->emitSortProgress(resolvedCount);
}

bool KFileItemModelRolesUpdater::applyResolvedRoles(int index, ResolveHint hint, const KFileItem &referenceItem)
{
    const KFileItem item = !referenceItem.isNull() && referenceItem.isMimeTypeKnown() ? referenceItem : m_model->fileItem(index);
    const bool resolveAll = (hint == ResolveAll);

#ifdef Q_OS_MACOS
    const bool useListedMetadata = Dolphin::useListedFileMetadata(item);
#else
    constexpr bool useListedMetadata = false;
#endif
    bool iconChanged = false;
    if (!useListedMetadata && resolveAll && (!item.isMimeTypeKnown() || !item.isFinalIconKnown())) {
        item.determineMimeType();
        iconChanged = true;
    } else if (!m_model->data(index).contains("iconName")) {
        iconChanged = true;
    }

    if (iconChanged || resolveAll || m_clearPreviews) {
        if (index < 0) {
            return false;
        }

        SmallHash data;
        if (resolveAll) {
            data = rolesData(item, index);
        }

#ifdef Q_OS_MACOS
        const auto iconName = useListedMetadata ? Dolphin::listedFileIcon(item, item.entry()) : item.iconName();
#else
        const auto iconName = item.iconName();
#endif
        if (!iconName.isEmpty()) {
            data.insert("iconName", iconName);
        }

        if (m_clearPreviews) {
            data.insert("iconPixmap", QPixmap());
            data.insert("hoverSequencePixmaps", QVariant::fromValue(QVector<QPixmap>()));
        }

        setModelData(index, data);
        return true;
    }

    return false;
}

void KFileItemModelRolesUpdater::startDirectorySizeCounting(const KFileItem &item, int index)
{
    if (ContentDisplaySettings::directorySizeMode() == ContentDisplaySettings::EnumDirectorySizeMode::None) {
        return;
    }

#ifdef Q_OS_MACOS
    // Keep the expansion arrow from the listing. Opening its children via
    // an expansion or navigation uses the dir lister, independently of counts.
    if (Dolphin::useListedFileMetadata(item)) {
        resetSizeData(index, -1);
        return;
    }
#endif
    // Set any remote files to unknown size (-1) before checking KFileItem::isSlow().
    if (!item.isLocalFile() || isOnlineOnly(item)) {
        resetSizeData(index, -1);
        return;
    } else {
        resetSizeData(index);
    }

    if (ContentDisplaySettings::directorySizeMode() == ContentDisplaySettings::EnumDirectorySizeMode::ContentCount || item.isSlow()) {
        // fastpath no recursion necessary
        auto data = m_model->data(index);
        if (data.value("size") == -2) {
            // means job already started
            return;
        }

        auto url = item.url();
        if (!item.localPath().isEmpty()) {
            // optimization for desktop:/, trash:/
            url = QUrl::fromLocalFile(item.localPath());
        }

        data.insert("size", -2); // invalid size, -1 means size unknown

        setModelData(index, data);

        // Use KIO flags to exclude dot entries at the source to simplify counting.
        // ExcludeHidden is 0, so hidden entries are listed only when IncludeHidden is set.
        KIO::ListJob::ListFlags flags = KIO::ListJob::ListFlag::ExcludeDotAndDotDot;
        if (m_model->showHiddenFiles()) {
            flags |= KIO::ListJob::ListFlag::IncludeHidden;
        }

        auto listJob = KIO::listDir(url, KIO::HideProgressInfo, flags);
        // A job still counting when this updater goes away is deleted with it, which cancels it in
        // the scheduler and frees its UI delegate. A job that gets to finish deletes itself and
        // leaves the parent on its way out.
        listJob->setParent(this);

        // Define a local counter to accumulate results for THIS specific job instance.
        // Using a shared pointer allows the lambda batches to share and update the same state.
        auto totalCount = std::make_shared<int>(0);

        QObject::connect(listJob,
                         &KIO::ListJob::entries,
                         this,
                         [this, item, totalCount, model = QPointer<KFileItemModel>(m_model)](const KJob *job, const KIO::UDSEntryList &list) {
                             Q_UNUSED(job)
                             if (!model) {
                                 return;
                             }
                             int index = m_model->index(item);
                             if (index < 0) {
                                 return;
                             }

                             // Accumulate entries for this batch into our job-specific counter
                             if (!m_model->showDirectoriesOnly()) {
                                 *totalCount += list.size();
                             } else {
                                 for (const KIO::UDSEntry &entry : list) {
                                     if (entry.isDir()) {
                                         (*totalCount)++;
                                     }
                                 }
                             }

                             const int entryCount = *totalCount;
                             auto data = m_model->data(index);
                             int origCount = data.value("count").toInt();

                             SmallHash newData;
                             QVariant expandable = data.value("isExpandable");
                             if (expandable.isNull() || expandable.toBool() != (entryCount > 0)) {
                                 // if expandable has changed
                                 newData.insert("isExpandable", entryCount > 0);
                             }

                             if (origCount != entryCount) {
                                 newData.insert("count", entryCount);
                             }

                             if (!newData.isEmpty()) {
                                 setModelData(index, newData);
                             }
                         });
        return;
    }

    // Tell m_directoryContentsCounter that we want to count the items
    // inside the directory. The result will be received in slotDirectoryContentsCountReceived.
    const QString path = item.localPath();
    const auto priority = index >= m_firstVisibleIndex && index <= m_lastVisibleIndex ? KDirectoryContentsCounter::PathCountPriority::High
                                                                                      : KDirectoryContentsCounter::PathCountPriority::Normal;

    m_directoryContentsCounter->scanDirectory(path, priority);
}

SmallHash KFileItemModelRolesUpdater::rolesData(const KFileItem &item, int index)
{
    SmallHash data;

    const bool getSizeRole = m_roles.contains("size");
    const bool getIsExpandableRole = m_roles.contains("isExpandable");

    if ((getSizeRole || getIsExpandableRole) && item.isDir()) {
        startDirectorySizeCounting(item, index);
    }

    if (m_roles.contains("extension")) {
        // TODO KF6 use KFileItem::suffix 464722
        data.insert("extension", QFileInfo(item.name()).suffix());
    }

    if (m_roles.contains("type")) {
#ifdef Q_OS_MACOS
        data.insert("type", Dolphin::useListedFileMetadata(item) ? Dolphin::listedFileType(item, item.entry()) : item.mimeComment());
#else
        data.insert("type", item.mimeComment());
#endif
    }

#ifndef Q_OS_WIN
    if (!m_sharesWatched && item.isDir() && !item.localPath().isEmpty()) {
        m_sharesWatched = true;
        connect(KSambaShare::instance(), &KSambaShare::changed, this, &KFileItemModelRolesUpdater::slotSharesChanged);
    }
#endif
    const QStringList overlays = itemOverlays(item);
    if (!overlays.isEmpty()) {
        data.insert("iconOverlays", overlays);
    }

#if HAVE_BALOO
    if (m_balooFileMonitor) {
        m_balooFileMonitor->addFile(item.localPath());
        applyChangedBalooRolesForItem(item);
    }
#endif
    return data;
}

void KFileItemModelRolesUpdater::slotOverlaysChanged(const QUrl &url, const QStringList &)
{
    const KFileItem item = m_model->fileItem(url);
    if (item.isNull()) {
        return;
    }
    const int index = m_model->index(item);
    SmallHash data = m_model->data(index);
    data.insert("iconOverlays", itemOverlays(item));
    m_model->setData(index, data);
}

void KFileItemModelRolesUpdater::slotSharesChanged()
{
    for (int index = 0; index < m_model->count(); ++index) {
        const KFileItem item = m_model->fileItem(index);
        if (!item.isDir() || item.localPath().isEmpty()) {
            continue;
        }
        SmallHash data = m_model->data(index);
        const QStringList overlays = itemOverlays(item);
        if (data.value("iconOverlays").toStringList() == overlays) {
            continue;
        }
        data.insert("iconOverlays", overlays);
        setModelData(index, data);
    }
}

QStringList KFileItemModelRolesUpdater::itemOverlays(const KFileItem &item) const
{
#ifdef Q_OS_MACOS
    if (Dolphin::useListedFileMetadata(item)) {
        const auto entry = item.entry();
        auto overlays = entry.stringValue(KIO::UDSEntry::UDS_ICON_OVERLAY_NAMES).split(QLatin1Char(','), Qt::SkipEmptyParts);
        if (entry.isLink()) {
            overlays.append(QStringLiteral("emblem-symbolic-link"));
        }
        return overlays;
    }
#endif
    QStringList overlays = item.overlays();
    for (KOverlayIconPlugin *it : std::as_const(m_overlayIconsPlugin)) {
        overlays.append(it->getOverlays(item.url()));
    }
    return overlays;
}

void KFileItemModelRolesUpdater::updateAllPreviews()
{
    if (m_state == Paused) {
        m_previewChangedDuringPausing = true;
    } else {
        m_finishedItems.clear();
        startUpdating();
    }
}

void KFileItemModelRolesUpdater::killPreviewJob()
{
    if (m_previewJob) {
        disconnect(m_previewJob, &KIO::PreviewJob::generated, this, &KFileItemModelRolesUpdater::slotGotPreview);
        disconnect(m_previewJob, &KIO::PreviewJob::failed, this, &KFileItemModelRolesUpdater::slotPreviewFailed);
        disconnect(m_previewJob, &KIO::PreviewJob::finished, this, &KFileItemModelRolesUpdater::slotPreviewJobFinished);
        m_previewJob->kill();
        m_previewJob = nullptr;
        m_pendingPreviewItems.clear();
    }
}

QList<int> KFileItemModelRolesUpdater::indexesToResolve() const
{
    const int count = m_model->count();

    QList<int> result;
    result.reserve(qMin(count, (m_lastVisibleIndex - m_firstVisibleIndex + 1) + ResolveAllItemsLimit + (2 * m_maximumVisibleItems)));

    // Add visible items.
    // Resolve files first, their previews are quicker.
    QList<int> visibleDirs;
    for (int i = qMax(0, m_firstVisibleIndex); i <= m_lastVisibleIndex; ++i) {
        const KFileItem item = m_model->fileItem(i);
        if (item.isDir()) {
            visibleDirs.append(i);
        } else {
            result.append(i);
        }
    }

    result.append(visibleDirs);

    // We need a reasonable upper limit for number of items to resolve after
    // and before the visible range. m_maximumVisibleItems can be quite large
    // when using Compact View.
    const int readAheadItems = qMin(ReadAheadPages * m_maximumVisibleItems, ResolveAllItemsLimit / 2);

    // Add items after the visible range.
    const int endExtendedVisibleRange = qMin(m_lastVisibleIndex + readAheadItems, count - 1);
    for (int i = m_lastVisibleIndex + 1; i <= endExtendedVisibleRange; ++i) {
        result.append(i);
    }

    // Add items before the visible range in reverse order.
    const int beginExtendedVisibleRange = qMax(0, m_firstVisibleIndex - readAheadItems);
    for (int i = m_firstVisibleIndex - 1; i >= beginExtendedVisibleRange; --i) {
        result.append(i);
    }

    // Add items on the last page.
    const int beginLastPage = qMax(endExtendedVisibleRange + 1, count - m_maximumVisibleItems);
    for (int i = beginLastPage; i < count; ++i) {
        result.append(i);
    }

    // Add items on the first page.
    const int endFirstPage = qMin(beginExtendedVisibleRange, m_maximumVisibleItems);
    for (int i = 0; i < endFirstPage; ++i) {
        result.append(i);
    }

    // Continue adding items until ResolveAllItemsLimit is reached.
    int remainingItems = ResolveAllItemsLimit - result.count();

    for (int i = endExtendedVisibleRange + 1; i < beginLastPage && remainingItems > 0; ++i) {
        result.append(i);
        --remainingItems;
    }

    for (int i = beginExtendedVisibleRange - 1; i >= endFirstPage && remainingItems > 0; --i) {
        result.append(i);
        --remainingItems;
    }

    return result;
}

void KFileItemModelRolesUpdater::trimHoverSequenceLoadedItems()
{
    static const size_t maxLoadedItems = 20;

    size_t loadedItems = m_hoverSequenceLoadedItems.size();
    while (loadedItems > maxLoadedItems) {
        const KFileItem item = m_hoverSequenceLoadedItems.front();

        m_hoverSequenceLoadedItems.pop_front();
        loadedItems--;

        const int index = m_model->index(item);
        if (index >= 0) {
            SmallHash data = m_model->data(index);
            data["hoverSequencePixmaps"] = QVariant::fromValue(QVector<QPixmap>() << QPixmap());
            m_model->setData(index, data);
        }
    }
}

void KFileItemModelRolesUpdater::resetSizeData(const int index, const int size)
{
    auto data = m_model->data(index);
    data.insert("size", size);
    setModelData(index, data);
}

void KFileItemModelRolesUpdater::recountDirectoryItems(const QList<QUrl> &directories)
{
    for (const auto &dir : directories) {
        auto index = m_model->index(dir);
        if (index < 0) {
            continue;
        }
        auto item = m_model->fileItem(index);
        if (item.isDir()) {
            startDirectorySizeCounting(item, index);
        }
    }
}

#include "moc_kfileitemmodelrolesupdater.cpp"
