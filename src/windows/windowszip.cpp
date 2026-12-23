// SPDX-License-Identifier: GPL-2.0-or-later

#include "windowszip.h"

#include <KLocalizedString>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <archive.h>
#include <archive_entry.h>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include <algorithm>
#include <array>
#include <memory>

namespace
{
constexpr qint64 maxExpandedBytes = 256ll * 1024 * 1024 * 1024;
constexpr qsizetype maxPaths = 50000;

bool validComponent(const QString &component)
{
    static const QRegularExpression forbidden(QStringLiteral(R"([\x00-\x1f<>:"|?*])"));
    static const QRegularExpression device(QStringLiteral(R"(^(CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|CLOCK\$|(?:COM|LPT)[0-9¹²³])$)"),
                                           QRegularExpression::CaseInsensitiveOption);
    return !component.isEmpty() && component.size() <= 255 && !component.endsWith(QLatin1Char('.')) && !component.endsWith(QLatin1Char(' '))
        && !component.contains(forbidden) && !component.section(QLatin1Char('.'), 0, 0).trimmed().contains(device);
}

enum class EntryKind {
    Parent,
    Directory,
    File
};

struct Path {
    QString spelling;
    EntryKind kind;
};

QString registerPath(const QDir &stage, QHash<QString, Path> &paths, const QStringList &components, bool directory)
{
    QString relative;
    for (qsizetype i = 0; i < components.size(); ++i) {
        if (!relative.isEmpty()) {
            relative += QLatin1Char('/');
        }
        relative += components.at(i);
        const EntryKind kind = i + 1 < components.size() ? EntryKind::Parent : directory ? EntryKind::Directory : EntryKind::File;
        const QString key = relative.normalized(QString::NormalizationForm_C).toCaseFolded();
        auto existing = paths.find(key);
        if (existing != paths.end()) {
            if (existing->spelling != relative || existing->kind == EntryKind::File || kind == EntryKind::File) {
                return i18nc("@info", "The ZIP contains conflicting paths.");
            }
            if (kind == EntryKind::Directory) {
                existing->kind = kind;
            }
        } else {
            if (paths.size() == maxPaths) {
                return i18nc("@info", "The ZIP contains too many paths.");
            }
            // mkdir must create a new directory, including when an 8.3 alias exists.
            if (kind != EntryKind::File && !stage.mkdir(relative)) {
                return i18nc("@info", "Could not create a folder while extracting the ZIP.");
            }
            paths.insert(key, {relative, kind});
        }
    }
    return {};
}

#ifdef Q_OS_WIN
std::wstring nativePath(const QString &path)
{
    QString native = QDir::toNativeSeparators(path);
    if (!native.startsWith(QStringLiteral("\\\\?\\"))) {
        native =
            native.startsWith(QStringLiteral("\\\\")) ? QString(QStringLiteral("\\\\?\\UNC\\") + native.mid(2)) : QString(QStringLiteral("\\\\?\\") + native);
    }
    return native.toStdWString();
}

// Preserve Windows' download origin for every regular file. Only the named
// stream on the source ZIP is read; archive entries cannot create streams.
bool readZoneIdentifier(const QString &path, QByteArray &zone)
{
    const auto stream = nativePath(path + QStringLiteral(":Zone.Identifier"));
    const HANDLE input = CreateFileW(stream.c_str(),
                                     GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr,
                                     OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL,
                                     nullptr);
    if (input == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_INVALID_NAME || error == ERROR_NOT_SUPPORTED;
    }
    zone.resize(64 * 1024 + 1);
    DWORD bytesRead = 0;
    const bool ok = ReadFile(input, zone.data(), static_cast<DWORD>(zone.size()), &bytesRead, nullptr);
    CloseHandle(input);
    zone.resize(bytesRead);
    return ok && bytesRead <= 64 * 1024;
}

bool writeZoneIdentifier(const QString &path, const QByteArray &zone)
{
    if (zone.isEmpty()) {
        return true;
    }
    const auto stream = nativePath(path + QStringLiteral(":Zone.Identifier"));
    const HANDLE output = CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD bytesWritten = 0;
    const bool ok = WriteFile(output, zone.constData(), static_cast<DWORD>(zone.size()), &bytesWritten, nullptr);
    const bool closed = CloseHandle(output);
    return ok && closed && bytesWritten == static_cast<DWORD>(zone.size());
}
#endif
}

WindowsZip::Result WindowsZip::extract(const QString &archivePath, const std::atomic_bool &cancelled)
{
    if (cancelled.load()) {
        return {};
    }
    const QFileInfo source(archivePath);
    if (!source.isFile()) {
        return {{}, i18nc("@info", "Could not open the ZIP file.")};
    }
    QDir parent = source.absoluteDir();
    const QString base = source.completeBaseName();
    if (!validComponent(base)) {
        return {{}, i18nc("@info", "The ZIP file name cannot be used for the extracted folder.")};
    }

    const std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    if (!reader || archive_read_support_format_zip_seekable(reader.get()) != ARCHIVE_OK) {
        return {{}, i18nc("@info", "Could not start ZIP extraction.")};
    }
#ifdef Q_OS_WIN
    // Legacy Windows ZIPs use the OEM code page. Without an explicit charset the
    // C locale can silently turn each CP932 byte into a separate character.
    // A UTF-8 flag in the ZIP still takes precedence over this fallback.
    const QByteArray charset = "CP" + QByteArray::number(GetOEMCP());
    if (archive_read_set_format_option(reader.get(), "zip", "hdrcharset", charset.constData()) != ARCHIVE_OK) {
        return {{}, i18nc("@info", "Could not start ZIP extraction.")};
    }
    const auto encodedPath = nativePath(source.absoluteFilePath());
    const int opened = archive_read_open_filename_w(reader.get(), encodedPath.c_str(), 64 * 1024);
    QByteArray zone;
    if (opened == ARCHIVE_OK && !readZoneIdentifier(source.absoluteFilePath(), zone)) {
        return {{}, i18nc("@info", "Could not read the ZIP file's Windows security information.")};
    }
#else
    const int opened = archive_read_open_filename(reader.get(), QFile::encodeName(source.absoluteFilePath()).constData(), 64 * 1024);
#endif
    const QString invalidZip = i18nc("@info", "The ZIP file is invalid, incomplete, or unreadable.");
    if (opened != ARCHIVE_OK) {
        return {{}, invalidZip};
    }

    QTemporaryDir staging(parent.filePath(QStringLiteral(".dolphin-extract-XXXXXX")));
    if (!staging.isValid()) {
        return {{}, i18nc("@info", "Could not create a temporary folder beside the ZIP file.")};
    }
    const QDir stage(staging.path());
    QHash<QString, Path> paths;
    qint64 expandedBytes = 0;
    std::array<char, 64 * 1024> buffer;
    while (!cancelled.load()) {
        archive_entry *entry = nullptr;
        const int status = archive_read_next_header(reader.get(), &entry);
        if (status == ARCHIVE_EOF) {
            break;
        }
        if (status != ARCHIVE_OK) {
            return {{}, invalidZip};
        }
        if (archive_entry_is_encrypted(entry) > 0) {
            return {{}, i18nc("@info", "Password-protected ZIP files are not supported.")};
        }
        const auto type = archive_entry_filetype(entry);
        const bool directory = type == AE_IFDIR;
        if ((!directory && type != AE_IFREG) || archive_entry_symlink(entry) || archive_entry_hardlink(entry)) {
            return {{}, i18nc("@info", "The ZIP contains a link or an unsupported file type.")};
        }

        const wchar_t *path = archive_entry_pathname_w(entry);
        if (!path) {
            return {{}, i18nc("@info", "The ZIP contains a path with an unsupported character encoding.")};
        }
        QString name = QString::fromWCharArray(path);
        name.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (directory && name.endsWith(QLatin1Char('/'))) {
            name.chop(1);
        }
        const auto components = name.split(QLatin1Char('/'));
        if (components.size() > 64 || name.size() > 4096 || !std::all_of(components.begin(), components.end(), validComponent)) {
            return {{}, i18nc("@info", "The ZIP contains an unsafe or unsupported path.")};
        }
        if (const QString error = registerPath(stage, paths, components, directory); !error.isEmpty()) {
            return {{}, error};
        }

        const qint64 declaredSize = archive_entry_size(entry);
        if (declaredSize < 0 || (directory && declaredSize != 0)) {
            return {{}, invalidZip};
        }
        if (declaredSize > maxExpandedBytes - expandedBytes) {
            return {{}, i18nc("@info", "The ZIP expands to more than 256 GiB.")};
        }

        const QString outputPath = stage.filePath(name);
        QFile output(outputPath);
        const QString writeError = i18nc("@info", "Could not write a file while extracting the ZIP.");
        if (!directory && !output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            return {{}, writeError};
        }
        qint64 written = 0;
        while (!cancelled.load()) {
            const auto bytes = archive_read_data(reader.get(), buffer.data(), buffer.size());
            if (bytes == 0) {
                break;
            }
            if (bytes < 0 || bytes > declaredSize - written) {
                return {{}, invalidZip};
            }
            if (output.write(buffer.data(), bytes) != bytes) {
                return {{}, writeError};
            }
            written += bytes;
        }
        if (cancelled.load()) {
            return {};
        }
        if (written != declaredSize) {
            return {{}, invalidZip};
        }
        expandedBytes += written;
        if (!directory) {
            if (!output.flush()) {
                return {{}, writeError};
            }
            output.close();
            if (output.error() != QFileDevice::NoError) {
                return {{}, writeError};
            }
#ifdef Q_OS_WIN
            if (!writeZoneIdentifier(outputPath, zone)) {
                return {{}, i18nc("@info", "Could not preserve Windows security information on an extracted file.")};
            }
#endif
        }
    }

    if (cancelled.load()) {
        return {};
    }
    if (archive_read_close(reader.get()) != ARCHIVE_OK) {
        return {{}, invalidZip};
    }
    for (int number = 1; number <= 10000 && !cancelled.load(); ++number) {
        const QString suffix = number == 1 ? QString() : QStringLiteral(" (%1)").arg(number);
        QString stem = base.left(255 - suffix.size());
        if (!stem.isEmpty() && stem.at(stem.size() - 1).isHighSurrogate()) {
            stem.chop(1);
        }
        const QString destination = parent.filePath(stem + suffix);
        bool renamed = false;
        bool occupied = false;
#ifdef Q_OS_WIN
        const auto from = nativePath(stage.absolutePath());
        const auto to = nativePath(destination);
        // Retry transient sharing failures on the same name for up to 3 seconds.
        for (int attempt = 0; !cancelled.load(); ++attempt) {
            renamed = MoveFileExW(from.c_str(), to.c_str(), 0);
            if (renamed) {
                break;
            }
            const DWORD error = GetLastError();
            const QFileInfo existing(destination);
            occupied =
                error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS || (error == ERROR_ACCESS_DENIED && (existing.exists() || existing.isSymLink()));
            const bool transient = error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION || error == ERROR_ACCESS_DENIED;
            if (occupied || !transient || attempt >= 30) {
                break;
            }
            Sleep(100);
        }
#else
        renamed = parent.rename(stage.absolutePath(), destination);
        if (!renamed) {
            const QFileInfo existing(destination);
            occupied = existing.exists() || existing.isSymLink();
        }
#endif
        if (renamed) {
            staging.setAutoRemove(false);
            return {destination, {}};
        }
        if (!occupied && !cancelled.load()) {
            return {{}, i18nc("@info", "Could not move the extracted folder into place.")};
        }
    }
    if (cancelled.load()) {
        return {};
    }
    return {{}, i18nc("@info", "Could not find an unused name for the extracted folder.")};
}
