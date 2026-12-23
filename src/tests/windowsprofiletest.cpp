/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dolphin_folderspanelsettings.h"
#include "dolphincontextmenu.h"
#include "dolphinmainwindow.h"
#include "dolphinplacesmodelsingleton.h"
#include "dolphintabwidget.h"
#include "dolphinviewcontainer.h"
#include "kitemviews/kitemlistcontainer.h"
#include "kitemviews/kitemlistcontroller.h"
#include "kitemviews/kitemlistheader.h"
#include "kitemviews/kitemlistview.h"
#include <QtGlobal>
#ifdef Q_OS_MACOS
#include "kitemviews/kfileitemmodel.h"
#include "kitemviews/kitemlistwidget.h"
#include "views/zoomlevelinfo.h"
#endif
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
#include "views/dolphinitemlistview.h"
#endif
#ifdef Q_OS_WIN
#include "settings/viewmodes/dolphinfontrequester.h"
#include "settings/viewmodes/viewmodesettings.h"
#include "settings/viewmodes/viewsettingstab.h"
#include "windows/windowsfont.h"
#include <QGraphicsSceneMouseEvent>
#endif
#ifndef QT_NO_ACCESSIBILITY
#include "kitemviews/accessibility/kitemlistviewaccessible.h"
#include <QAccessible>
#endif
#include "panels/folders/folderspanel.h"
#include "settings/interface/folderstabssettingspage.h"
#include "views/dolphinview.h"
#include "views/viewproperties.h"
#include "windows/windowsdefaults.h"

#include <KAboutData>
#include <KActionCollection>
#include <KConfigGroup>
#include <KLocalizedString>
#include <KSharedConfig>
#include <KStandardAction>
#include <KUrlComboBox>

#include <QApplication>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QLocale>
#include <QProcess>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QToolBar>
#include <QWheelEvent>

#include <memory>
#include <utility>
#include <vector>

class WindowsProfileTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void resolvesFolders();
    void incompleteProfiles();
    void newProfile();
    void foldersPanelIgnoresSearchUrls();
    void splitBeforeOpeningTab();
    void splitHomes();
    void returnInUrlNavigatorDoesNotTriggerRename();
    void detailsColumnsFitPane_data();
    void detailsColumnsFitPane();
#ifdef Q_OS_MACOS
    void macDetailsFolderNameWidth_data();
    void macDetailsFolderNameWidth();
    void finderMenu();
#endif
#ifndef QT_NO_ACCESSIBILITY
    void accessibleFocusOnEmptyList();
    void accessibleChildrenAndSelectionAreOrderIndependent();
#endif
#ifdef Q_OS_WIN
    void doubleClickExtractsZip();
    void preferredApplicationFont();
    void viewFontFollowsSettings();
#endif
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    void heifMenu();
#endif
    void cleanup();

private:
    QTemporaryDir root;
    QString member;
    QString team;
    QString workspace;
    DolphinMainWindow *window = nullptr;
};

static bool writeJson(const QString &path, const QJsonObject &data)
{
    QFile file(path);
    const auto bytes = QJsonDocument(data).toJson();
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

void WindowsProfileTest::initTestCase()
{
    KLocalizedString::setApplicationDomain("dolphin");
    QVERIFY(root.isValid());
    member = root.filePath(QStringLiteral("日本語 本人"));
    team = root.filePath(QStringLiteral("共有 フォルダー"));
    workspace = root.filePath(QStringLiteral("開発 GitHub"));
    for (const auto &path : {member, team, workspace}) {
        QVERIFY(QDir().mkpath(path));
    }
}

void WindowsProfileTest::resolvesFolders()
{
    const auto json = root.filePath(QStringLiteral("Dolphin-m-home/folders.json"));
    const auto memberKey = QStringLiteral("DROPBOX_MEMBER_DIR");
    const auto teamKey = QStringLiteral("DROPBOX_TEAM_DIR");
    const auto workspaceKey = QStringLiteral("GITHUB_WORKSPACE_DIR");
    QCOMPARE(WindowsDefaults::resolveFolders(root.path()), QStringList(3));
    QVERIFY(writeJson(json, {{teamKey, team}, {workspaceKey, QStringLiteral("relative")}}));
    QCOMPARE(WindowsDefaults::resolveFolders(root.path()), QStringList({QString(), team, QString()}));
    QVERIFY(writeJson(root.filePath(QStringLiteral("Dropbox/info.json")), {{QStringLiteral("business"), QJsonObject{{QStringLiteral("path"), member}}}}));
    QCOMPARE(WindowsDefaults::resolveFolders(root.path()), QStringList({member, team, QString()}));
    QVERIFY(writeJson(json, {{memberKey, workspace}, {teamKey, root.filePath(QStringLiteral("missing"))}}));
    QCOMPARE(WindowsDefaults::resolveFolders(root.path()), QStringList({workspace, QString(), QString()}));
}

#ifdef Q_OS_WIN
void WindowsProfileTest::doubleClickExtractsZip()
{
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto original = QUrl::fromLocalFile(folder.path());
    const auto source = folder.filePath(QStringLiteral("提出用 1.ZiP"));
    // A ZIP with one stored entry, inside.txt, that also works in the standalone validation tools.
    const auto zip = QByteArray::fromBase64(
        "UEsDBBQAAAAAALo+"
        "ll2GphA2BQAAAAUAAAAKAAAAaW5zaWRlLnR4dGhlbGxvUEsBAhQDFAAAAAAAuj6WXYamEDYFAAAABQAAAAoAAAAAAAAAAAAAAIABAAAAAGluc2lkZS50eHRQSwUGAAAAAAEAAQA4AAAALQAAAAAA");
    QFile file(source);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(zip), zip.size());
    file.close();

    DolphinViewContainer container(original, nullptr);
    container.resize(820, 520);
    container.show();
    auto *list = container.view()->findChild<KItemListContainer *>();
    QVERIFY(list);
    auto *view = list->controller()->view();
    QTRY_COMPARE(container.view()->itemsCount(), 1);
    QTRY_VERIFY(!view->itemContextRect(0).isEmpty());
    QGraphicsSceneMouseEvent click(QEvent::GraphicsSceneMouseDoubleClick);
    click.setPos(view->itemContextRect(0).center());
    click.setButton(Qt::LeftButton);
    click.setButtons(Qt::LeftButton);
    QCoreApplication::sendEvent(view, &click);

    QFile extracted(folder.filePath(QStringLiteral("提出用 1/inside.txt")));
    QTRY_VERIFY_WITH_TIMEOUT(extracted.exists(), 10000);
    QVERIFY(extracted.open(QIODevice::ReadOnly));
    QCOMPARE(extracted.readAll(), QByteArray("hello"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), zip);
    QCOMPARE(container.url().adjusted(QUrl::StripTrailingSlash), original.adjusted(QUrl::StripTrailingSlash));
    QTRY_COMPARE(container.view()->itemsCount(), 2);
}

void WindowsProfileTest::preferredApplicationFont()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("kdeglobals"));
    KConfig config(path, KConfig::SimpleConfig);
    auto general = config.group(QStringLiteral("General"));

    // Simulate the installed families so this test also runs on English CI images.
    const QString yu = QStringLiteral("Yu Gothic UI");
    const QString meiryoUi = QStringLiteral("Meiryo UI");
    const QString meiryo = QStringLiteral("Meiryo");
    const QString localized = QStringLiteral("メイリオ");
    const QString noto = QStringLiteral("Noto Sans JP");
    const QStringList families{yu, meiryo, meiryoUi, localized, noto, QStringLiteral("Segoe UI")};
    QFont base(yu, 9, QFont::DemiBold);
    const auto choose = [&](QLocale::Language language, const QStringList &installed) {
        return WindowsFont::preferredFont(base, language, general, [&](const QString &name) {
            return installed.contains(name);
        });
    };

    const auto preferred = choose(QLocale::Japanese, families);
    QCOMPARE(preferred.families(), QStringList({noto, yu}));
    QCOMPARE(preferred.pointSizeF(), 10.5);
    QCOMPARE(preferred.weight(), base.weight());
    const auto fallback = choose(QLocale::Japanese, {meiryo, meiryoUi, yu});
    QCOMPARE(fallback.families(), QStringList({yu}));
    QCOMPARE(fallback.pointSizeF(), 10.5);
    QCOMPARE(choose(QLocale::Japanese, {meiryo, meiryoUi}).family(), meiryoUi);
    QCOMPARE(choose(QLocale::Japanese, {meiryo}).family(), meiryo);
    QCOMPARE(choose(QLocale::Japanese, {localized}).family(), localized);
    QCOMPARE(choose(QLocale::Japanese, {}), base);
    QCOMPARE(choose(QLocale::English, families), base);
    QCOMPARE(choose(QLocale::Korean, families), base);
    QCOMPARE(choose(QLocale::Chinese, families), base);
    QVERIFY(!QFile::exists(path));

    base.setPointSizeF(15.5);
    QCOMPARE(choose(QLocale::Japanese, families).pointSizeF(), 15.5);
    base.setPixelSize(18);
    QCOMPARE(choose(QLocale::Japanese, families).pixelSize(), 18);

    const QFont explicitFont(QStringLiteral("Meiryo UI"), 12, QFont::Normal);
    general.writeEntry("font", explicitFont);
    QVERIFY(config.sync());
    config.reparseConfiguration();
    QCOMPARE(choose(QLocale::Japanese, families), explicitFont);
    QCOMPARE(choose(QLocale::English, families), base);
    QVERIFY(!config.isDirty());
}

void WindowsProfileTest::viewFontFollowsSettings()
{
    const QFont original = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(original); });
    const QFont applicationFont(QStringLiteral("Application Family"), 13);
    const QFont customFont(QStringLiteral("View Custom Family"), 11, QFont::DemiBold);
    QApplication::setFont(applicationFont);

    const std::pair<ViewSettingsTab::Mode, DolphinView::Mode> modes[] = {
        {ViewSettingsTab::IconsMode, DolphinView::IconsView},
        {ViewSettingsTab::CompactMode, DolphinView::CompactView},
        {ViewSettingsTab::DetailsMode, DolphinView::DetailsView},
        {ViewSettingsTab::ColumnsViewMode, DolphinView::ColumnsView},
    };
    for (const auto &[tabMode, viewMode] : modes) {
        ViewSettingsTab tab(tabMode);
        auto *requester = tab.findChild<DolphinFontRequester *>();
        QVERIFY(requester);
        requester->setCustomFont(customFont);
        requester->setMode(DolphinFontRequester::CustomFont);
        tab.applySettings();
        DolphinItemListView view;
        view.setViewMode(viewMode);
        QCOMPARE(view.styleOption().font, customFont);

        requester->setMode(DolphinFontRequester::SystemFont);
        tab.applySettings();
        view.readSettings();
        QCOMPARE(view.styleOption().font, applicationFont);
        QCOMPARE(requester->currentFont(), applicationFont);

        // Reopening the settings retains the custom choice, but a full reset clears it.
        ViewSettingsTab reopened(tabMode);
        auto *saved = reopened.findChild<DolphinFontRequester *>();
        QVERIFY(saved);
        QCOMPARE(saved->mode(), DolphinFontRequester::SystemFont);
        QCOMPARE(saved->customFont(), customFont);
        reopened.restoreDefaults();
        reopened.applySettings();
        QVERIFY(ViewModeSettings(viewMode).useSystemFont());
        QVERIFY(ViewModeSettings(viewMode).viewFont() != customFont);
    }
}
#endif

void WindowsProfileTest::incompleteProfiles()
{
    // Each first run needs its own KConfig cache and Places model. Keep the third
    // folder present to catch accidental promotion into either missing home.
    const auto exe = QCoreApplication::applicationFilePath();
    const auto check = QStringLiteral("--check-incomplete-profile");
    const auto missing = root.filePath(QStringLiteral("missing"));
    QCOMPARE(QProcess::execute(exe, {check, missing, team, workspace}), 0);
    QCOMPARE(QProcess::execute(exe, {check, member, missing, workspace}), 0);
    QCOMPARE(QProcess::execute(exe, {check, missing, missing, workspace}), 0);
}

#ifdef Q_OS_MACOS
static void verifyNewProfileDetailsRowClicks()
{
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto fileName = QStringLiteral("row.txt");
    QFile file(folder.filePath(fileName));
    QVERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    file.close();

    DolphinView dolphinView(QUrl::fromLocalFile(folder.path()), nullptr, DolphinView::DetailsView);
    dolphinView.setLayoutDirection(Qt::LeftToRight);
    dolphinView.setVisibleRoles({"text", "size", "modificationtime"});
    dolphinView.resize(820, 230);
    dolphinView.show();

    auto *list = dolphinView.findChild<KItemListContainer *>();
    QVERIFY(list);
    auto *graphics = qobject_cast<QGraphicsView *>(list->viewport());
    QVERIFY(graphics);
    auto *view = list->controller()->view();
    const auto *header = view->header();
    QVERIFY(view->highlightEntireRow());
    QCOMPARE(header->leftPadding(), qreal(0));
    QCOMPARE(header->rightPadding(), qreal(0));
    QTRY_COMPARE(dolphinView.itemsCount(), 1);
    QTRY_VERIFY(view->itemRect(0).isValid() && header->columnWidth("size") > 0 && header->columnWidth("modificationtime") > 0);

    const auto row = view->itemRect(0);
    const qreal sizeStart = header->columnWidth("text");
    const qreal dateStart = sizeStart + header->columnWidth("size");
    for (qreal x : {sizeStart - 8, (sizeStart + dateStart) / 2, dateStart + header->columnWidth("modificationtime") / 2, view->size().width() - 3}) {
        dolphinView.clearSelection();
        const auto point = graphics->mapFromScene(view->mapToScene(QPointF(x, row.center().y())));
        QVERIFY(graphics->viewport()->rect().contains(point));
        QTest::mouseClick(graphics->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(dolphinView.selectedItems().size(), 1);
        QCOMPARE(dolphinView.selectedItems().constFirst().name(), fileName);
    }

    const auto empty = graphics->mapFromScene(view->mapToScene(QPointF(dateStart, row.bottom() + 24)));
    QVERIFY(graphics->viewport()->rect().contains(empty));
    QTest::mouseClick(graphics->viewport(), Qt::LeftButton, Qt::NoModifier, empty);
    QVERIFY(dolphinView.selectedItems().isEmpty());
}
#endif

void WindowsProfileTest::newProfile()
{
    QVERIFY(QStandardPaths::isTestModeEnabled());
    const auto data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
#ifdef Q_OS_MACOS
    QVERIFY(data.endsWith(QStringLiteral("/Library/Application Support")));
#else
    QVERIFY(data.endsWith(QStringLiteral("/qttest")));
#endif
    const auto json = data + QStringLiteral("/Dolphin-m-home/folders.json");
    QVERIFY(writeJson(json,
                      {{QStringLiteral("DROPBOX_MEMBER_DIR"), member},
                       {QStringLiteral("DROPBOX_TEAM_DIR"), team},
                       {QStringLiteral("GITHUB_WORKSPACE_DIR"), workspace}}));
    QVERIFY(WindowsDefaults::initialize());
    QCOMPARE(Dolphin::homeUrl(), QUrl::fromLocalFile(member));
    QVERIFY(!GeneralSettings::rememberOpenedTabs());
    QVERIFY(GeneralSettings::splitView());
    QCOMPARE(GeneralSettings::leftHomeUrl(), member);
    QCOMPARE(GeneralSettings::rightHomeUrl(), team);
    QVERIFY(GeneralSettings::showFullPathInTitlebar());
    QVERIFY(GeneralSettings::editableUrl());
    const auto *places = DolphinPlacesModelSingleton::instance().placesModel();
    int row = 0;
    for (const auto &path : {member, team, workspace, QDir::homePath()}) {
        const auto index = places->index(row++, 0);
        QCOMPARE(places->url(index), QUrl::fromLocalFile(path));
        QVERIFY(!places->isHidden(index));
    }
    for (const auto &path : {member, workspace}) {
        ViewProperties properties(QUrl::fromLocalFile(path));
        QCOMPARE(properties.viewMode(), DolphinView::DetailsView);
        QVERIFY(properties.previewsShown());
    }
    const auto config = KSharedConfig::openConfig(QStringLiteral("dolphinrc"));
    auto details = config->group(QStringLiteral("DetailsMode"));
#ifdef Q_OS_MACOS
    constexpr bool initialRowHighlight = true;
#else
    constexpr bool initialRowHighlight = false;
#endif
    QCOMPARE(details.readEntry("HighlightEntireRow", !initialRowHighlight), initialRowHighlight);
    QCOMPARE(details.readEntry("LeftPadding", -1), 0);
    QCOMPARE(details.readEntry("RightPadding", -1), 0);
    QCOMPARE(details.readEntry("IconSize", -1), 22);
    QCOMPARE(details.readEntry("PreviewSize", -1), 22);
    auto previews = config->group(QStringLiteral("PreviewSettings"));
    QCOMPARE(previews.readEntry("MaximumRemoteSize", 0), 0);
    QVERIFY(!previews.readEntry("EnableRemoteFolderThumbnail", false));
    const auto plugins = previews.readEntry("Plugins", QStringList{});
    QVERIFY(plugins.contains(QStringLiteral("imagethumbnail")));
    QVERIFY(plugins.contains(QStringLiteral("pdfthumbnail")));
    QVERIFY(plugins.contains(QStringLiteral("directorythumbnail")));
#ifdef Q_OS_MACOS
    QVERIFY(plugins.contains(QStringLiteral("jpegthumbnail")));
    QVERIFY(plugins.contains(QStringLiteral("ffmpegthumbs")));
    verifyNewProfileDetailsRowClicks();
#else
    QVERIFY(plugins.contains(QStringLiteral("videothumbnail")));
#endif
    window = new DolphinMainWindow();
    WindowsDefaults::arrangeDocks(window);
    const bool split = GeneralSettings::splitView();
    window->openDirectories(Dolphin::startupUrls({}, split), split);
    window->resize(1100, 800);
    window->show();
    auto *folders = window->findChild<QDockWidget *>(QStringLiteral("foldersDock"));
    auto *panel = window->findChild<QDockWidget *>(QStringLiteral("placesDock"));
    QVERIFY(folders && panel);
    QTRY_VERIFY(folders->isVisible() && panel->isVisible());
    QVERIFY(folders->y() < panel->y());
    QTRY_VERIFY(qAbs(double(folders->height()) / (folders->height() + panel->height()) - 0.4) < 0.05);
    const auto *bar = window->findChild<QToolBar *>(QStringLiteral("mainToolBar"));
    QVERIFY(bar);
    QStringList names;
    for (auto *action : bar->actions()) {
        names << action->objectName();
    }
    QCOMPARE(names, QStringLiteral("go_back go_forward go_up view_settings toggle_search url_navigators hamburger_menu open_in_split_view").split(QLatin1Char(' ')));
    auto *tabs = window->findChild<DolphinTabWidget *>(QStringLiteral("tabWidget"));
    QVERIFY(tabs);
    QCOMPARE(tabs->count(), 1);
    auto *tab = tabs->currentTabPage();
    QVERIFY(tab->splitViewEnabled());
    auto *primary = tab->primaryViewContainer();
    auto *secondary = tab->secondaryViewContainer();
    const auto left = places->url(places->index(0, 0));
    const auto right = places->url(places->index(1, 0));
    QCOMPARE(primary->url(), left);
    QCOMPARE(secondary->url(), right);
    primary->setUrl(QUrl::fromLocalFile(workspace));
    secondary->setUrl(QUrl::fromLocalFile(root.path()));
    if (!tab->primaryViewActive()) {
        tab->switchActiveView();
    }
    QVERIFY(QMetaObject::invokeMethod(window, "goHome"));
    QTRY_COMPARE(primary->url(), left);
    QCOMPARE(secondary->url(), QUrl::fromLocalFile(root.path()));
    tab->switchActiveView();
    QVERIFY(QMetaObject::invokeMethod(window, "goHome"));
    QTRY_COMPARE(secondary->url(), right);
    QCOMPARE(primary->url(), left);

    places->removePlace(places->index(1, 0));
    GeneralSettings::setHomeUrl(workspace);
    GeneralSettings::setLeftHomeUrl(team);
    GeneralSettings::setRightHomeUrl(QString());
    GeneralSettings::setSplitView(false);
    GeneralSettings::self()->save();
    {
        ViewProperties properties(QUrl{});
        properties.setPreviewsShown(false);
        properties.save();
    }
    const QStringList customPlugins{QStringLiteral("imagethumbnail")};
    previews.writeEntry("Plugins", customPlugins);
    details.writeEntry("IconSize", 16);
    details.writeEntry("PreviewSize", 48);
    details.writeEntry("HighlightEntireRow", !initialRowHighlight);
    details.writeEntry("LeftPadding", 13);
    details.writeEntry("RightPadding", 27);
    QVERIFY(config->sync());
    QVERIFY(!WindowsDefaults::initialize());
    config->reparseConfiguration();
    QCOMPARE(details.readEntry("HighlightEntireRow", initialRowHighlight), !initialRowHighlight);
    QCOMPARE(details.readEntry("LeftPadding", -1), 13);
    QCOMPARE(details.readEntry("RightPadding", -1), 27);
    QVERIFY(!ViewProperties(QUrl{}).previewsShown());
    QCOMPARE(previews.readEntry("Plugins", QStringList{}), customPlugins);
    QCOMPARE(details.readEntry("IconSize", -1), 16);
    QCOMPARE(details.readEntry("PreviewSize", -1), 48);
    GeneralSettings::self()->load();
    QVERIFY(!GeneralSettings::splitView());
    QCOMPARE(GeneralSettings::leftHomeUrl(), team);
    QVERIFY(GeneralSettings::rightHomeUrl().isEmpty());
    QCOMPARE(Dolphin::homeUrl(), QUrl::fromLocalFile(workspace));
    QCOMPARE(places->url(places->index(1, 0)), QUrl::fromLocalFile(workspace));

    QCOMPARE(QProcess::execute(QCoreApplication::applicationFilePath(), {QStringLiteral("--check-saved-profile"), workspace, team, workspace}), 0);
}

void WindowsProfileTest::foldersPanelIgnoresSearchUrls()
{
    const QString previousHome = GeneralSettings::homeUrl();
    const bool previousLimit = FoldersPanelSettings::limitFoldersPanelToHome();
    const auto restore = qScopeGuard([&] {
        GeneralSettings::setHomeUrl(previousHome);
        FoldersPanelSettings::setLimitFoldersPanelToHome(previousLimit);
    });
    FoldersPanelSettings::setLimitFoldersPanelToHome(true);
    GeneralSettings::setHomeUrl(member);

    FoldersPanel panel;
    QSignalSpy activated(&panel, &FoldersPanel::folderActivated);
    panel.setUrl(QUrl(QStringLiteral("filenamesearch:/?search=initial")));
    panel.show();
    QTRY_COMPARE(panel.url(), Dolphin::homeUrl());
    QCOMPARE(activated.count(), 0);

    const auto directory = QUrl::fromLocalFile(team);
    panel.setUrl(directory);
    QCOMPARE(panel.url(), directory);
    panel.setUrl(QUrl(QStringLiteral("/")));
    QCOMPARE(panel.url(), directory);
    panel.setUrl(QUrl(QStringLiteral("filenamesearch:/?search=again")));
    QCOMPARE(panel.url(), directory);
    QCOMPARE(activated.count(), 0);

    panel.setUrl(QUrl::fromLocalFile(workspace));
    QCOMPARE(panel.url(), QUrl::fromLocalFile(workspace));
    QCOMPARE(activated.count(), 0);

    // A first search must not navigate the main view to a remote configured home.
    GeneralSettings::setHomeUrl(QStringLiteral("smb://server.invalid/share"));
    FoldersPanel fallback;
    QSignalSpy remoteActivated(&fallback, &FoldersPanel::folderActivated);
    fallback.setUrl(QUrl(QStringLiteral("filenamesearch:/?search=initial")));
    fallback.show();
    QTRY_COMPARE(fallback.url(), QUrl::fromLocalFile(QDir::homePath()));
    QCOMPARE(remoteActivated.count(), 0);
}

void WindowsProfileTest::splitBeforeOpeningTab()
{
    window = new DolphinMainWindow();
    auto *tabs = window->findChild<DolphinTabWidget *>(QStringLiteral("tabWidget"));
    QVERIFY(tabs && !tabs->currentTabPage());
    GeneralSettings::setSplitView(!GeneralSettings::splitView());
    QVERIFY(GeneralSettings::self()->save());
    QVERIFY(!tabs->currentTabPage());
}

void WindowsProfileTest::splitHomes()
{
    GeneralSettings::setSplitView(false);
    QVERIFY(GeneralSettings::self()->save());
    window = new DolphinMainWindow();
    window->openDirectories({QUrl::fromLocalFile(root.path())}, false);
    GeneralSettings::setHomeUrl(member);
    GeneralSettings::setLeftHomeUrl(QString());
    GeneralSettings::setRightHomeUrl(QString());
    const QUrl common = QUrl::fromLocalFile(member);
    const QUrl left = QUrl::fromLocalFile(workspace);
    const QUrl right = QUrl::fromLocalFile(team);
    const QUrl current = QUrl::fromLocalFile(root.path());
    QCOMPARE(Dolphin::startupUrls({}, true), QList<QUrl>({common, common}));
    FoldersTabsSettingsPage page(window);
    auto *leftEdit = page.findChild<QLineEdit *>(QStringLiteral("leftHomeUrl"));
    auto *rightEdit = page.findChild<QLineEdit *>(QStringLiteral("rightHomeUrl"));
    QVERIFY(leftEdit && rightEdit);
    leftEdit->setText(QDir::toNativeSeparators(workspace));
    rightEdit->setText(QDir::toNativeSeparators(team));
    page.applySettings();
    GeneralSettings::self()->load();
    QCOMPARE(Dolphin::startupUrls({}, true), QList<QUrl>({left, right}));
    QApplication::setLayoutDirection(Qt::RightToLeft);
    QCOMPARE(Dolphin::startupUrls({}, true), QList<QUrl>({right, left}));
    QApplication::setLayoutDirection(Qt::LeftToRight);
    QCOMPARE(QProcess::execute(QCoreApplication::applicationFilePath(), {QStringLiteral("--check-saved-homes"), member, workspace, team}), 0);
    QCOMPARE(Dolphin::startupUrls({}, false), QList<QUrl>({common}));
    QCOMPARE(Dolphin::startupUrls({current}, true), QList<QUrl>({current, current}));
    QCOMPARE(Dolphin::startupUrls({right, current}, true), QList<QUrl>({right, current}));
    auto *tabs = window->findChild<DolphinTabWidget *>(QStringLiteral("tabWidget"));
    QVERIFY(tabs);
    auto *tab = tabs->currentTabPage();
    QVERIFY(tab);
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSplitView"));
    QVERIFY(tab->splitViewEnabled());
    auto *primary = tab->primaryViewContainer();
    auto *secondary = tab->secondaryViewContainer();
    QCOMPARE(primary->url(), current);
    QCOMPARE(secondary->url(), right);
    secondary->setUrl(common);
    if (tab->primaryViewActive()) {
        tab->switchActiveView();
    }
    const int history = primary->urlNavigatorInternalWithHistory()->historySize();
    QVERIFY(QMetaObject::invokeMethod(window, "goHome"));
    QTRY_COMPARE(secondary->url(), right);
    QCOMPARE(primary->url(), current);
    QCOMPARE(primary->urlNavigatorInternalWithHistory()->historySize(), history);
    tab->switchActiveView();
    QVERIFY(QMetaObject::invokeMethod(window, "goHome"));
    QTRY_COMPARE(primary->url(), left);
    QCOMPARE(secondary->url(), right);

    primary->setUrl(current);
    secondary->setUrl(common);
    KConfig session(root.filePath(QStringLiteral("sessionrc")), KConfig::SimpleConfig);
    auto group = session.group(QStringLiteral("Session"));
    tabs->saveProperties(group);
    primary->setUrl(left);
    secondary->setUrl(right);
    tabs->readProperties(group);
    QTRY_COMPARE(primary->url(), current);
    QTRY_COMPARE(secondary->url(), common);

    GeneralSettings::setCloseSplitViewChoice(GeneralSettings::EnumCloseSplitViewChoice::InactiveView);
    if (tab->primaryViewActive()) {
        tab->switchActiveView();
    }
    secondary->setUrl(right);
    tab->setSplitViewEnabled(false, WithoutAnimation);
    QCOMPARE(tab->activeViewContainer(), secondary);
    QVERIFY(QMetaObject::invokeMethod(window, "goHome"));
    QTRY_COMPARE(tab->activeViewContainer()->url(), common);
    rightEdit->clear();
    page.applySettings();
    GeneralSettings::self()->load();
    QCOMPARE(Dolphin::startupUrls({}, true), QList<QUrl>({left, common}));
    tab->activeViewContainer()->setUrl(current);
    tab->setSplitViewEnabled(true, WithoutAnimation);
    QCOMPARE(tab->secondaryViewContainer()->url(), current);
    leftEdit->clear();
#ifdef Q_OS_MACOS
    const auto macShare = root.filePath(QStringLiteral("mounted share/日本語 フォルダー"));
    QVERIFY(QDir().mkpath(macShare));
    rightEdit->setText(macShare);
    const auto shareUrl = QUrl::fromLocalFile(macShare);
#else
    rightEdit->setText(QStringLiteral(R"(\\files.example.invalid\shared\日本語 フォルダー)"));
    const auto unc = QUrl::fromLocalFile(QStringLiteral("//files.example.invalid/shared/日本語 フォルダー"));
    const auto shareUrl = unc;
#endif
    page.applySettings();
    QCOMPARE(Dolphin::startupUrls({}, true), QList<QUrl>({common, shareUrl}));
    rightEdit->clear();
    page.applySettings();
    GeneralSettings::self()->load();
    QCOMPARE(Dolphin::startupUrls({}, true), QList<QUrl>({common, common}));
}

void WindowsProfileTest::returnInUrlNavigatorDoesNotTriggerRename()
{
    QTemporaryDir source;
    QTemporaryDir destination;
    QVERIFY(source.isValid());
    QVERIFY(destination.isValid());
    QFile file(source.filePath(QStringLiteral("selected.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    // Release directory watches before QTemporaryDir removes either folder.
    const auto closeWindow = qScopeGuard([this] { cleanup(); });
    window = new DolphinMainWindow();
    window->openDirectories({QUrl::fromLocalFile(source.path())}, false);
    window->show();
    auto *container = window->activeViewContainer();
    QVERIFY(container);
    auto *view = container->view();
    QTRY_COMPARE(view->itemsCount(), 1);

    auto *renameAction = window->actionCollection()->action(KStandardAction::name(KStandardAction::RenameFile));
    QVERIFY(renameAction);
    const auto originalShortcuts = renameAction->shortcuts();
    const auto restore = qScopeGuard([&] { renameAction->setShortcuts(originalShortcuts); });
    renameAction->setShortcuts({QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter), QKeySequence(Qt::Key_F2)});
    QSignalSpy renameTriggered(renameAction, &QAction::triggered);
    view->selectAll();
    QTRY_COMPARE(view->selectedItemsCount(), 1);
    QTRY_VERIFY(renameAction->isEnabled());

    auto *navigator = container->urlNavigator();
    QVERIFY(navigator);
    navigator->setUrlEditable(true);
    auto *location = navigator->editor()->lineEdit();
    QVERIFY(location);
    location->setFocus();
    QTRY_VERIFY(location->hasFocus());
    location->setText(destination.path());
    QTest::keyClick(location, Qt::Key_Return);

    QCOMPARE(renameTriggered.count(), 0);
    QTRY_COMPARE(view->url(), QUrl::fromLocalFile(destination.path()));
}

void WindowsProfileTest::detailsColumnsFitPane_data()
{
    QTest::addColumn<QList<QByteArray>>("roles");
    QTest::addColumn<bool>("manualWidths");

    const QList<QByteArray> standardRoles{"text", "size", "modificationtime", "type"};
    QTest::newRow("automatic-columns") << standardRoles << false;
    QTest::newRow("name-only") << QList<QByteArray>{"text"} << false;
    QTest::newRow("manual-columns") << standardRoles << true;
}

void WindowsProfileTest::detailsColumnsFitPane()
{
    QFETCH(QList<QByteArray>, roles);
    QFETCH(bool, manualWidths);

    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    constexpr int fileCount = 24;
    const auto name = QStringLiteral("議事録の最終確認用").repeated(8);
    for (int i = 0; i < fileCount; ++i) {
        QFile file(folder.filePath(name + QStringLiteral("-%1.txt").arg(i)));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }

    DolphinView dolphinView(QUrl::fromLocalFile(folder.path()), nullptr, DolphinView::DetailsView);
    dolphinView.setPreviewsShown(false);
    dolphinView.setVisibleRoles(roles);
    constexpr QSize narrowSize(450, 220);
    dolphinView.resize(narrowSize);
    dolphinView.show();
    QTRY_COMPARE(dolphinView.itemsCount(), fileCount);

    auto *container = dolphinView.findChild<KItemListContainer *>();
    QVERIFY(container);
    auto *view = container->controller()->view();
    QVERIFY(view->isHeaderVisible());
    QCOMPARE(view->visibleRoles(), roles);
    auto *header = view->header();
    const QHash<QByteArray, qreal> columnWidths{{"text", 740}, {"size", 120}, {"modificationtime", 190}, {"type", 140}};
    header->setAutomaticColumnResizing(!manualWidths);
    if (manualWidths) {
        header->setColumnWidths(columnWidths);
    }

    auto *horizontal = container->horizontalScrollBar();
    auto *vertical = container->verticalScrollBar();
    const auto headerExtent = [&] {
        qreal headerWidth = header->leftPadding() + header->rightPadding();
        for (const auto &role : roles) {
            headerWidth += header->columnWidth(role);
        }
        return headerWidth;
    };
    const auto &style = view->styleOption();
    const int nameWithIcon = style.iconSize + style.padding * 2 + style.fontMetrics.horizontalAdvance(QStringLiteral("議事録…"));
    QTRY_VERIFY(header->preferredColumnWidth("text") > view->size().width());
    QTRY_VERIFY(headerExtent() <= view->size().width());
    QTRY_COMPARE(horizontal->maximum(), 0);
    QVERIFY(header->columnWidth("text") >= nameWithIcon);
    for (const auto &role : roles) {
        QVERIFY(header->columnWidth(role) > 0);
    }

    QTRY_VERIFY(vertical->maximum() > 0);
    // Even an X-dominant diagonal gesture must scroll the files vertically.
    vertical->setValue(0);
    QTRY_COMPARE(view->scrollOffset(), qreal(0));
    QWheelEvent wheel({10, 10}, {10, 10}, {-80, -16}, {-240, -120}, Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
    QApplication::sendEvent(container->viewport(), &wheel);
    QTRY_VERIFY(view->scrollOffset() > 0);
    QCOMPARE(view->itemOffset(), qreal(0));

    // Give the automatic columns room for their full preferred widths.
    qreal fittingWidth = header->leftPadding() + header->rightPadding();
    for (const auto &role : roles) {
        fittingWidth += manualWidths ? columnWidths.value(role) : header->preferredColumnWidth(role);
    }
    dolphinView.resize(int(fittingWidth) + 160, narrowSize.height());
    QTRY_VERIFY(headerExtent() <= view->size().width());
    QCOMPARE(horizontal->maximum(), 0);
    if (manualWidths) {
        for (const auto &role : roles) {
            QCOMPARE(header->columnWidth(role), columnWidths.value(role));
        }
    }

    dolphinView.resize(narrowSize);
    QTRY_VERIFY(headerExtent() <= view->size().width());
    QCOMPARE(horizontal->maximum(), 0);
    QVERIFY(header->columnWidth("text") >= nameWithIcon);
    QTRY_VERIFY(vertical->maximum() > 0);

    if (manualWidths) {
        // Leave enough room to move the grip, but not for the original widths.
        dolphinView.resize(800, narrowSize.height());
        QTRY_VERIFY(view->size().width() > 700);
        auto *graphics = qobject_cast<QGraphicsView *>(container->viewport());
        QVERIFY(graphics);
        auto *viewport = graphics->viewport();
        const qreal before = header->columnWidth("text");
        const QPoint grip = graphics->mapFromScene(view->mapToScene(QPointF(header->leftPadding() + before, 8)));
        QSignalSpy finished(header, &KItemListHeader::columnWidthChangeFinished);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, grip);
        QCOMPARE(finished.size(), 0);
        QCOMPARE(header->requestedColumnWidth("text"), columnWidths.value("text"));
        QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(viewport, grip + QPoint(20, 0));
        QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, grip + QPoint(20, 0));
        QCOMPARE(finished.size(), 1);
        QVERIFY2(header->columnWidth("text") > before, "Dragging the name grip to the right must widen the displayed column");
        QVERIFY(headerExtent() <= view->size().width());
        QCOMPARE(horizontal->maximum(), 0);
    }
}

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
void WindowsProfileTest::heifMenu()
{
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    window = new DolphinMainWindow();
    const auto url = QUrl::fromLocalFile(folder.path());
    window->openDirectories({url}, false);
    const auto fixture = QStringLiteral(":/windows/data/exif-orientation.hif");
    KFileItemList items;
    for (const auto &name : {QStringLiteral("撮影 1.HIF"), QStringLiteral("撮影 2.hif")}) {
        const auto path = folder.filePath(name);
        QVERIFY(QFile::copy(fixture, path));
        items.append(KFileItem(QUrl::fromLocalFile(path)));
    }
#ifdef Q_OS_MACOS
    const auto actionName = QStringLiteral("macConvertHeifToJpeg");
#else
    const auto actionName = QStringLiteral("windowsConvertHeifToJpeg");
#endif
    const auto hasAction = [&](const KFileItemList &selection) {
        KFileItemActions actions;
        DolphinContextMenu menu(window, selection.first(), selection, url, &actions);
        return menu.findChild<QAction *>(actionName) != nullptr;
    };
    KFileItemList single;
    single.append(items.first());
    QVERIFY(hasAction(single));
    {
        KFileItemActions actions;
        DolphinContextMenu menu(window, items.first(), items, url, &actions);
        auto *action = menu.findChild<QAction *>(actionName);
        QVERIFY(action);
        QVERIFY(menu.actions().contains(action));
        QCOMPARE(action->text(), QStringLiteral("jpegに変換"));
        action->trigger();
    }
    // The menu is already gone when the asynchronous conversion finishes.
    const auto jpg = folder.filePath(QStringLiteral("撮影 1.jpg"));
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(jpg) && QFile::exists(folder.filePath(QStringLiteral("撮影 2.jpg"))), 15000);
    items.append(KFileItem(QUrl::fromLocalFile(jpg)));
    QVERIFY(!hasAction(items));
    const auto directory = folder.filePath(QStringLiteral("folder.HIF"));
    QVERIFY(QDir().mkpath(directory));
    single.clear();
    single.append(KFileItem(QUrl::fromLocalFile(directory)));
    QVERIFY(!hasAction(single));
}
#endif

#ifdef Q_OS_MACOS
void WindowsProfileTest::macDetailsFolderNameWidth_data()
{
    QTest::addColumn<Qt::LayoutDirection>("direction");
    QTest::newRow("ltr") << Qt::LeftToRight;
    QTest::newRow("rtl") << Qt::RightToLeft;
}

void WindowsProfileTest::macDetailsFolderNameWidth()
{
    QFETCH(Qt::LayoutDirection, direction);
    const auto previousDirection = QApplication::layoutDirection();
    const auto restoreDirection = qScopeGuard([previousDirection] {
        QApplication::setLayoutDirection(previousDirection);
    });
    QApplication::setLayoutDirection(direction);

    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QString directoryName = QStringLiteral("Weekly Recording Notes and Working Material");
    const QString fileName = directoryName + QStringLiteral(".txt");
    QVERIFY(QDir(folder.path()).mkdir(directoryName));
    QFile file(folder.filePath(fileName));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    const bool globalViewProps = GeneralSettings::globalViewProps();
    const auto restoreViewProps = qScopeGuard([globalViewProps] {
        GeneralSettings::setGlobalViewProps(globalViewProps);
    });
    GeneralSettings::setGlobalViewProps(false);

    class MeasurementView : public DolphinItemListView
    {
    public:
        using DolphinItemListView::setStyleOption;
        using DolphinItemListView::visibleItemListWidgets;
    };
    auto *model = new KFileItemModel();
    auto *view = new MeasurementView();
    KItemListContainer container(new KItemListController(model, view));
    view->setViewMode(DolphinView::DetailsView);
    QCOMPARE(view->itemLayout(), KFileItemListView::DetailsLayout);
    QVERIFY(view->styleOption().macDetailsView);

    model->loadDirectory(QUrl::fromLocalFile(folder.path()));
    QTRY_COMPARE(model->count(), 2);
    const int directoryIndex = model->index(QUrl::fromLocalFile(folder.filePath(directoryName)));
    const int fileIndex = model->index(QUrl::fromLocalFile(file.fileName()));
    QVERIFY(directoryIndex >= 0);
    QVERIFY(fileIndex >= 0);

    view->setZoomLevel(ZoomLevelInfo::minimumLevel());
    QCOMPARE(view->styleOption().iconSize, 16);
    view->setPreviewsShown(true);
    view->setZoomLevel(ZoomLevelInfo::minimumLevel() + 1);
    QCOMPARE(view->styleOption().iconSize, 22);
    view->setPreviewsShown(false);
    QCOMPARE(view->styleOption().iconSize, 16);
    view->setPreviewsShown(true);
    QCOMPARE(view->styleOption().iconSize, 22);

    QFont regularFont(QStringLiteral("Arial"), 18);
    regularFont.setStyleName(QStringLiteral("Regular"));
    QFont folderFont = regularFont;
    folderFont.setStyleName(QString());
    folderFont.setWeight(QFont::DemiBold);
    const int expectedFolderWidthDifference =
        QFontMetrics(folderFont).horizontalAdvance(directoryName) - QFontMetrics(regularFont).horizontalAdvance(directoryName);
    QVERIFY(expectedFolderWidthDifference != 0);

    const auto applyMeasurementFont = [&] {
        auto style = view->styleOption();
        style.font = regularFont;
        style.fontMetrics = QFontMetrics(regularFont);
        view->setStyleOption(style);
    };
    const auto preferredNameWidth = [&](int index) {
        return view->widgetCreator()->preferredRoleColumnWidth("text", index, view);
    };
    applyMeasurementFont();
    const qreal detailsFolderWidth = preferredNameWidth(directoryIndex);
    const qreal detailsFileWidth = preferredNameWidth(fileIndex);

    view->setViewMode(DolphinView::ColumnsView);
    QCOMPARE(view->itemLayout(), KFileItemListView::DetailsLayout);
    QVERIFY(!view->styleOption().macDetailsView);
    QCOMPARE(view->styleOption().iconSize, 22);
    applyMeasurementFont();
    QCOMPARE(detailsFolderWidth - preferredNameWidth(directoryIndex), qreal(expectedFolderWidthDifference + 9));
    QCOMPARE(detailsFileWidth - preferredNameWidth(fileIndex), qreal(9));

    view->setViewMode(DolphinView::DetailsView);
    QVERIFY(view->styleOption().macDetailsView);
    view->setVisibleRoles({"text", "size"});
    view->setSupportsItemExpanding(true);
    container.resize(800, 200);
    container.show();

    const auto widgetAt = [view](int index) -> KItemListWidget * {
        for (auto *item : view->visibleItemListWidgets()) {
            if (item->index() == index) {
                return item;
            }
        }
        return nullptr;
    };
    QTRY_VERIFY(widgetAt(directoryIndex) && widgetAt(fileIndex));
    QTRY_VERIFY(!widgetAt(directoryIndex)->expansionToggleRect().isEmpty());
    const auto *header = view->header();
    const qreal nameColumnWidth = header->columnWidth("text");
    const qreal otherColumnWidth = header->columnWidth("size");
    const QRectF arrow = widgetAt(directoryIndex)->expansionToggleRect();
    const QRectF fileText = widgetAt(fileIndex)->textRect();
    QTRY_COMPARE(container.horizontalScrollBar()->maximum(), 0);
    auto *directoryWidget = widgetAt(directoryIndex);
    QVERIFY(view->isAboveExpansionToggle(directoryIndex, directoryWidget->mapToItem(view, arrow.center())));
    auto *fileWidget = widgetAt(fileIndex);
    QVERIFY(view->isAboveText(fileIndex, fileWidget->mapToItem(view, fileText.center())));

    auto options = view->styleOption();
    options.macDetailsView = false;
    view->setStyleOption(options);
    const int delta = direction == Qt::LeftToRight ? 9 : -9;
    QCOMPARE(arrow, widgetAt(directoryIndex)->expansionToggleRect().translated(delta, 0));
    QCOMPARE(fileText, widgetAt(fileIndex)->textRect().translated(delta, 0));
    QCOMPARE(header->columnWidth("text"), nameColumnWidth);
    QCOMPARE(header->columnWidth("size"), otherColumnWidth);
    QCOMPARE(container.horizontalScrollBar()->maximum(), 0);
}

void WindowsProfileTest::finderMenu()
{
    window = new DolphinMainWindow();
    window->openDirectories({QUrl::fromLocalFile(root.path())}, false);
    KFileItemList items;
    for (const QString &name : {QStringLiteral("日本語 #.txt"), QStringLiteral("二つ目 🐬.txt")}) {
        QFile file(root.filePath(name));
        QVERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        file.close();
        items.append(KFileItem(QUrl::fromLocalFile(file.fileName())));
    }
    KFileItemActions actions;
    DolphinContextMenu menu(window, items.first(), items, QUrl::fromLocalFile(root.path()), &actions);
    QStringList actionNames;
    for (const auto *action : menu.actions()) {
        actionNames << action->objectName();
    }
    QVERIFY(actionNames.contains(QStringLiteral("macRevealInFinder")));
    QVERIFY(actionNames.contains(QStringLiteral("macOpenDefault")));
    QVERIFY(actionNames.size() > 2);
}
#endif

#ifndef QT_NO_ACCESSIBILITY
void WindowsProfileTest::accessibleFocusOnEmptyList()
{
    QTemporaryDir emptyDir;
    QVERIFY(emptyDir.isValid());
    DolphinView view(QUrl::fromLocalFile(emptyDir.path()), nullptr);
    auto *container = view.findChild<KItemListContainer *>();
    QVERIFY(container);
    auto *list = container->controller()->view();
    auto *accessible = static_cast<KItemListViewAccessible *>(QAccessible::queryAccessibleInterface(list));
    QVERIFY(accessible);
    QCOMPARE(accessible->childCount(), 0);

    // An empty view must announce the list itself, with no child index.
    static QObject *target;
    static int child;
    target = nullptr;
    child = 0;
    const auto previous = QAccessible::installUpdateHandler([](QAccessibleEvent *event) {
        if (event->type() == QAccessible::Focus) {
            target = event->object();
            child = event->child();
        }
    });
    const auto restore = qScopeGuard([&] {
        QAccessible::installUpdateHandler(previous);
        target = nullptr;
    });
    accessible->setAccessibleFocusAndAnnounceAll();
    QCOMPARE(target, list);
    QCOMPARE(child, -1);
}

void WindowsProfileTest::accessibleChildrenAndSelectionAreOrderIndependent()
{
    QTemporaryDir itemsDir;
    QVERIFY(itemsDir.isValid());
    const QStringList names{QStringLiteral("accessible-a.txt"), QStringLiteral("accessible-b.txt"), QStringLiteral("accessible-c.txt")};
    for (const QString &name : names) {
        QFile file(itemsDir.filePath(name));
        QVERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    }

    DolphinView view(QUrl::fromLocalFile(itemsDir.path()), nullptr);
    QTRY_COMPARE(view.itemsCount(), names.size());
    auto *container = view.findChild<KItemListContainer *>();
    QVERIFY(container);
    auto *list = container->controller()->view();
    auto *accessible = QAccessible::queryAccessibleInterface(list);
    QVERIFY(accessible);
    QCOMPARE(accessible->childCount(), 3);

    // Requesting earlier rows must not shift delegates Qt has already seen.
    auto *last = accessible->child(2);
    QVERIFY(last);
    const auto items = view.items();
    for (int i = 0; i < items.size(); ++i) {
        auto *item = accessible->child(i);
        QVERIFY(item);
        QCOMPARE(accessible->indexOfChild(item), i);
        QCOMPARE(item->text(QAccessible::Name), items.at(i).name());
    }
    QCOMPARE(accessible->child(2), last);

    auto *selection = accessible->selectionInterface();
    QVERIFY(selection);
    QVERIFY(selection->selectAll());
    const auto selected = selection->selectedItems();
    QCOMPARE(selected.size(), 3);
    for (int i = 0; i < selected.size(); ++i) {
        QCOMPARE(selection->selectedItem(i), selected.at(i));
    }
    QVERIFY(!selection->selectedItem(-1));
    QVERIFY(!selection->selectedItem(selected.size()));
}
#endif

void WindowsProfileTest::cleanup()
{
    delete window;
    window = nullptr;
}

int main(int argc, char **argv)
{
    // Qt test-mode locations are shared with other test executables. Set aside
    // only this test's scratch files and restore them after Qt flushes settings.
    QStandardPaths::setTestModeEnabled(true);
#ifdef Q_OS_MACOS
    const auto testRoot = QDir::cleanPath(QDir::homePath() + QStringLiteral("/.qttest"));
#else
    // MSYS2 can put TEMP on another drive. QDir::rename cannot move
    // view_properties/global across volumes when restoring the test profile.
    const auto testRoot = QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));
    if (!testRoot.endsWith(QStringLiteral("/qttest"))) {
        return 1;
    }
#endif
    const auto rootInfo = QFileInfo(testRoot);
    if ((rootInfo.exists() && (!rootInfo.isDir() || rootInfo.isSymLink())) || !QDir().mkpath(testRoot)) {
        return 1;
    }
    // Roaming and local Qt test data need not be on the same drive.
    struct IsolatedItem {
        QString path;
        std::unique_ptr<QTemporaryDir> scratch;
    };
    std::vector<IsolatedItem> isolated;
    const auto restore = qScopeGuard([&] {
        for (const auto &[path, scratch] : isolated) {
            const auto saved = scratch->filePath(QStringLiteral("saved"));
            if ((QFile::exists(path) && !QDir().rename(path, scratch->filePath(QStringLiteral("output"))))
                || (QFile::exists(saved) && !QDir().rename(saved, path))) {
                scratch->setAutoRemove(false);
                qFatal("Could not restore Qt test item. See %s", qPrintable(scratch->path()));
            }
        }
    });
    QApplication app(argc, argv);
    KAboutData::setApplicationData(KAboutData(QStringLiteral("dolphin"), QStringLiteral("Dolphin"), QStringLiteral("test")));
    const auto data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const auto config = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const auto roaming = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
#ifdef Q_OS_MACOS
    const auto state = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation);
    const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    const auto isInsideTestRoot = [&testRoot](const QString &path) {
        const auto clean = QDir::cleanPath(path);
        return clean.startsWith(testRoot + QLatin1Char('/'));
    };
    if (!isInsideTestRoot(data) || !isInsideTestRoot(config) || !isInsideTestRoot(roaming) || !isInsideTestRoot(state) || !isInsideTestRoot(cache)) {
        return 1;
    }
    if (QDir::cleanPath(data) != testRoot + QStringLiteral("/Library/Application Support")
        || QDir::cleanPath(config) != testRoot + QStringLiteral("/Library/Preferences")
        || QDir::cleanPath(roaming) != testRoot + QStringLiteral("/Library/Application Support/dolphin")
        || QDir::cleanPath(state) != testRoot + QStringLiteral("/Library/Preferences/State")
        || QDir::cleanPath(cache) != testRoot + QStringLiteral("/Library/Caches/dolphin")) {
        return 1;
    }
    for (const auto &directory : {testRoot, QFileInfo(data).absolutePath(), QFileInfo(config).absolutePath(), QFileInfo(roaming).absolutePath(), QFileInfo(state).absolutePath(), QFileInfo(cache).absolutePath()}) {
        if (QFileInfo(directory).isSymLink()) {
            return 1;
        }
    }
    const auto noSymlinkParents = [&testRoot](const QString &path) {
        auto directory = QFileInfo(path).absolutePath();
        while (directory.startsWith(testRoot + QLatin1Char('/'))) {
            const QFileInfo info(directory);
            if (info.isSymLink() || (info.exists() && !info.isDir())) {
                return false;
            }
            directory = QFileInfo(directory).absolutePath();
        }
        return true;
    };
#else
    if (!data.endsWith(QStringLiteral("/qttest")) || !roaming.endsWith(QStringLiteral("/qttest/dolphin"))
        || data != QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)) {
        return 1;
    }
#endif
    const auto args = app.arguments();
    const bool checkProfile = args.value(1) == QLatin1String("--check-saved-profile");
    if (checkProfile || args.value(1) == QLatin1String("--check-saved-homes")) {
        // A fresh process must read the saved homes without repeating initialization.
        if (args.size() != 5 || !QFile::exists(config + QStringLiteral("/dolphinrc")) || WindowsDefaults::initialize()) {
            return 1;
        }
        const auto expected = QList<QUrl>{QUrl::fromLocalFile(args.value(3)), QUrl::fromLocalFile(args.value(4))};
#ifdef Q_OS_MACOS
        const auto sameLocalPath = [](const QUrl &actual, const QUrl &wanted) {
            const QString expectedPath = QFileInfo(wanted.toLocalFile()).canonicalFilePath();
            return !expectedPath.isEmpty() && actual.isLocalFile() && QFileInfo(actual.toLocalFile()).canonicalFilePath() == expectedPath;
        };
#else
        const auto sameLocalPath = [](const QUrl &actual, const QUrl &wanted) { return actual == wanted; };
#endif
        const auto homes = Dolphin::startupUrls({}, true);
        bool valid = !GeneralSettings::splitView() && sameLocalPath(Dolphin::homeUrl(), QUrl::fromLocalFile(args.value(2)))
            && homes.size() == 2 && sameLocalPath(homes.at(0), expected.at(0)) && sameLocalPath(homes.at(1), expected.at(1));
        if (checkProfile) {
            // After removing the team bookmark, workspace (the common home) must be second.
            const auto *places = DolphinPlacesModelSingleton::instance().placesModel();
            valid = valid && sameLocalPath(places->url(places->index(1, 0)), QUrl::fromLocalFile(args.at(2)))
                && sameLocalPath(places->url(places->index(2, 0)), QUrl::fromLocalFile(QDir::homePath()));
        }
        return valid ? 0 : 1;
    }
    QStringList paths{roaming + QStringLiteral("/view_properties/global")};
#ifdef Q_OS_MACOS
    const auto configFiles = config;
    const auto stateFiles = state;
#else
    const auto configFiles = data;
    const auto stateFiles = data + QStringLiteral("/State");
#endif
    paths << configFiles + QStringLiteral("/dolphinrc") << configFiles + QStringLiteral("/kservicemenurc") << stateFiles + QStringLiteral("/dolphinstaterc");
    for (const auto *file : {"user-places.xbel", "user-places.xbel.bak", "user-places.xbel.tbcache", "Dolphin-m-home/folders.json", "kxmlgui5/dolphin/dolphinui.rc"}) {
        paths << data + QLatin1Char('/') + QString::fromLatin1(file);
    }
    for (const auto &path : paths) {
        const QFileInfo item(path);
#ifdef Q_OS_MACOS
        if (!isInsideTestRoot(path) || item.isSymLink() || (item.exists() && !item.isFile() && !item.isDir()) || !noSymlinkParents(path)) {
            return 1;
        }
#endif
        if (item.isSymLink() || !QDir().mkpath(item.absolutePath())) {
            return 1;
        }
        auto scratch = std::make_unique<QTemporaryDir>(item.absolutePath() + QStringLiteral("/windowsprofiletest-XXXXXX"));
        if (!scratch->isValid() || (item.exists() && !QDir().rename(path, scratch->filePath(QStringLiteral("saved"))))) {
            return 1;
        }
        isolated.push_back({path, std::move(scratch)});
    }
    if (args.value(1) == QLatin1String("--check-incomplete-profile")) {
        const auto member = args.value(2);
        const auto team = args.value(3);
        const auto json = data + QStringLiteral("/Dolphin-m-home/folders.json");
        if (!writeJson(json,
                       {{QStringLiteral("DROPBOX_MEMBER_DIR"), member},
                        {QStringLiteral("DROPBOX_TEAM_DIR"), team},
                        {QStringLiteral("GITHUB_WORKSPACE_DIR"), args.value(4)}})
            || !WindowsDefaults::initialize()) {
            return 1;
        }
        const auto left = QFileInfo(member).isDir() ? member : QString();
        const auto right = QFileInfo(team).isDir() ? team : QString();
        const auto common = QUrl::fromLocalFile(left.isEmpty() ? QDir::homePath() : left);
        const QList<QUrl> expected{common, right.isEmpty() ? common : QUrl::fromLocalFile(right)};
        return GeneralSettings::splitView() && !GeneralSettings::rememberOpenedTabs() && GeneralSettings::leftHomeUrl() == left
                && GeneralSettings::rightHomeUrl() == right && Dolphin::homeUrl() == common && Dolphin::startupUrls({}, true) == expected
            ? 0
            : 1;
    }
    WindowsProfileTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "windowsprofiletest.moc"
