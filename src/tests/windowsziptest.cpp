// SPDX-License-Identifier: GPL-2.0-or-later

#include "../windows/windowszip.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <archive.h>
#include <archive_entry.h>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include <atomic>
#include <memory>
#include <thread>

using namespace Qt::Literals::StringLiterals;

namespace
{
struct Sample {
    QByteArray name;
    QByteArray data;
    int type = AE_IFREG;
};

QByteArray zip(std::initializer_list<Sample> entries, bool deflate = false)
{
    QByteArray bytes(64 * 1024, Qt::Uninitialized);
    size_t used = 0;
    const std::unique_ptr<archive, decltype(&archive_write_free)> writer(archive_write_new(), archive_write_free);
    if (!writer || archive_write_set_format_zip(writer.get()) != ARCHIVE_OK
        || archive_write_set_format_option(writer.get(), "zip", "hdrcharset", "UTF-8") != ARCHIVE_OK
        || (deflate ? archive_write_zip_set_compression_deflate(writer.get()) : archive_write_zip_set_compression_store(writer.get())) != ARCHIVE_OK
        || archive_write_open_memory(writer.get(), bytes.data(), bytes.size(), &used) != ARCHIVE_OK) {
        return {};
    }
    for (const Sample &sample : entries) {
        const std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), archive_entry_free);
        archive_entry_copy_pathname_w(entry.get(), QString::fromUtf8(sample.name).toStdWString().c_str());
        archive_entry_set_filetype(entry.get(), sample.type);
        archive_entry_set_perm(entry.get(), 0755);
        if (sample.type == AE_IFLNK) {
            archive_entry_set_symlink(entry.get(), "../outside");
        }
        archive_entry_set_size(entry.get(), sample.data.size());
        if (archive_write_header(writer.get(), entry.get()) != ARCHIVE_OK
            || (!sample.data.isEmpty() && archive_write_data(writer.get(), sample.data.data(), sample.data.size()) != sample.data.size())) {
            return {};
        }
    }
    if (archive_write_close(writer.get()) != ARCHIVE_OK) {
        return {};
    }
    bytes.resize(used);
    return bytes;
}

bool write(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.flush();
}

QByteArray read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QStringList directoryFiles(const QDir &directory)
{
    return directory.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
}
}

class WindowsZipTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void extractsUnicodeWithExistingDestinations()
    {
        QTemporaryDir sampleDir;
        QVERIFY(sampleDir.isValid());
        const QDir folder(sampleDir.path());
        const QString input = folder.filePath(u"素材.01.ZIP"_s);
        const auto contents = zip({{"nested/file.txt", "data"},
                                   {"nested/", {}, AE_IFDIR},
                                   {u"音源/東京.txt"_s.toUtf8(), "Japanese file name"},
                                   {"empty-folder/", {}, AE_IFDIR},
                                   {"zero.txt", {}}},
                                  true);
        QVERIFY(!contents.isEmpty());
        QVERIFY(write(input, contents));
        QVERIFY(folder.mkdir(u"素材.01"_s));
        QVERIFY(write(folder.filePath(u"素材.01/existing.txt"_s), "keep directory"));
        QVERIFY(write(folder.filePath(u"素材.01 (2)"_s), "keep file"));

        const auto result = WindowsZip::extract(input, false);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        const QDir extracted(folder.filePath(u"素材.01 (3)"_s));
        QCOMPARE(result.directory, extracted.absolutePath());
        QCOMPARE(read(extracted.filePath(u"nested/file.txt"_s)), QByteArray("data"));
        QCOMPARE(read(extracted.filePath(u"音源/東京.txt"_s)), QByteArray("Japanese file name"));
        QVERIFY(QFileInfo(extracted.filePath(u"empty-folder"_s)).isDir());
        QVERIFY(QFileInfo(extracted.filePath(u"zero.txt"_s)).isFile());
        QCOMPARE(read(folder.filePath(u"素材.01/existing.txt"_s)), QByteArray("keep directory"));
        QCOMPARE(read(folder.filePath(u"素材.01 (2)"_s)), QByteArray("keep file"));
        QCOMPARE(read(input), contents);

        const auto second = WindowsZip::extract(input, false);
        QVERIFY2(second.error.isEmpty(), qPrintable(second.error));
        QCOMPARE(second.directory, folder.filePath(u"素材.01 (4)"_s));
        QCOMPARE(directoryFiles(folder).size(), 5);
    }

    void extractsEmptyArchive()
    {
        QTemporaryDir sampleDir;
        QVERIFY(sampleDir.isValid());
        const QDir folder(sampleDir.path());
        const QString input = folder.filePath(u"empty.zip"_s);
        const auto contents = zip({});
        QVERIFY(!contents.isEmpty());
        QVERIFY(write(input, contents));

        const auto result = WindowsZip::extract(input, false);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(result.directory, folder.filePath(u"empty"_s));
        QVERIFY(QFileInfo(result.directory).isDir());
        QVERIFY(directoryFiles(QDir(result.directory)).isEmpty());
    }

    void rejectsUnusableArchives_data()
    {
        QTest::addColumn<QByteArray>("contents");
        QTest::newRow("parent escape") << zip({{"good.txt", "data"}, {"../outside.txt", "fail"}});
        QTest::newRow("backslash parent escape") << zip({{"good.txt", "data"}, {"..\\outside.txt", "fail"}});
        QTest::newRow("absolute") << zip({{"good.txt", "data"}, {"/outside.txt", "fail"}});
        QTest::newRow("UNC") << zip({{"good.txt", "data"}, {"\\\\server\\share\\outside.txt", "fail"}});
        QTest::newRow("drive-relative") << zip({{"good.txt", "data"}, {"C:outside.txt", "fail"}});
        QTest::newRow("stream") << zip({{"good.txt", "data"}, {"good.txt:Zone.Identifier", "fail"}});
        QTest::newRow("device") << zip({{"good.txt", "data"}, {"nested/Com1.txt", "fail"}});
        QTest::newRow("device superscript") << zip({{"good.txt", "data"}, {u"nested/LPT².log"_s.toUtf8(), "fail"}});
        QTest::newRow("trailing dot") << zip({{"good.txt", "data"}, {"trailing.", "fail"}});
        QTest::newRow("trailing space") << zip({{"good.txt", "data"}, {"trailing ", "fail"}});
        QTest::newRow("link") << zip({{"good.txt", "data"}, {"shortcut", {}, AE_IFLNK}});
        QTest::newRow("exact duplicate") << zip({{"good.txt", "data"}, {"good.txt", "fail"}});
        QTest::newRow("case duplicate") << zip({{"good.txt", "data"}, {"GOOD.txt", "fail"}});
        QTest::newRow("case directory duplicate") << zip({{"nested/", {}, AE_IFDIR}, {"NESTED/", {}, AE_IFDIR}});
        QTest::newRow("file as directory") << zip({{"good.txt", "data"}, {"good.txt/nested", "fail"}});
        QTest::newRow("directory spelling") << zip({{"nested/first", "data"}, {"NESTED/second", "fail"}});
        const auto original = zip({{"good.txt", "data"}, {"broken.txt", "uniquepayload"}});
        auto badCrc = original;
        const auto offset = badCrc.indexOf("uniquepayload");
        QVERIFY(offset >= 0);
        badCrc[offset] = '_';
        QTest::newRow("corrupt payload") << badCrc;
        QTest::newRow("missing central directory end") << original.chopped(22);
        QTest::newRow("not zip") << QByteArray("plain text");
    }

    void rejectsUnusableArchives()
    {
        QFETCH(QByteArray, contents);
        QTemporaryDir sampleDir;
        QVERIFY(sampleDir.isValid());
        const QDir folder(sampleDir.path());
        const QString input = folder.filePath(u"input.zip"_s);
        QVERIFY(!contents.isEmpty());
        QVERIFY(write(input, contents));

        const auto result = WindowsZip::extract(input, false);
        QVERIFY(result.directory.isEmpty());
        QVERIFY(!result.error.isEmpty());
        QCOMPARE(directoryFiles(folder), QStringList{u"input.zip"_s});
        QCOMPARE(read(input), contents);
    }

    void allowsRepeatedDirectoryRecords()
    {
        QTemporaryDir sampleDir;
        QVERIFY(sampleDir.isValid());
        const QDir folder(sampleDir.path());
        const QString input = folder.filePath(u"dirs.zip"_s);
        const auto contents = zip({{"dir/", {}, AE_IFDIR}, {"dir/", {}, AE_IFDIR}, {"dir/file.txt", "data"}, {"dir/", {}, AE_IFDIR}});
        QVERIFY(!contents.isEmpty());
        QVERIFY(write(input, contents));

        const auto result = WindowsZip::extract(input, false);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(read(QDir(result.directory).filePath(u"dir/file.txt"_s)), QByteArray("data"));
    }

    void cancelledBeforeStarting()
    {
        QTemporaryDir sampleDir;
        QVERIFY(sampleDir.isValid());
        const QDir folder(sampleDir.path());
        const QString input = folder.filePath(u"cancel.zip"_s);
        const auto contents = zip({{"good.txt", "data"}});
        QVERIFY(!contents.isEmpty());
        QVERIFY(write(input, contents));

        const auto result = WindowsZip::extract(input, true);
        QVERIFY(result.directory.isEmpty());
        QVERIFY(result.error.isEmpty());
        QCOMPARE(directoryFiles(folder), QStringList{u"cancel.zip"_s});
        QCOMPARE(read(input), contents);
    }

#ifdef Q_OS_WIN
    void extractsCp932NamesWithOemCodePage()
    {
        if (GetOEMCP() != 932) {
            QSKIP("Requires an OEM code page of 932.");
        }
        QTemporaryDir sampleDir;
        QVERIFY(sampleDir.isValid());
        const QDir folder(sampleDir.path());
        const QString input = folder.filePath(u"cp932.zip"_s);
        auto contents = zip({{"AAAA/BBBB.txt", "cp932"}});
        QVERIFY(!contents.isEmpty());
        const QByteArray ascii("AAAA/BBBB.txt");
        // Same length: two double-byte characters per component.
        const QByteArray cp932("\x93\xfa\x96\x7b/\x83\x65\x83\x58.txt");
        QCOMPARE(ascii.size(), cp932.size());
        QCOMPARE(contents.count(ascii), 2); // local and central headers
        contents.replace(ascii, cp932);
        QVERIFY(write(input, contents));

        const auto result = WindowsZip::extract(input, false);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(read(QDir(result.directory).filePath(u"日本/テス.txt"_s)), QByteArray("cp932"));
    }

    void retriesTransientMoveFailure()
    {
        QTemporaryDir sampleDir;
        QVERIFY(sampleDir.isValid());
        const QDir folder(sampleDir.path());
        const QString input = folder.filePath(u"busy.zip"_s);
        const QByteArray payload(8 * 1024 * 1024, 'x');
        const auto contents = zip({{"big.bin", payload}}, true);
        QVERIFY(!contents.isEmpty());
        QVERIFY(write(input, contents));

        // Briefly hold the staging folder open without delete sharing so a rename
        // fails with a sharing violation. The outcome is the same whether or not
        // the lock lands before the move, so this cannot flake.
        std::atomic_bool stop = false;
        std::thread locker([&] {
            for (int i = 0; i < 5000 && !stop.load(); ++i) {
                const auto names = QDir(sampleDir.path()).entryList({u".dolphin-extract-*"_s}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
                if (names.isEmpty()) {
                    Sleep(1);
                    continue;
                }
                const auto path = QDir::toNativeSeparators(folder.filePath(names.first())).toStdWString();
                const HANDLE handle =
                    CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                if (handle != INVALID_HANDLE_VALUE) {
                    Sleep(300);
                    CloseHandle(handle);
                    return;
                }
            }
        });
        const auto result = WindowsZip::extract(input, false);
        stop = true;
        locker.join();
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(result.directory, folder.filePath(u"busy"_s));
        QCOMPARE(read(QDir(result.directory).filePath(u"big.bin"_s)), payload);
    }

    void preservesZoneIdentifier()
    {
        QTemporaryDir sampleDir;
        QVERIFY(sampleDir.isValid());
        const QDir folder(sampleDir.path());
        const QString input = folder.filePath(u"download.zip"_s);
        const QString stream = u":Zone.Identifier"_s;
        const auto contents = zip({{"download.txt", "data"}, {"nested/second.txt", "data"}});
        const QByteArray mark("[ZoneTransfer]\r\nZoneId=3\r\n");
        QVERIFY(!contents.isEmpty());
        QVERIFY(write(input, contents));
        QVERIFY(write(input + stream, mark));

        const auto result = WindowsZip::extract(input, false);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        const QDir extracted(result.directory);
        QCOMPARE(read(extracted.filePath(u"download.txt"_s + stream)), mark);
        QCOMPARE(read(extracted.filePath(u"nested/second.txt"_s + stream)), mark);
        QCOMPARE(read(input + stream), mark);
        QCOMPARE(read(input), contents);
    }
#endif
};

QTEST_GUILESS_MAIN(WindowsZipTest)

#include "windowsziptest.moc"
