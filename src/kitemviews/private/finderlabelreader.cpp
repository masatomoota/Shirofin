// SPDX-License-Identifier: GPL-2.0-or-later
#include "finderlabelreader.h"

#include "finderlabelbatch.h"
#include "finderlabeldata.h"

#include <QDir>
#include <QFile>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <array>

#ifdef Q_OS_MACOS
#include "macos/macfilelabel.h"
#include "macos/mountedsmb.h"
#elif defined(Q_OS_WIN)
#include <qt_windows.h>
#elif defined(Q_OS_LINUX)
#include <KIO/Global>
#include <KIO/TransferJob>
#include <sys/xattr.h>
#endif

namespace
{
constexpr int maxBytes = 16384;
constexpr int batchTimeout = 1800;

#ifdef Q_OS_WIN
QByteArray readStream(const QString &path, const QString &name)
{
    const QString stream = path + QLatin1Char(':') + name;
    // Open only the named stream, including on directories. Do not recall
    // offline data or follow a reparse point to a different file.
    const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(stream.utf16()),
                                    GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr,
                                    OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL,
                                    nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return {};
    }
    LARGE_INTEGER length{};
    DWORD count = 0;
    QByteArray data;
    if (GetFileSizeEx(file, &length) && length.QuadPart > 0 && length.QuadPart <= maxBytes) {
        data.resize(length.QuadPart);
        if (!ReadFile(file, data.data(), DWORD(data.size()), &count, nullptr) || count != DWORD(data.size())) {
            data.clear();
        }
    }
    CloseHandle(file);
    return data;
}

int nativeColor(const QString &localPath)
{
    const QString path = QDir::toNativeSeparators(localPath);
    if (path.startsWith(QStringLiteral("\\\\?\\")) || path.startsWith(QStringLiteral("\\\\.\\")) || path.indexOf(QLatin1Char(':'), 2) >= 0) {
        return 0;
    }
    const DWORD attrs = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
    // Opening an entry marked RECALL_ON_OPEN may itself fetch remote data.
    constexpr DWORD recallOnOpen = 0x00040000;
    constexpr DWORD recallOnDataAccess = 0x00400000;
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & recallOnOpen)) {
        return 0;
    }
    if (attrs & (FILE_ATTRIBUTE_OFFLINE | recallOnDataAccess)) {
        // Dropbox can keep a folder's tag streams locally while its children
        // are online-only. Never enumerate the folder or read a file's contents.
        if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || path.size() < 3 || path.at(1) != QLatin1Char(':') || path.at(2) != QLatin1Char('\\')) {
            return 0;
        }
        const auto drive = path.left(3).toStdWString();
        if (GetDriveTypeW(drive.c_str()) != DRIVE_FIXED) {
            return 0;
        }
        if (const auto color = FinderLabelData::fromTags(readStream(path, QStringLiteral("com.dropbox.apple.metadata._kMDItemUserTags")))) {
            return color;
        }
        return FinderLabelData::fromFinderInfo(readStream(path, QStringLiteral("com.dropbox.apple.FinderInfo")));
    }
    // Dropbox uses a dot for the colon. macOS maps it to SFM U+F022 on SMB.
    for (const auto &key : {QStringLiteral("com.apple.metadata\uf022_kMDItemUserTags"), QStringLiteral("com.dropbox.apple.metadata._kMDItemUserTags")}) {
        if (const auto color = FinderLabelData::fromTags(readStream(path, key))) {
            return color;
        }
    }
    for (const auto &key : {QStringLiteral("AFP_AfpInfo"), QStringLiteral("com.dropbox.apple.FinderInfo")}) {
        if (const auto color = FinderLabelData::fromFinderInfo(readStream(path, key))) {
            return color;
        }
    }
    return 0;
}
#elif defined(Q_OS_LINUX)
int nativeColor(const QString &localPath)
{
    const auto path = QFile::encodeName(localPath);
    std::array<char, maxBytes + 1> buf;
    const auto attr = [&](const char *key, bool samba = false) -> QByteArrayView {
        auto n = lgetxattr(path.constData(), key, buf.data(), buf.size());
        // Samba streams_xattr appends a NUL byte outside the stream.
        if (samba && n > 0 && buf[n - 1] == '\0') {
            --n;
        }
        return n > 0 && n <= maxBytes ? QByteArrayView(buf.data(), n) : QByteArrayView{};
    };
    for (const char *key : {"user.com.dropbox.apple.metadata:_kMDItemUserTags", "user.com.apple.metadata:_kMDItemUserTags"}) {
        if (const auto color = FinderLabelData::fromTags(attr(key))) {
            return color;
        }
    }
    if (const auto color = FinderLabelData::fromTags(attr("user.DosStream.com.apple.metadata\xef\x80\xa2_kMDItemUserTags:$DATA", true))) {
        return color;
    }
    for (const char *key : {"user.com.dropbox.apple.FinderInfo", "user.com.apple.FinderInfo"}) {
        if (const auto color = FinderLabelData::fromFinderInfo(attr(key))) {
            return color;
        }
    }
    return FinderLabelData::fromFinderInfo(attr("user.DosStream.AFP_AfpInfo:$DATA", true));
}
#endif
#ifdef Q_OS_LINUX
// Desktop SMB URLs are not local paths. Use the existing KIO session and
// request only named streams of listed entries, never the default data stream.
class SmbLabelBatch final : public QObject
{
public:
    SmbLabelBatch(QObject *context, QList<QUrl> urls, FinderLabelReader::Result done)
        : QObject(context)
        , m_urls(std::move(urls))
        , m_colors(m_urls.size(), 0)
        , m_done(std::move(done))
    {
        m_deadline.setSingleShot(true);
        connect(&m_deadline, &QTimer::timeout, this, [this]() {
            finish(true);
        });
        m_deadline.start(batchTimeout);
        next();
    }

    ~SmbLabelBatch() override
    {
        cancelJob();
    }

private:
    void cancelJob()
    {
        if (m_job) {
            m_job->disconnect(this);
            m_job->kill(KJob::Quietly);
            m_job = nullptr;
        }
    }

    void finish(bool failed)
    {
        m_deadline.stop();
        cancelJob();
        m_colors.resize(m_index);
        deleteLater();
        auto done = std::move(m_done);
        done(m_colors, failed ? FinderLabelReader::retryAfterTimeout : 0);
    }

    void next()
    {
        if (m_index == m_urls.size()) {
            finish(false);
            return;
        }
        auto stream = m_urls.at(m_index).adjusted(QUrl::StripTrailingSlash);
        stream.setPath(stream.path() + (m_info ? QStringLiteral(":AFP_AfpInfo") : QStringLiteral(":com.apple.metadata\uf022_kMDItemUserTags")));
        m_data.clear();
        m_job = KIO::get(stream, KIO::Reload, KIO::HideProgressInfo);
        m_job->setUiDelegate(nullptr);
        m_job->setRedirectionHandlingEnabled(false);
        m_job->addMetaData(QStringLiteral("no-auth-prompt"), QStringLiteral("true"));
        connect(m_job, &KIO::TransferJob::redirection, this, [this]() {
            finish(true);
        });
        connect(m_job, &KIO::TransferJob::data, this, [this](KIO::Job *, const QByteArray &data) {
            if (data.size() > maxBytes - m_data.size()) {
                cancelJob();
                // Bound even a malicious stream. Still try FinderInfo
                // when the modern tag list alone exceeded the limit.
                if (m_info) {
                    m_colors[m_index++] = 0;
                }
                m_info = !m_info;
                next();
                return;
            }
            m_data.append(data);
        });
        connect(m_job, &KJob::result, this, [this](KJob *job) {
            m_job = nullptr;
            // Per-entry ACL and missing-stream errors must not starve
            // subsequent rows. Back off on transport or login failures.
            if (job->error() && job->error() != KIO::ERR_DOES_NOT_EXIST && job->error() != KIO::ERR_ACCESS_DENIED && job->error() != KIO::ERR_IS_DIRECTORY
                && job->error() != KIO::ERR_CANNOT_OPEN_FOR_READING) {
                finish(true);
                return;
            }
            const int color = job->error() ? 0 : (m_info ? FinderLabelData::fromFinderInfo(m_data) : FinderLabelData::fromTags(m_data));
            if (color || m_info) {
                m_colors[m_index++] = color;
                m_info = false;
            } else {
                m_info = true;
            }
            next();
        });
    }

    QList<QUrl> m_urls;
    QList<int> m_colors;
    FinderLabelReader::Result m_done;
    QPointer<KIO::TransferJob> m_job;
    QTimer m_deadline;
    QByteArray m_data;
    qsizetype m_index = 0;
    bool m_info = false;
};
#endif

}

bool FinderLabelReader::supports(const QUrl &url)
{
#ifdef Q_OS_LINUX
    if (url.scheme() == QLatin1String("smb")) {
        // Never probe workgroups, hosts, share roots or special SMB targets.
        const auto path = url.adjusted(QUrl::StripTrailingSlash).path();
        const auto parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        return !url.host().isEmpty() && url.password().isEmpty() && !url.hasQuery() && !url.hasFragment() && parts.size() >= 2
            && !parts.contains(QStringLiteral(".")) && !parts.contains(QStringLiteral("..")) && !path.contains(QLatin1Char(':'))
            && !path.contains(QLatin1Char('\\')) && !path.contains(QChar::Null);
    }
#endif
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    return url.isLocalFile();
#else
    Q_UNUSED(url)
    return false;
#endif
}

void FinderLabelReader::read(QObject *context, const QList<QUrl> &urls, Result done)
{
#ifdef Q_OS_LINUX
    if (!urls.first().isLocalFile()) {
        new SmbLabelBatch(context, urls, std::move(done));
        return;
    }
#endif
    // Serialize directories on a shared mount without probing a path.
    QUrl scope = urls.first().adjusted(QUrl::StripTrailingSlash).adjusted(QUrl::RemoveFilename);
#ifdef Q_OS_MACOS
    struct statfs *mounts = nullptr;
    const int count = getmntinfo_r_np(&mounts, MNT_NOWAIT);
    const auto mount = Dolphin::matchingMountIndex(urls.first().toLocalFile(), count, [mounts](qsizetype i) {
        return QFile::decodeName(mounts[i].f_mntonname);
    });
    if (mount >= 0 && !(mounts[mount].f_flags & MNT_LOCAL)) {
        scope = QUrl::fromLocalFile(QFile::decodeName(mounts[mount].f_mntonname));
    }
    std::free(mounts);
#elif defined(Q_OS_WIN)
    // UNC share or drive letter, including a mapped network drive.
    scope.setPath(scope.path().section(QLatin1Char('/'), 0, 1).toCaseFolded());
#endif
    const auto readColors = [urls](const std::function<void(int)> &report) {
#ifdef Q_OS_MACOS
        MacFileLabel::read(urls, report);
#else
        for (const auto &url : urls) {
            if (QThread::currentThread()->isInterruptionRequested()) {
                break;
            }
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
            report(nativeColor(url.toLocalFile()));
#else
            Q_UNUSED(url)
            report(0);
#endif
        }
#endif
    };
    runBatch(context, scope, batchTimeout, readColors, std::move(done));
}
