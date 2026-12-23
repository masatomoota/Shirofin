// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QFile>
#include <QList>

#include <sys/stat.h>

// Shared by the macOS trash worker and the isolated test. Never scan the
// payload directory for orphans: it can contain another worker's new files.
class MacTrashBatch
{
    struct Identity {
        dev_t device;
        ino_t inode;
        timespec birth;

        bool matches(const QString &path) const
        {
            struct stat current{};
            return ::lstat(QFile::encodeName(path).constData(), &current) == 0 && current.st_dev == device && current.st_ino == inode
                && current.st_birthtimespec.tv_sec == birth.tv_sec && current.st_birthtimespec.tv_nsec == birth.tv_nsec;
        }
    };

    struct Item {
        quint64 trashId;
        QString fileId;
        QString payload;
        QString metadata;
        Identity file;
        Identity info;
    };

    QList<Item> m_items;

public:
    void add(quint64 trashId, const QString &fileId, const QString &payload, const QString &metadata)
    {
        struct stat file{};
        struct stat info{};
        if (::lstat(QFile::encodeName(metadata).constData(), &info) != 0 || !S_ISREG(info.st_mode)
            || ::lstat(QFile::encodeName(payload).constData(), &file) != 0) {
            return; // A .trashinfo reservation can precede the actual move.
        }
        m_items.append(Item{trashId,
                            fileId,
                            payload,
                            metadata,
                            {file.st_dev, file.st_ino, file.st_birthtimespec},
                            {info.st_dev, info.st_ino, info.st_birthtimespec}});
    }

    template<typename Remove>
    bool remove(Remove removePayload) const
    {
        bool ok = true;
        for (const Item &item : m_items) {
            if (!item.info.matches(item.metadata) || !item.file.matches(item.payload)) {
                continue;
            }
            if (!removePayload(item.trashId, item.fileId, item.payload)) {
                ok = false;
                continue;
            }
            if (item.info.matches(item.metadata) && !QFile::remove(item.metadata)) {
                ok = false;
            }
        }
        return ok;
    }
};
