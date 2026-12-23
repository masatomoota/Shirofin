// SPDX-License-Identifier: GPL-2.0-or-later
#include <KIO/ListJob>
#include <KIO/UDSEntry>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QUrlQuery>

#include <cstdio>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    QTemporaryDir directory(QDir::tempPath() + QStringLiteral("/Dolphin 検索 XXXXXX"));
    if (!directory.isValid()) {
        std::fprintf(stderr, "Could not create a temporary search directory\n");
        return 1;
    }
    if (!QDir(directory.path()).mkdir(QStringLiteral("nested"))) {
        std::fprintf(stderr, "Could not create the nested fixture\n");
        return 1;
    }
    QFile matchFile(directory.filePath(QStringLiteral("nested/search-smoke-match.txt")));
    if (!matchFile.open(QIODevice::WriteOnly)) {
        std::fprintf(stderr, "Could not create the search fixture\n");
        return 1;
    }
    matchFile.close();
    QFile nonMatchFile(directory.filePath(QStringLiteral("unrelated.txt")));
    if (!nonMatchFile.open(QIODevice::WriteOnly)) {
        std::fprintf(stderr, "Could not create the non-match fixture\n");
        return 1;
    }
    nonMatchFile.close();

    QUrl searchUrl(QStringLiteral("filenamesearch:/"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("search"), QStringLiteral("search-smoke-match"));
    query.addQueryItem(QStringLiteral("url"), QUrl::fromLocalFile(directory.path()).toString());
    query.addQueryItem(QStringLiteral("checkContent"), QStringLiteral("no"));
    query.addQueryItem(QStringLiteral("src"), QStringLiteral("internal"));
    searchUrl.setQuery(query);

    bool foundMatch = false;
    bool foundNonMatch = false;
    auto *job = KIO::listDir(searchUrl, KIO::HideProgressInfo);
    QObject::connect(job, &KIO::ListJob::entries, job, [&foundMatch, &foundNonMatch](KIO::Job *, const KIO::UDSEntryList &entries) {
        for (const auto &entry : entries) {
            const QString name = entry.stringValue(KIO::UDSEntry::UDS_NAME);
            foundMatch |= name == QStringLiteral("search-smoke-match.txt");
            foundNonMatch |= name == QStringLiteral("unrelated.txt");
        }
    });
    if (!job->exec()) {
        std::fprintf(stderr, "KIO::listDir failed for the filenamesearch URL: %s\n", qPrintable(job->errorString()));
        return 1;
    }
    if (!foundMatch) {
        std::fprintf(stderr, "The filenamesearch worker returned no matching file\n");
        return 1;
    }
    if (foundNonMatch) {
        std::fprintf(stderr, "The filenamesearch worker returned a file that does not match the query\n");
        return 1;
    }
    std::fprintf(stderr, "filenamesearch KIO::listDir smoke test passed\n");
    return 0;
}
