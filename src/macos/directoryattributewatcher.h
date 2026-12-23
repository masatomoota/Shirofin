// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <KDirWatch>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <atomic>
#include <functional>
#include <utility>

#include <CoreServices/CoreServices.h>

// Watching every visible directory with open(O_EVTONLY) also opens siblings
// that the user has never entered. FSEvents reports attribute and Finder tag
// changes without a descriptor per directory. Refresh only exact visible paths.
class DirectoryAttributeWatcher final : public QObject
{
public:
    DirectoryAttributeWatcher(QObject *parent, std::function<void(const QSet<QString> &)> labelsChanged)
        : QObject(parent)
        , m_labelsChanged(std::move(labelsChanged))
    {
    }

    ~DirectoryAttributeWatcher() override
    {
        stop();
        dispatch_release(m_queue);
    }

    void update(const QSet<QString> &directories, const QSet<QString> &files)
    {
        if (directories == m_directories && files == m_files) {
            return;
        }
        const auto paths = directories + files;
        if (paths.isEmpty()) {
            stop();
            return;
        }

        auto roots = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
        for (const QString &path : paths) {
            CFStringRef root = path.toCFString();
            CFArrayAppendValue(roots, root);
            CFRelease(root);
        }
        // Start the next stream before retiring the current one.
        auto *snapshot = new Snapshot{this, directories, {}};
        for (const QString &path : paths) {
            snapshot->paths.insert(path.normalized(QString::NormalizationForm_C), path);
        }
        FSEventStreamContext context{};
        context.info = snapshot;
        context.retain = [](const void *info) -> const void * {
            ++static_cast<const Snapshot *>(info)->references;
            return info;
        };
        context.release = releaseSnapshot;
        auto next = FSEventStreamCreate(nullptr, changed, &context, roots, kFSEventStreamEventIdSinceNow, 0.3, kFSEventStreamCreateFlagFileEvents);
        releaseSnapshot(snapshot);
        CFRelease(roots);
        if (!next) {
            stop();
            return;
        }
        FSEventStreamSetDispatchQueue(next, m_queue);
        if (!FSEventStreamStart(next)) {
            FSEventStreamInvalidate(next);
            FSEventStreamRelease(next);
            stop();
            return;
        }
        stop();
        m_directories = directories;
        m_files = files;
        m_stream = next;
    }

private:
    struct Snapshot {
        QPointer<DirectoryAttributeWatcher> owner;
        QSet<QString> directories;
        QHash<QString, QString> paths;
        mutable std::atomic<int> references{1};
    };

    static void releaseSnapshot(const void *info)
    {
        const auto *snapshot = static_cast<const Snapshot *>(info);
        if (--snapshot->references == 0) {
            delete snapshot;
        }
    }

    static void changed(ConstFSEventStreamRef, void *context, size_t count, void *names, const FSEventStreamEventFlags flags[], const FSEventStreamEventId[])
    {
        const auto *snapshot = static_cast<const Snapshot *>(context);
        QSet<QString> parents;
        QSet<QString> labels;
        for (size_t i = 0; i < count; ++i) {
            constexpr auto dropped = kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagKernelDropped | kFSEventStreamEventFlagUserDropped;
            constexpr auto labelChange = kFSEventStreamEventFlagItemXattrMod | kFSEventStreamEventFlagItemFinderInfoMod;
            constexpr auto directoryChange = kFSEventStreamEventFlagItemInodeMetaMod;
            if (flags[i] & dropped) {
                for (const QString &path : snapshot->paths) {
                    labels.insert(path);
                }
                for (const QString &path : snapshot->directories) {
                    parents.insert(QFileInfo(path).absolutePath());
                }
                break;
            }
            if (!(flags[i] & (labelChange | directoryChange))) {
                continue;
            }

            QString path = QFile::decodeName(static_cast<char **>(names)[i]);
            // FSEvents reports /tmp and /var under their physical /private names.
            if (!snapshot->paths.contains(path)
                && (path.startsWith(QLatin1String("/private/var/")) || path.startsWith(QLatin1String("/private/tmp/"))
                    || path.startsWith(QLatin1String("/private/etc/")))) {
                path.remove(0, 8);
            }
            const auto exactPath = snapshot->paths.constFind(path);
            if (exactPath == snapshot->paths.cend()) {
                continue;
            }
            if (flags[i] & labelChange) {
                labels.insert(*exactPath);
            }
            if ((flags[i] & kFSEventStreamEventFlagItemIsDir) && (flags[i] & directoryChange) && snapshot->directories.contains(*exactPath)) {
                parents.insert(QFileInfo(*exactPath).absolutePath());
            }
        }
        // FSEvents is recursive. Ignore descendant activity off the GUI thread.
        if (!parents.isEmpty() || !labels.isEmpty()) {
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [owner = snapshot->owner, parents = std::move(parents), labels = std::move(labels)]() {
                    if (owner && !QCoreApplication::closingDown()) {
                        if (!labels.isEmpty()) {
                            owner->m_labelsChanged(labels);
                        }
                        for (const QString &parent : parents) {
                            KDirWatch::self()->setDirty(parent);
                        }
                    }
                },
                Qt::QueuedConnection);
        }
    }

    void stop()
    {
        if (m_stream) {
            FSEventStreamStop(m_stream);
            // Retire on the callback queue so a callback can never race
            // teardown of its context. The queued job retains its queue.
            dispatch_async_f(m_queue, std::exchange(m_stream, nullptr), [](void *context) {
                const auto stream = static_cast<FSEventStreamRef>(context);
                FSEventStreamInvalidate(stream);
                FSEventStreamRelease(stream);
            });
            m_directories.clear();
            m_files.clear();
        }
    }

    const dispatch_queue_t m_queue = dispatch_queue_create("org.kde.dolphin.directory-attributes", DISPATCH_QUEUE_SERIAL);
    const std::function<void(const QSet<QString> &)> m_labelsChanged;
    QSet<QString> m_directories;
    QSet<QString> m_files;
    FSEventStreamRef m_stream = nullptr;
};
