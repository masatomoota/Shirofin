// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <KDirWatch>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <utility>

#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

// FSEvents can defer writes until close. Observe growing local files with
// vnode notifications. Opening a path must never block the GUI event loop.
class VisibleFileWatcher final : public QObject
{
    struct Watch {
        QString path;
        QPointer<VisibleFileWatcher> owner;
        dispatch_source_t source = nullptr;
        int fd = -1;
        dev_t device = 0;
        ino_t inode = 0;
        off_t size = 0;
        enum class Registration {
            Current,
            Replaced,
            Resized
        };
        Registration registration = Registration::Current;
        int references = 1; // Only touched on the main queue.
    };

public:
    explicit VisibleFileWatcher(QTimer *refreshTimer)
        : QObject(refreshTimer)
        , m_refreshTimer(refreshTimer)
    {
    }

    ~VisibleFileWatcher() override
    {
        for (auto *watch : std::as_const(m_watches)) {
            cancel(watch);
        }
    }

    void update(const QSet<QString> &paths)
    {
        for (auto it = m_watches.begin(); it != m_watches.end();) {
            if (!paths.contains(it.key())) {
                cancel(it.value());
                it = m_watches.erase(it);
            } else {
                ++it;
            }
        }
        for (const QString &path : paths) {
            if (!m_watches.contains(path)) {
                auto *watch = new Watch{path, this};
                m_watches.insert(path, watch);
                s_waiting.append(watch);
            }
        }
        startPending();
    }

private:
    // The model may be stale by the time the worker runs. Recheck the file
    // kind and the online-only flag before open. Never wait for a FIFO peer
    // if another process replaces the file between lstat and open.
    static int openRegularFile(Watch *watch)
    {
        const auto name = QFile::encodeName(watch->path);
        struct stat before{};
        if (::lstat(name.constData(), &before) != 0 || !S_ISREG(before.st_mode) || (before.st_flags & SF_DATALESS)) {
            return -1;
        }
        const int fd = ::open(name.constData(), O_EVTONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        struct stat after{};
        if (fd >= 0
            && (::fstat(fd, &after) != 0 || !S_ISREG(after.st_mode) || (after.st_flags & SF_DATALESS) || before.st_dev != after.st_dev
                || before.st_ino != after.st_ino)) {
            ::close(fd);
            return -1;
        }
        watch->device = after.st_dev;
        watch->inode = after.st_ino;
        watch->size = after.st_size;
        return fd;
    }

    static void startPending()
    {
        // Active includes opens in flight and descriptors awaiting cancellation.
        while (s_active < 96 && s_opening < 4 && !s_waiting.isEmpty()) {
            ++s_active;
            ++s_opening;
            dispatch_async_f(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), s_waiting.takeFirst(), [](void *context) {
                auto *watch = static_cast<Watch *>(context);
                watch->fd = openRegularFile(watch);
                dispatch_async_f(dispatch_get_main_queue(), watch, opened);
            });
        }
    }

    static void opened(void *context)
    {
        --s_opening;
        auto *watch = static_cast<Watch *>(context);
        if (watch->owner && watch->fd >= 0) {
            constexpr auto flags = DISPATCH_VNODE_WRITE | DISPATCH_VNODE_ATTRIB | DISPATCH_VNODE_DELETE | DISPATCH_VNODE_RENAME | DISPATCH_VNODE_REVOKE;
            watch->source = dispatch_source_create(DISPATCH_SOURCE_TYPE_VNODE, watch->fd, flags, dispatch_get_main_queue());
        }
        if (!watch->source) {
            if (watch->owner) {
                watch->owner->m_watches.remove(watch->path);
            }
            finished(watch);
            return;
        }
        dispatch_set_context(watch->source, watch);
        dispatch_source_set_registration_handler_f(watch->source, registered);
        dispatch_source_set_event_handler_f(watch->source, [](void *context) {
            auto *watch = static_cast<Watch *>(context);
            if (!watch->owner) {
                return;
            }
            const auto flags = dispatch_source_get_data(watch->source);
            const auto path = watch->path;
            if (flags & DISPATCH_VNODE_ATTRIB) {
                watch->owner->refreshParent(QFileInfo(path).absolutePath());
            }
            if (flags & (DISPATCH_VNODE_DELETE | DISPATCH_VNODE_RENAME | DISPATCH_VNODE_REVOKE)) {
                // Atomic saves can replace the inode without removing the row.
                // Re-evaluate the visible set after the model has settled.
                invalidate(watch);
            }
            if (!(flags & DISPATCH_VNODE_ATTRIB)) {
                KDirWatch::self()->setDirty(path);
            }
        });
        dispatch_source_set_cancel_handler_f(watch->source, finished);
        dispatch_resume(watch->source);
        startPending();
    }

    static void invalidate(Watch *watch)
    {
        watch->owner->m_refreshTimer->start();
        cancel(watch->owner->m_watches.take(watch->path));
    }

    // A replacement between open() and dispatch source registration produces
    // no event on the new inode. Validate once after registration. Cancellation
    // can close the descriptor meanwhile, so compare only immutable metadata.
    static void registered(void *context)
    {
        auto *watch = static_cast<Watch *>(context);
        if (!watch->owner) {
            return;
        }
        ++watch->references;
        dispatch_async_f(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), watch, [](void *context) {
            auto *watch = static_cast<Watch *>(context);
            struct stat current{};
            const bool same =
                ::lstat(QFile::encodeName(watch->path).constData(), &current) == 0 && current.st_dev == watch->device && current.st_ino == watch->inode;
            if (!same) {
                watch->registration = Watch::Registration::Replaced;
            } else if (current.st_size != watch->size) {
                watch->registration = Watch::Registration::Resized;
            }
            dispatch_async_f(dispatch_get_main_queue(), watch, [](void *context) {
                auto *watch = static_cast<Watch *>(context);
                if (watch->owner && watch->registration == Watch::Registration::Replaced) {
                    invalidate(watch);
                } else if (watch->owner && watch->registration == Watch::Registration::Resized) {
                    KDirWatch::self()->setDirty(watch->path);
                }
                release(watch);
            });
        });
    }

    static void release(Watch *watch)
    {
        if (--watch->references == 0) {
            delete watch;
        }
    }

    // A file-only refresh loses the worker's UF_HIDDEN metadata. Coalesce
    // bursts of attribute changes into a single relisting per parent.
    void refreshParent(const QString &parent)
    {
        if (m_dirtyParents.isEmpty()) {
            QTimer::singleShot(300, this, [this]() {
                const auto parents = std::exchange(m_dirtyParents, {});
                for (const QString &path : parents) {
                    KDirWatch::self()->setDirty(path);
                }
            });
        }
        m_dirtyParents.insert(parent);
    }

    static void cancel(Watch *watch)
    {
        watch->owner.clear();
        if (watch->source) {
            dispatch_source_cancel(watch->source);
            dispatch_release(watch->source);
        } else if (s_waiting.removeOne(watch)) {
            delete watch;
        }
        // An in-flight open owns the request until opened() sees the null owner.
    }

    static void finished(void *context)
    {
        auto *watch = static_cast<Watch *>(context);
        if (watch->fd >= 0) {
            ::close(watch->fd);
        }
        release(watch);
        --s_active;
        startPending();
    }

    // Workers handle file I/O. All bookkeeping stays on the main queue.
    inline static QList<Watch *> s_waiting;
    inline static int s_active = 0;
    inline static int s_opening = 0;
    QTimer *const m_refreshTimer;
    QSet<QString> m_dirtyParents;
    QHash<QString, Watch *> m_watches;
};
