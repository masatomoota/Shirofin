// SPDX-License-Identifier: LGPL-2.0-or-later
#pragma once

#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <kio/statjob.h>

#include <functional>
#include <memory>
#include <optional>
#include <utility>

// A native directory watch opens the share and can stall even process exit.
// Probe only directories in use, through the same external worker as listDir.
class MacSmbDirectoryWatcher final : public QObject
{
    Q_OBJECT

    struct DirectoryStamp {
        qint64 device;
        qint64 inode;
        qint64 seconds;
        qint64 nanoseconds;
        QString hiddenStamp;

        bool operator==(const DirectoryStamp &) const = default;
    };

public:
    using ListingCheck = std::function<bool(const QUrl &)>;

    MacSmbDirectoryWatcher(QObject *parent, ListingCheck isListing)
        : QObject(parent)
        , m_isListing(std::move(isListing))
    {
    }

    enum class Event {
        Changed,
        Replaced,
        Removed,
        Baseline
    };

    struct Registration {
        quint64 generation;
        QUrl url;
        QUrl path;
        QTimer timer;
        QPointer<KIO::StatJob> job;
        std::optional<DirectoryStamp> stamp;
        bool probeFailed = false;
        bool recheck = false;
        bool sawListing = false;
    };
    using Handle = std::shared_ptr<Registration>;

    Handle add(const QUrl &url, const QString &path, bool polling)
    {
        auto registration = std::make_shared<Registration>();
        registration->generation = ++m_generation;
        registration->url = url;
        registration->path = QUrl::fromLocalFile(path);
        registration->timer.setSingleShot(true);
        connect(&registration->timer, &QTimer::timeout, this, [this, weak = std::weak_ptr(registration)] {
            if (const auto item = weak.lock()) {
                probeDirectory(item);
            }
        });
        setPolling(registration, polling);
        return registration;
    }

    void setPolling(const Handle &item, bool enabled)
    {
        if (!enabled) {
            item->timer.stop();
            if (item->job) {
                item->job->disconnect(this);
                item->job->kill(KJob::Quietly);
                item->job = nullptr;
                --m_running;
            }
        } else if (!item->timer.isActive() && !item->job) {
            item->stamp.reset();
            item->sawListing = false;
            item->timer.start(0);
        }
    }

    void remove(const Handle &item)
    {
        setPolling(item, false);
    }

Q_SIGNALS:
    void directoryChanged(const QUrl &url, quint64 generation, Event event);

private:
    void probeDirectory(const Handle &item)
    {
        // Leave capacity in the file scheduler for actual navigation.
        // In particular, do not reserve a second worker for a pane
        // still waiting for its first listing from a stalled server.
        const bool listing = m_isListing(item->url);
        if (listing || m_running >= 2) {
            item->sawListing |= listing;
            item->timer.start(500);
            return;
        }
        ++m_running;
        auto *job = KIO::stat(item->path,
                              KIO::StatJob::SourceSide,
                              KIO::StatBasic | KIO::StatTimeNsOffset | KIO::StatInode | KIO::StatResolveSymlink,
                              KIO::HideProgressInfo);
        job->setUiDelegate(nullptr);
        job->addMetaData(QStringLiteral("m-home/smb-hidden"), QStringLiteral("stat"));
        item->job = job;
        connect(job, &KJob::result, this, [this, item, job] {
            --m_running;
            item->job = nullptr;
            item->timer.start(3000);
            if (job->error()) {
                item->probeFailed = true;
                // Only a confirmed missing child of a reachable directory
                // is a removal. Keep the view intact on transport errors.
                if (job->error() == KIO::ERR_DOES_NOT_EXIST && item->url == item->path) {
                    Q_EMIT directoryChanged(item->url, item->generation, Event::Removed);
                }
                return;
            }
            const auto &entry = job->statResult();
            const DirectoryStamp stamp{
                entry.numberValue(KIO::UDSEntry::UDS_DEVICE_ID),
                entry.numberValue(KIO::UDSEntry::UDS_INODE),
                entry.numberValue(KIO::UDSEntry::UDS_MODIFICATION_TIME),
                entry.numberValue(KIO::UDSEntry::UDS_MODIFICATION_TIME_NS_OFFSET),
                job->queryMetaData(QStringLiteral("m-home/smb-hidden")),
            };
            const auto previous = std::exchange(item->stamp, stamp);
            const bool recovered = std::exchange(item->probeFailed, false);
            const bool changed = recovered || (previous && *previous != stamp);
            // A client may see the new mtime before the new directory entries.
            // Reconcile once more after the next probe, including on promotion.
            const bool recheck = std::exchange(item->recheck, changed || !previous);
            if (previous && (previous->device != stamp.device || previous->inode != stamp.inode)) {
                Q_EMIT directoryChanged(item->url, item->generation, Event::Replaced);
            } else if (changed || recheck) {
                Q_EMIT directoryChanged(item->url, item->generation, Event::Changed);
            } else if (!previous && !item->sawListing) {
                Q_EMIT directoryChanged(item->url, item->generation, Event::Baseline);
            }
        });
    }

    const ListingCheck m_isListing;
    int m_running = 0;
    quint64 m_generation = 0;
};
