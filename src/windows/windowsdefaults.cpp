/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "windowsdefaults.h"

#include "dolphin_generalsettings.h"
#include "dolphinplacesmodelsingleton.h"
#include "views/viewproperties.h"

#include <KConfigGroup>
#include <KSharedConfig>

#include <QDir>
#include <QDockWidget>
#include <QDomDocument>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMainWindow>
#include <QStandardPaths>
#include <QTimer>

namespace
{
QJsonObject readObject(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

QString existingFolder(const QString &value)
{
    const QString path = QDir::fromNativeSeparators(value);
    if (!QDir::isAbsolutePath(path) || path.startsWith(QLatin1Char(':')) || !QFileInfo(path).isDir()) {
        return {};
    }
    return QDir::cleanPath(path);
}

QString dropboxInfoPath(const QString &localData)
{
#ifdef Q_OS_MACOS
    if (QStandardPaths::isTestModeEnabled()) {
        return localData + QStringLiteral("/Dropbox/info.json");
    }
    return QDir::homePath() + QStringLiteral("/.dropbox/info.json");
#else
    return localData + QStringLiteral("/Dropbox/info.json");
#endif
}

void initializePlaces(const QStringList &folders)
{
    auto *model = DolphinPlacesModelSingleton::instance().placesModel();
    QList<QUrl> hidden;
    for (const auto location : {QStandardPaths::DocumentsLocation, QStandardPaths::MusicLocation, QStandardPaths::PicturesLocation, QStandardPaths::MoviesLocation}) {
        hidden.append(QUrl::fromLocalFile(QStandardPaths::writableLocation(location)));
    }
    for (int row = 0; row < model->rowCount(); ++row) {
        const auto index = model->index(row, 0);
        if (hidden.contains(model->url(index)) && model->url(index) != QUrl::fromLocalFile(QDir::homePath())) {
            model->setPlaceHidden(index, true);
        }
    }

    const auto findRow = [model](const QString &path) {
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto url = model->url(model->index(row, 0));
            if (url.isLocalFile() && QDir::cleanPath(url.toLocalFile()).compare(path, Qt::CaseInsensitive) == 0) {
                return row;
            }
        }
        return -1;
    };
    int position = 0;
    for (const auto &path : folders) {
        if (path.isEmpty()) {
            continue;
        }
        int row = findRow(path);
        if (row < 0) {
            model->addPlace(QDir(path).dirName(), QUrl::fromLocalFile(path), QStringLiteral("inode-directory"));
            row = findRow(path);
        }
        if (row < position) {
            continue; // Unavailable, or already included by an earlier slot.
        }
        const auto index = model->index(row, 0);
        if (model->isHidden(index)) {
            model->setPlaceHidden(index, false);
        }
        if (model->movePlace(row, position)) {
            model->refresh();
        }
        ++position;
    }
}

void initializeToolbar(const QString &fileName)
{
    QFile source(QStringLiteral(":/kxmlgui5/dolphin/dolphinui.rc"));
    QDomDocument doc;
    if (QFile::exists(fileName) || !source.open(QIODevice::ReadOnly) || !doc.setContent(&source)) {
        return;
    }
    auto bar = doc.documentElement().firstChildElement(QStringLiteral("ToolBar"));
    while (!bar.isNull() && bar.attribute(QStringLiteral("name")) != QStringLiteral("mainToolBar")) {
        bar = bar.nextSiblingElement(QStringLiteral("ToolBar"));
    }
    if (bar.isNull()) {
        return;
    }
    while (!bar.firstChildElement(QStringLiteral("Action")).isNull()) {
        bar.removeChild(bar.firstChildElement(QStringLiteral("Action")));
    }
    for (const auto *name : {"go_back", "go_forward", "go_up", "view_settings", "toggle_search", "url_navigators", "hamburger_menu", "open_in_split_view"}) {
        auto action = doc.createElement(QStringLiteral("Action"));
        action.setAttribute(QStringLiteral("name"), QString::fromLatin1(name));
        bar.appendChild(action);
    }
    QFile target(fileName);
    if (QDir().mkpath(QFileInfo(target).absolutePath()) && target.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        const auto data = doc.toByteArray();
        if (target.write(data) != data.size() || !target.flush()) {
            target.remove();
        }
    }
}
}

QStringList WindowsDefaults::resolveFolders(const QString &localData)
{
    const auto overrides = readObject(localData + QStringLiteral("/Dolphin-m-home/folders.json"));
    const auto memberKey = QStringLiteral("DROPBOX_MEMBER_DIR");
    QString member = overrides.value(memberKey).toString();
    if (!overrides.contains(memberKey)) {
        const auto info = readObject(dropboxInfoPath(localData));
        member = info.value(QStringLiteral("business")).toObject().value(QStringLiteral("path")).toString();
    }
    return {existingFolder(member),
            existingFolder(overrides.value(QStringLiteral("DROPBOX_TEAM_DIR")).toString()),
            existingFolder(overrides.value(QStringLiteral("GITHUB_WORKSPACE_DIR")).toString())};
}

bool WindowsDefaults::initialize()
{
    const auto configDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const auto dataDir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (configDir.isEmpty() || dataDir.isEmpty() || QFile::exists(configDir + QStringLiteral("/dolphinrc"))) {
        return false;
    }

    const auto folders = resolveFolders(dataDir);
    const auto config = KSharedConfig::openConfig(QStringLiteral("dolphinrc"));
    auto general = config->group(QStringLiteral("General"));
    // Use the original slots before Places omits missing or duplicate folders.
    const auto &member = folders.at(0);
    const auto &team = folders.at(1);
    if (!member.isEmpty()) {
        general.writeEntry("HomeUrl", member);
        general.writeEntry("LeftHomeUrl", member);
    }
    if (!team.isEmpty()) {
        general.writeEntry("RightHomeUrl", team);
    }
    general.writeEntry("SplitView", true);
    general.writeEntry("EditableUrl", true);
    general.writeEntry("ShowFullPath", true);
    general.writeEntry("ShowFullPathInTitlebar", true);
    general.writeEntry("RememberOpenedTabs", false);
    auto details = config->group(QStringLiteral("DetailsMode"));
#ifdef Q_OS_MACOS
    details.writeEntry("HighlightEntireRow", true);
#else
    details.writeEntry("HighlightEntireRow", false);
#endif
    details.writeEntry("LeftPadding", 0);
    details.writeEntry("RightPadding", 0);
    // Keep the same compact row height when previews are toggled with F12.
    details.writeEntry("IconSize", 22);
    details.writeEntry("PreviewSize", 22);
    auto places = config->group(QStringLiteral("KFileDialog Settings"));
    places.writeEntry("Places Icons Auto-resize", false);
    places.writeEntry("Places Icons Static Size", 22);
    auto menu = config->group(QStringLiteral("ContextMenu"));
    menu.writeEntry("ShowCopyToOtherSplitView", false);
    menu.writeEntry("ShowMoveToOtherSplitView", false);
    // Leave KIO's global remote limits intact (0 bytes and no folders by default).
    QStringList plugins{QStringLiteral("imagethumbnail"), QStringLiteral("pdfthumbnail"), QStringLiteral("directorythumbnail")};
#ifdef Q_OS_MACOS
    // Craft ships a dedicated JPEG creator. The Windows image creator handles JPEG itself.
    plugins << QStringLiteral("jpegthumbnail") << QStringLiteral("exrthumbnail") << QStringLiteral("kraorathumbnail") << QStringLiteral("svgthumbnail")
            << QStringLiteral("ffmpegthumbs");
#else
    plugins << QStringLiteral("videothumbnail");
#endif
    config->group(QStringLiteral("PreviewSettings")).writeEntry("Plugins", plugins);
    if (!config->sync()) {
        return false;
    }
    GeneralSettings::self()->load();

    if (!QFile::exists(configDir + QStringLiteral("/kservicemenurc"))) {
        KConfig services(QStringLiteral("kservicemenurc"), KConfig::NoGlobals);
        auto show = services.group(QStringLiteral("Show"));
        show.writeEntry("hidefileitemaction", false);
        show.writeEntry("movetonewfolderitemaction", false);
    }
    if (!QFile::exists(dataDir + QStringLiteral("/user-places.xbel"))) {
        initializePlaces(folders);
    }
    initializeToolbar(dataDir + QStringLiteral("/kxmlgui5/dolphin/dolphinui.rc"));
    if (!QFile::exists(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/view_properties/global"))) {
        ViewProperties properties(QUrl{});
        properties.setViewMode(DolphinView::DetailsView);
        properties.setPreviewsShown(true);
        properties.save();
    }
    return !QFile::exists(QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + QStringLiteral("/dolphinstaterc"));
}

void WindowsDefaults::arrangeDocks(QMainWindow *window)
{
    auto *folders = window->findChild<QDockWidget *>(QStringLiteral("foldersDock"));
    auto *places = window->findChild<QDockWidget *>(QStringLiteral("placesDock"));
    if (folders && places) {
        folders->show();
        places->show();
        QTimer::singleShot(0, window, [window, folders, places] {
            const int total = folders->height() + places->height();
            window->resizeDocks({folders, places}, {total * 2 / 5, total * 3 / 5}, Qt::Vertical);
        });
    }
}
