// SPDX-License-Identifier: GPL-2.0-or-later

#include "macfilelabel.h"
#include "mountedsmb.h"

#include <QThread>

#include <QDir>
#include <QFile>
#include <QStringList>
#include <QUrl>

#include <CoreFoundation/CoreFoundation.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/vnode.h>
#include <sys/xattr.h>

namespace
{
int firstColoredTag(const UInt8 *bytes, qsizetype length)
{
    const auto data = CFDataCreateWithBytesNoCopy(nullptr, bytes, length, kCFAllocatorNull);
    if (!data) {
        return 0;
    }
    const auto plist = CFPropertyListCreateWithData(nullptr, data, kCFPropertyListImmutable, nullptr, nullptr);
    CFRelease(data);
    if (!plist) {
        return 0;
    }

    int color = 0;
    if (CFGetTypeID(plist) == CFArrayGetTypeID()) {
        const auto tags = static_cast<CFArrayRef>(plist);
        const auto count = CFArrayGetCount(tags);
        for (CFIndex index = 0; index < count; ++index) {
            const auto value = CFArrayGetValueAtIndex(tags, index);
            if (CFGetTypeID(value) != CFStringGetTypeID()) {
                continue;
            }
            const auto tag = static_cast<CFStringRef>(value);
            const auto tagLength = CFStringGetLength(tag);
            if (tagLength >= 2 && CFStringGetCharacterAtIndex(tag, tagLength - 2) == '\n') {
                const auto digit = CFStringGetCharacterAtIndex(tag, tagLength - 1);
                if (digit >= '1' && digit <= '7') {
                    color = digit - '0';
                    break;
                }
            }
        }
    }
    CFRelease(plist);
    return color;
}

int readPath(const QString &path, const struct statfs *mounts, int count)
{
    // These system paths are aliases for local directories. Reject other
    // symlinks in any part of the path, including races after the first check.
    const bool systemAlias = path.startsWith(QLatin1String("/var/")) || path.startsWith(QLatin1String("/tmp/")) || path.startsWith(QLatin1String("/etc/"));
    const auto absolutePath = QDir::cleanPath(systemAlias ? QStringLiteral("/private") + path : path);
    const auto mount = Dolphin::matchingMountIndex(absolutePath, count, [mounts](qsizetype i) {
        return QFile::decodeName(mounts[i].f_mntonname);
    });
    if (mount >= 0) {
        const auto &fs = mounts[mount];
        if (std::strcmp(fs.f_fstypename, "autofs") == 0 || (!(fs.f_flags & MNT_LOCAL) && std::strcmp(fs.f_fstypename, "smbfs") != 0)) {
            return 0;
        }
    }
    const auto name = QFile::encodeName(absolutePath);
    struct attrlist attributes{};
    attributes.bitmapcount = ATTR_BIT_MAP_COUNT;
    attributes.commonattr = ATTR_CMN_OBJTYPE | ATTR_CMN_FLAGS;
    struct {
        uint32_t length;
        fsobj_type_t type;
        uint32_t flags;
    } info{};
    if (getattrlist(name.constData(), &attributes, &info, sizeof(info), FSOPT_NOFOLLOW_ANY) != 0 || info.length != sizeof(info)
        || (info.type != VREG && info.type != VDIR) || (info.flags & SF_DATALESS)) {
        return 0;
    }

    // A single bounded read avoids allocating from an arbitrary xattr size.
    std::array<UInt8, 16 * 1024> tags;
    const auto size = getxattr(name.constData(), "com.apple.metadata:_kMDItemUserTags", tags.data(), tags.size(), 0, XATTR_NOFOLLOW_ANY);
    if (size > 0 && static_cast<size_t>(size) <= tags.size()) {
        const int color = firstColoredTag(tags.data(), size);
        if (color != 0) {
            return color;
        }
    }

    std::array<unsigned char, 32> finderInfo;
    const auto finderInfoSize = getxattr(name.constData(), XATTR_FINDERINFO_NAME, finderInfo.data(), finderInfo.size(), 0, XATTR_NOFOLLOW_ANY);
    if (finderInfoSize != static_cast<ssize_t>(finderInfo.size())) {
        return 0;
    }
    // Finder flags are a big-endian word at offset 8 for both files and
    // folders. The three label bits (1–3) are in its low byte.
    return (finderInfo[9] & 0x0e) >> 1;
}
}

void MacFileLabel::read(const QList<QUrl> &urls, const std::function<void(int)> &report)
{
    // Use the kernel's mount table without sending a request to any volume.
    struct statfs *mounts = nullptr;
    const int count = getmntinfo_r_np(&mounts, MNT_NOWAIT);
    if (count <= 0) {
        for (qsizetype i = 0; i < urls.size(); ++i) {
            report(0);
        }
        return;
    }

    for (qsizetype i = 0; i < urls.size() && !QThread::currentThread()->isInterruptionRequested(); ++i) {
        report(readPath(urls.at(i).toLocalFile(), mounts, count));
    }
    std::free(mounts);
}
