// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "finderlabelreader.h"

#include <QMutex>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <memory>

namespace FinderLabelReader
{
constexpr int retryAfterTimeout = 30000;
using Work = std::function<void(const std::function<void(int)> &report)>;

// Called on the GUI thread. Work must capture only its own input values.
inline void runBatch(QObject *context, const QUrl &directory, int timeoutMs, Work work, Result done)
{
    // Never put potentially blocking NAS I/O on Qt's shared pool. A timed-out
    // syscall may still be in the kernel. Bound those threads process-wide
    // and do not join them from the GUI or during view destruction.
    static QSet<QUrl> active;
    if (active.size() >= 4 || active.contains(directory)) {
        done({}, 1000);
        return;
    }
    active.insert(directory);
    struct Progress {
        QMutex lock;
        QList<int> colors;
    };
    auto progress = std::make_shared<Progress>();
    auto *thread = QThread::create([work = std::move(work), progress]() {
        const auto report = [&progress](int color) {
            QMutexLocker guard(&progress->lock);
            progress->colors.append(color);
        };
        work(report);
    });
    auto *deadline = new QTimer(context);
    deadline->setSingleShot(true);
    QObject::connect(context, &QObject::destroyed, thread, &QThread::requestInterruption);
    // The thread object lives on the GUI thread. Keep the slot occupied
    // even if the view has gone away or the deadline has already fired.
    QObject::connect(thread, &QThread::finished, thread, [directory]() {
        active.remove(directory);
    });
    QObject::connect(thread, &QThread::finished, deadline, [deadline, progress, done]() {
        if (deadline->isActive()) {
            deadline->stop();
            deadline->deleteLater();
            done(progress->colors, 0);
        }
    });
    QObject::connect(deadline, &QTimer::timeout, deadline, [deadline, thread, progress, done]() {
        thread->requestInterruption();
        deadline->deleteLater();
        QMutexLocker guard(&progress->lock);
        const auto completed = progress->colors;
        guard.unlock();
        done(completed, retryAfterTimeout);
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    deadline->start(timeoutMs);
    thread->start();
}
}
