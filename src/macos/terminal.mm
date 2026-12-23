// SPDX-License-Identifier: GPL-2.0-or-later
#include "terminal.h"
#include "terminaldirectory.h"

#include <KIO/Global>
#include <KIO/Job>
#include <KLocalizedString>
#include <QPointer>
#include <QtConcurrentRun>
#include <memory>

#import <AppKit/AppKit.h>

static NSURL *iTerm()
{
    return [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:@"com.googlecode.iterm2"];
}

QString MacTerminal::applicationName()
{
    return iTerm() ? QStringLiteral("iTerm2") : QStringLiteral("Terminal");
}

void MacTerminal::open(const QUrl &url, QObject *context, const std::function<void(const QString &)> &onError)
{
    const QString path = url.toLocalFile();
    if (!url.isLocalFile() || !url.authority().isEmpty() || !path.startsWith(QLatin1Char('/')) || path.contains(QChar::Null)) {
        onError(KIO::buildErrorString(KIO::ERR_UNSUPPORTED_PROTOCOL, url.scheme()));
        return;
    }

    // Resolve links and check the volume off the GUI thread.
    QtConcurrent::run([path]() {
        return std::make_shared<MacTerminalDirectory>(path);
    }).then(context, [context, path, onError](const std::shared_ptr<MacTerminalDirectory> &folder) {
        if (folder->path().isEmpty()) {
            onError(i18nc("@info", "Only accessible folders on local disks can be opened in a terminal."));
            return;
        }

        NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
        NSURL *application = iTerm() ?: [workspace URLForApplicationWithBundleIdentifier:@"com.apple.Terminal"];
        if (!application) {
            onError(KIO::buildErrorString(KIO::ERR_CANNOT_LAUNCH_PROCESS, QStringLiteral("Terminal")));
            return;
        }
        // Pass a file reference bound to the directory ID, never shell text.
        NSURL *resolved = [NSURL fileURLWithFileSystemRepresentation:folder->path().constData() isDirectory:YES relativeToURL:nil];
        NSURL *directory = [resolved fileReferenceURL];
        if (!directory.isFileReferenceURL || !folder->matches(directory.filePathURL.fileSystemRepresentation) || !folder->matches(folder->path().constData())) {
            onError(KIO::buildErrorString(KIO::ERR_CANNOT_ENTER_DIRECTORY, path));
            return;
        }
        const auto held = folder;
        const QPointer<QObject> owner(context);
        const auto report = onError;
        [workspace openURLs:@[directory]
            withApplicationAtURL:application
                   configuration:[NSWorkspaceOpenConfiguration configuration]
               completionHandler:^(NSRunningApplication *, NSError *error) {
                   Q_UNUSED(held)
                   if (error) {
                       dispatch_async(dispatch_get_main_queue(), ^{
                           if (owner) {
                               report(QString::fromNSString(error.localizedDescription));
                           }
                       });
                   }
               }];
    });
}
