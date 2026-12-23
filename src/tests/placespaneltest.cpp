/*
 * SPDX-FileCopyrightText: 2026 Sebastian Englbrecht
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "panels/places/placespanel.h"

#include <KFilePlacesModel>
#include <KLocalizedString>

#include <QApplication>
#include <QContextMenuEvent>
#include <QItemSelectionModel>
#include <QMenu>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#ifdef Q_OS_MACOS
#include "dolphin_placespanelsettings.h"

#include <KConfig>
#include <KConfigGroup>

#include <QScopeGuard>
#endif

// Select the given index and open context menu via keyboard event.
static void triggerContextMenuForIndex(KFilePlacesView &view, const QModelIndex &index)
{
    view.selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
    QContextMenuEvent event(QContextMenuEvent::Keyboard, QPoint(), QPoint());
    QApplication::sendEvent(&view, &event);
}

// Open context menu with no item selected (empty-area behaviour).
static void triggerContextMenuEmptyArea(KFilePlacesView &view)
{
    view.selectionModel()->clearCurrentIndex();
    view.selectionModel()->clearSelection();
    QContextMenuEvent event(QContextMenuEvent::Keyboard, QPoint(), QPoint());
    QApplication::sendEvent(&view, &event);
}

// Collect visible action texts from the menu (top-level, non-separator, visible only).
static QStringList visibleMenuActionTexts(QMenu *menu)
{
    QStringList texts;
    for (QAction *action : menu->actions()) {
        if (!action->isSeparator() && action->isVisible()) {
            texts << action->text();
        }
    }
    return texts;
}

class PlacesPanelTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();

    void testOpenInSplitViewVisibleForPlace();
    void testOpenInSplitViewHiddenForEmptyArea();
    void testOpenInSplitViewEmitsSignal();
    void testConfigureTrashVisibleForTrash();
    void testConfigureTrashHiddenForOtherPlaces();
    void testCustomContextMenuActionsInEmptyArea();
    void testCustomContextMenuActionsHiddenForItems();
    void testCustomContextMenuActionsRoundTrip();
#ifdef Q_OS_MACOS
    void testMacDeviceRows();
    void testAppleApfsPlaceholders();
    void testMacSystemMounts();
    void testMacViewportMargins();
#endif

private:
    // Find the first model index whose URL matches the given scheme.
    QModelIndex indexForScheme(KFilePlacesModel *model, const QString &scheme) const;

    QTemporaryDir m_tmpHome;
};

void PlacesPanelTest::initTestCase()
{
    QVERIFY(m_tmpHome.isValid());
    qputenv("HOME", m_tmpHome.path().toUtf8());
    QStandardPaths::setTestModeEnabled(true);

#ifdef Q_OS_MACOS
    // Exercise the actual KFilePlacesModel and KFilePlacesView against Solid's fake backend.
    QString hardware = QStringLiteral(R"(<machine>
        <device udi="/org/kde/solid/fakehw/computer"><property key="name">Computer</property></device>
        <device udi="/org/kde/solid/fakehw/removable">
            <property key="parent">/org/kde/solid/fakehw/computer</property>
            <property key="interfaces">StorageDrive,Block</property>
            <property key="isRemovable">true</property>
        </device>)");
    const auto addVolume = [&hardware](const QString &id, const QString &parent, const QString &name, const QString &label, const QString &mountPoint) {
        hardware += QStringLiteral(R"(
        <device udi="/org/kde/solid/fakehw/%1">
            <property key="parent">/org/kde/solid/fakehw/%2</property>
            <property key="name">%3</property>
            <property key="description">%3</property>
            <property key="product">%3</property>
            <property key="interfaces">Block,StorageVolume,StorageAccess</property>
            <property key="isIgnored">false</property>
            <property key="isMounted">true</property>
            <property key="usage">filesystem</property>
            <property key="label">%4</property>
            <property key="mountPoint">%5</property>
        </device>)")
                        .arg(id, parent, name, label, mountPoint.toHtmlEscaped());
    };
    const QString apfsName = QStringLiteral("AppleAPFSMedia");
    addVolume(QStringLiteral("fixed-media"), QStringLiteral("computer"), apfsName, {}, {});
    addVolume(QStringLiteral("removable-media"), QStringLiteral("removable"), apfsName, {}, {});
    addVolume(QStringLiteral("mounted-volume"), QStringLiteral("removable"), apfsName, {}, m_tmpHome.path());
    addVolume(QStringLiteral("labelled-volume"), QStringLiteral("computer"), apfsName, apfsName, {});
    addVolume(QStringLiteral("different-name"), QStringLiteral("computer"), apfsName + QStringLiteral(" (2)"), {}, {});
    const QString computer = QStringLiteral("computer");
    const QString removable = QStringLiteral("removable");
    const QString runtime = QStringLiteral("iOS Simulator");
    addVolume(QStringLiteral("asset"), removable, runtime, runtime, QStringLiteral("/System/Library/AssetsV2/asset/.AssetData"));
    addVolume(QStringLiteral("ddi"), removable, runtime, runtime, QStringLiteral("/System/Developer"));
    addVolume(QStringLiteral("core-simulator"), removable, runtime, runtime, QStringLiteral("/Library/Developer/CoreSimulator/Volumes/iOS_21F79"));
    addVolume(QStringLiteral("cryptex"), removable, runtime, runtime, QStringLiteral("/private/var/run/com.apple.security.cryptexd/mnt/iOS"));
    addVolume(QStringLiteral("cryptex-alias"), removable, runtime, runtime, QStringLiteral("/var/run/com.apple.security.cryptexd/mnt/tvOS"));
    addVolume(QStringLiteral("support"), computer, runtime, runtime, QStringLiteral("/System/Volumes/Preboot"));
    addVolume(QStringLiteral("preboot-cryptex"), computer, runtime, runtime, QStringLiteral("/System/Volumes/Preboot/Cryptexes/OS"));
    addVolume(QStringLiteral("external"), removable, runtime, runtime, QStringLiteral("/Volumes/iOS Simulator"));
    addVolume(QStringLiteral("root"), computer, runtime, runtime, QStringLiteral("/"));
    addVolume(QStringLiteral("lookalike"), computer, runtime, runtime, QStringLiteral("/System/Library/AssetsV2-custom/data"));
    addVolume(QStringLiteral("data-descendant"), computer, runtime, runtime, QStringLiteral("/System/Volumes/Data/Volumes/Ordinary"));
    addVolume(QStringLiteral("host"), computer, runtime, runtime, QStringLiteral("//server/System/Library/AssetsV2/share"));
    hardware += QStringLiteral("</machine>");

    QFile fakeHardware(m_tmpHome.filePath(QStringLiteral("solid-devices.xml")));
    QVERIFY(fakeHardware.open(QIODevice::WriteOnly));
    const QByteArray contents = hardware.toUtf8();
    QCOMPARE(fakeHardware.write(contents), contents.size());
    fakeHardware.close();
    qputenv("SOLID_FAKEHW", QFile::encodeName(fakeHardware.fileName()));
#endif
}

void PlacesPanelTest::cleanupTestCase()
{
    const QString bookmarks = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/user-places.xbel";
    QFile::remove(bookmarks);
}

QModelIndex PlacesPanelTest::indexForScheme(KFilePlacesModel *model, const QString &scheme) const
{
    for (int row = 0; row < model->rowCount(); ++row) {
        const QModelIndex idx = model->index(row, 0);
        if (model->url(idx).scheme() == scheme) {
            return idx;
        }
    }
    return {};
}

void PlacesPanelTest::testOpenInSplitViewVisibleForPlace()
{
    PlacesPanel panel(nullptr);
    auto *model = qobject_cast<KFilePlacesModel *>(panel.model());
    QVERIFY(model);

    // Home is the first place and always has a valid URL.
    const QModelIndex homeIndex = model->index(0, 0);
    QVERIFY(homeIndex.isValid());
    QVERIFY(model->url(homeIndex).isValid());

    QStringList visibleActions;
    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&visibleActions](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &visibleActions]() {
                visibleActions = visibleMenuActionTexts(menu);
                menu->close();
            });
        },
        Qt::SingleShotConnection);

    triggerContextMenuForIndex(panel, homeIndex);

    QVERIFY(visibleActions.contains(i18nc("@action:inmenu", "Open in Split View")));
}

void PlacesPanelTest::testOpenInSplitViewHiddenForEmptyArea()
{
    PlacesPanel panel(nullptr);

    QStringList visibleActions;
    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&visibleActions](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &visibleActions]() {
                visibleActions = visibleMenuActionTexts(menu);
                menu->close();
            });
        },
        Qt::SingleShotConnection);

    triggerContextMenuEmptyArea(panel);

    QVERIFY(!visibleActions.contains(i18nc("@action:inmenu", "Open in Split View")));
}

void PlacesPanelTest::testOpenInSplitViewEmitsSignal()
{
    PlacesPanel panel(nullptr);
    auto *model = qobject_cast<KFilePlacesModel *>(panel.model());
    QVERIFY(model);

    const QModelIndex homeIndex = model->index(0, 0);
    QVERIFY(homeIndex.isValid());
    const QUrl homeUrl = model->url(homeIndex);

    QSignalSpy splitSpy(&panel, &PlacesPanel::openInSplitViewRequested);

    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu]() {
                for (QAction *action : menu->actions()) {
                    if (action->isVisible() && action->text() == i18nc("@action:inmenu", "Open in Split View")) {
                        menu->setActiveAction(action);
                        QTest::keyClick(menu, Qt::Key_Return);
                        return;
                    }
                }
                menu->close();
            });
        },
        Qt::SingleShotConnection);

    triggerContextMenuForIndex(panel, homeIndex);

    QCOMPARE(splitSpy.count(), 1);
    QCOMPARE(splitSpy.first().first().toUrl(), homeUrl);
}

void PlacesPanelTest::testConfigureTrashVisibleForTrash()
{
    PlacesPanel panel(nullptr);
    auto *model = qobject_cast<KFilePlacesModel *>(panel.model());
    QVERIFY(model);

    const QModelIndex trashIndex = indexForScheme(model, QStringLiteral("trash"));
    if (!trashIndex.isValid()) {
        QSKIP("No trash place in model");
    }

    QStringList visibleActions;
    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&visibleActions](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &visibleActions]() {
                visibleActions = visibleMenuActionTexts(menu);
                menu->close();
            });
        },
        Qt::SingleShotConnection);

    triggerContextMenuForIndex(panel, trashIndex);

    QVERIFY(visibleActions.contains(i18nc("@action:inmenu", "Configure Trash…")));
}

void PlacesPanelTest::testConfigureTrashHiddenForOtherPlaces()
{
    PlacesPanel panel(nullptr);
    auto *model = qobject_cast<KFilePlacesModel *>(panel.model());
    QVERIFY(model);

    const QModelIndex homeIndex = model->index(0, 0);
    QVERIFY(homeIndex.isValid());
    QCOMPARE(model->url(homeIndex).scheme(), QStringLiteral("file"));

    QStringList visibleActions;
    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&visibleActions](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &visibleActions]() {
                visibleActions = visibleMenuActionTexts(menu);
                menu->close();
            });
        },
        Qt::SingleShotConnection);

    triggerContextMenuForIndex(panel, homeIndex);

    QVERIFY(!visibleActions.contains(i18nc("@action:inmenu", "Configure Trash…")));
}

void PlacesPanelTest::testCustomContextMenuActionsInEmptyArea()
{
    PlacesPanel panel(nullptr);

    QAction customAction(QStringLiteral("TestCustomAction"));
    panel.setCustomContextMenuActions({&customAction});

    QStringList allActions;
    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&allActions](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &allActions]() {
                for (QAction *action : menu->actions()) {
                    if (!action->isSeparator()) {
                        allActions << action->text();
                    }
                }
                menu->close();
            });
        },
        Qt::SingleShotConnection);

    triggerContextMenuEmptyArea(panel);

    QVERIFY(allActions.contains(QStringLiteral("TestCustomAction")));
}

void PlacesPanelTest::testCustomContextMenuActionsHiddenForItems()
{
    PlacesPanel panel(nullptr);
    auto *model = qobject_cast<KFilePlacesModel *>(panel.model());
    QVERIFY(model);

    QAction customAction(QStringLiteral("TestCustomActionForItem"));
    panel.setCustomContextMenuActions({&customAction});

    const QModelIndex homeIndex = model->index(0, 0);
    QVERIFY(homeIndex.isValid());

    QStringList allActions;
    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&allActions](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &allActions]() {
                for (QAction *action : menu->actions()) {
                    if (!action->isSeparator()) {
                        allActions << action->text();
                    }
                }
                menu->close();
            });
        },
        Qt::SingleShotConnection);

    triggerContextMenuForIndex(panel, homeIndex);

    QVERIFY(!allActions.contains(QStringLiteral("TestCustomActionForItem")));
}

void PlacesPanelTest::testCustomContextMenuActionsRoundTrip()
{
    PlacesPanel panel(nullptr);
    auto *model = qobject_cast<KFilePlacesModel *>(panel.model());
    QVERIFY(model);

    QAction customAction(QStringLiteral("TestRoundTripAction"));
    panel.setCustomContextMenuActions({&customAction});

    const QModelIndex homeIndex = model->index(0, 0);
    QVERIFY(homeIndex.isValid());

    // First: open item menu — custom action must not appear.
    QStringList itemMenuActions;
    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&itemMenuActions](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &itemMenuActions]() {
                for (QAction *action : menu->actions()) {
                    if (!action->isSeparator()) {
                        itemMenuActions << action->text();
                    }
                }
                menu->close();
            });
        },
        Qt::SingleShotConnection);
    triggerContextMenuForIndex(panel, homeIndex);

    QVERIFY(!itemMenuActions.contains(QStringLiteral("TestRoundTripAction")));

    // Second: open empty-area menu — custom action must be re-added.
    QStringList emptyAreaActions;
    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&emptyAreaActions](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &emptyAreaActions]() {
                for (QAction *action : menu->actions()) {
                    if (!action->isSeparator()) {
                        emptyAreaActions << action->text();
                    }
                }
                menu->close();
            });
        },
        Qt::SingleShotConnection);
    triggerContextMenuEmptyArea(panel);

    QVERIFY(emptyAreaActions.contains(QStringLiteral("TestRoundTripAction")));
}

#ifdef Q_OS_MACOS
static QModelIndex findDevice(KFilePlacesModel *model, const QString &name)
{
    const QString udi = QStringLiteral("/org/kde/solid/fakehw/") + name;
    for (int row = 0; row < model->rowCount(); ++row) {
        const QModelIndex index = model->index(row, 0);
        if (model->deviceForIndex(index).udi() == udi) {
            return index;
        }
    }
    return {};
}

void PlacesPanelTest::testMacDeviceRows()
{
    // Solid enumerates these devices on the next event loop turn.
    KFilePlacesModel model;
    const int initialRows = model.rowCount();
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
    QTRY_VERIFY(findDevice(&model, QStringLiteral("root")).isValid());
    const auto home = findDevice(&model, QStringLiteral("mounted-volume"));
    const auto external = findDevice(&model, QStringLiteral("external"));
    QVERIFY(home.isValid());
    QVERIFY(external.isValid());
    QVERIFY(!model.isTeardownAllowed(findDevice(&model, QStringLiteral("root"))));
    QCOMPARE(model.url(home), QUrl::fromLocalFile(m_tmpHome.path()));
    QVERIFY(!model.isTeardownAllowed(home));
    QCOMPARE(model.url(external), QUrl::fromLocalFile(QStringLiteral("/Volumes/iOS Simulator")));
    QVERIFY(model.isTeardownAllowed(external));

    int added = 0;
    bool batch = false;
    for (const auto &change : inserted) {
        const int first = change.at(1).toInt();
        const int last = change.at(2).toInt();
        QVERIFY(first >= 0 && first <= initialRows + added && first <= last);
        added += last - first + 1;
        batch |= last > first;
    }
    QCOMPARE(model.rowCount(), initialRows + added);
    QVERIFY(batch);
}

void PlacesPanelTest::testAppleApfsPlaceholders()
{
    auto *settings = PlacesPanelSettings::self();
    const bool previousFilter = settings->hideAppleApfsMedia();
    const auto restoreFilter = qScopeGuard([settings, previousFilter]() {
        settings->setHideAppleApfsMedia(previousFilter);
        settings->save();
    });
    settings->setHideAppleApfsMedia(true);
    QVERIFY(settings->save());

    PlacesPanel first(nullptr);
    PlacesPanel second(nullptr);
    auto *model = qobject_cast<KFilePlacesModel *>(first.model());
    QVERIFY(model);
    QCOMPARE(first.model(), second.model());

    const QString fixedName = QStringLiteral("fixed-media");
    QTRY_VERIFY(findDevice(model, fixedName).isValid());
    const QPersistentModelIndex fixed(findDevice(model, fixedName));
    const QPersistentModelIndex removable(findDevice(model, QStringLiteral("removable-media")));
    QVERIFY(removable.isValid());
    QCOMPARE(model->groupType(fixed), KFilePlacesModel::DevicesType);
    QCOMPARE(model->groupType(removable), KFilePlacesModel::RemovableDevicesType);
    QVERIFY(model->url(fixed).isEmpty());
    QCOMPARE(model->deviceAccessibility(fixed), KFilePlacesModel::Accessible);

    const QUrl bookmarkUrl = QUrl::fromLocalFile(m_tmpHome.filePath(QStringLiteral("bookmark")));
    model->addPlace(QStringLiteral("AppleAPFSMedia"), bookmarkUrl);
    const QPersistentModelIndex bookmark(model->closestItem(bookmarkUrl));
    QVERIFY(bookmark.isValid());
    QCOMPARE(model->url(bookmark), bookmarkUrl);
    const auto removeBookmark = qScopeGuard([model, bookmark]() {
        model->removePlace(bookmark);
    });

    first.doItemsLayout();
    second.doItemsLayout();
    QVERIFY(first.isRowHidden(fixed.row()));
    QVERIFY(first.isRowHidden(removable.row()));
    QVERIFY(second.isRowHidden(fixed.row()));
    QVERIFY(second.isRowHidden(removable.row()));
    QVERIFY(!first.isRowHidden(bookmark.row()));
    QVERIFY(!model->isHidden(fixed));
    for (const auto &name : {QStringLiteral("mounted-volume"), QStringLiteral("labelled-volume"), QStringLiteral("different-name")}) {
        const QModelIndex index = findDevice(model, name);
        QVERIFY(index.isValid());
        QVERIFY(!first.isRowHidden(index.row()));
    }

    // Manual and group visibility retain their own metadata and Show All behavior.
    const auto restoreVisibility = qScopeGuard([model, fixed]() {
        model->setGroupHidden(KFilePlacesModel::RemovableDevicesType, false);
        model->setPlaceHidden(fixed, false);
    });
    model->setPlaceHidden(fixed, true);
    model->setGroupHidden(KFilePlacesModel::RemovableDevicesType, true);
    first.setShowAll(true);
    first.doItemsLayout();
    QVERIFY(first.isRowHidden(fixed.row()));
    QVERIFY(first.isRowHidden(removable.row()));

    bool wasChecked = false;
    connect(
        &first,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&wasChecked](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &wasChecked]() {
                for (QAction *action : menu->actions()) {
                    if (action->isCheckable() && action->text() == i18nc("@action:inmenu", "Hide AppleAPFSMedia Placeholders")) {
                        wasChecked = action->isChecked();
                        action->trigger();
                        break;
                    }
                }
                menu->close();
            });
        },
        Qt::SingleShotConnection);
    triggerContextMenuEmptyArea(first);
    QVERIFY(wasChecked);
    QVERIFY(!settings->hideAppleApfsMedia());
    const KConfig config(QStringLiteral("dolphinrc"));
    QVERIFY(!config.group(QStringLiteral("PlacesPanel")).readEntry("HideAppleApfsMedia", true));

    first.doItemsLayout();
    second.doItemsLayout();
    QVERIFY(!first.isRowHidden(fixed.row()));
    QVERIFY(!first.isRowHidden(removable.row()));
    QVERIFY(second.isRowHidden(fixed.row()));
    QVERIFY(second.isRowHidden(removable.row()));
    QVERIFY(model->isHidden(fixed));
    QVERIFY(model->isGroupHidden(KFilePlacesModel::RemovableDevicesType));

    model->setGroupHidden(KFilePlacesModel::RemovableDevicesType, false);
    model->setPlaceHidden(fixed, false);
    second.setShowAll(true);
    second.doItemsLayout();
    QVERIFY(!second.isRowHidden(fixed.row()));
    QVERIFY(!second.isRowHidden(removable.row()));

    settings->setHideAppleApfsMedia(true);
    QVERIFY(settings->save());
    first.doItemsLayout();
    second.doItemsLayout();
    QVERIFY(first.isRowHidden(fixed.row()));
    QVERIFY(second.isRowHidden(removable.row()));
}

void PlacesPanelTest::testMacSystemMounts()
{
    auto *settings = PlacesPanelSettings::self();
    const bool previousSystemFilter = settings->hideMacSystemMounts();
    const bool previousPlaceholderFilter = settings->hideAppleApfsMedia();
    const auto restoreFilters = qScopeGuard([=]() {
        settings->setHideMacSystemMounts(previousSystemFilter);
        settings->setHideAppleApfsMedia(previousPlaceholderFilter);
        settings->save();
    });
    settings->setHideMacSystemMounts(true);
    settings->setHideAppleApfsMedia(true);
    QVERIFY(settings->save());

    PlacesPanel panel(nullptr);
    auto *model = qobject_cast<KFilePlacesModel *>(panel.model());
    QVERIFY(model);
    QTRY_VERIFY(findDevice(model, QStringLiteral("asset")).isValid());

    const QUrl bookmarkUrl = QUrl::fromLocalFile(QStringLiteral("/System/Library/AssetsV2/asset/.AssetData"));
    model->addPlace(QStringLiteral("iOS Simulator"), bookmarkUrl);
    QPersistentModelIndex bookmark;
    for (int row = 0; row < model->rowCount(); ++row) {
        const QModelIndex index = model->index(row, 0);
        if (!model->isDevice(index) && model->url(index) == bookmarkUrl) {
            bookmark = index;
            break;
        }
    }
    QVERIFY(bookmark.isValid());
    const auto removeBookmark = qScopeGuard([model, bookmark]() {
        model->removePlace(bookmark);
    });

    const QStringList systemMounts = {
        QStringLiteral("asset"),
        QStringLiteral("ddi"),
        QStringLiteral("core-simulator"),
        QStringLiteral("cryptex"),
        QStringLiteral("cryptex-alias"),
        QStringLiteral("support"),
        QStringLiteral("preboot-cryptex"),
    };
    panel.doItemsLayout();
    for (const auto &name : systemMounts) {
        const QModelIndex index = findDevice(model, name);
        QVERIFY2(index.isValid(), qPrintable(name));
        QVERIFY2(panel.isRowHidden(index.row()), qPrintable(name));
        QVERIFY(!model->isHidden(index));
    }
    QVERIFY(!panel.isRowHidden(bookmark.row()));
    for (const auto &name :
         {QStringLiteral("external"), QStringLiteral("root"), QStringLiteral("lookalike"), QStringLiteral("data-descendant"), QStringLiteral("host")}) {
        const QModelIndex index = findDevice(model, name);
        QVERIFY2(index.isValid(), qPrintable(name));
        QVERIFY2(!panel.isRowHidden(index.row()), qPrintable(name));
    }

    const QPersistentModelIndex asset(findDevice(model, QStringLiteral("asset")));
    const auto restoreAsset = qScopeGuard([model, asset]() {
        model->setPlaceHidden(asset, false);
    });
    model->setPlaceHidden(asset, true);

    bool wasChecked = false;
    connect(
        &panel,
        &KFilePlacesView::contextMenuAboutToShow,
        this,
        [&wasChecked](const QModelIndex &, QMenu *menu) {
            QTimer::singleShot(0, menu, [menu, &wasChecked]() {
                for (QAction *action : menu->actions()) {
                    if (action->isCheckable() && action->text() == i18nc("@action:inmenu", "Hide macOS System Mounts")) {
                        wasChecked = action->isChecked();
                        action->trigger();
                        break;
                    }
                }
                menu->close();
            });
        },
        Qt::SingleShotConnection);
    triggerContextMenuEmptyArea(panel);
    QVERIFY(wasChecked);
    QVERIFY(!settings->hideMacSystemMounts());
    QVERIFY(settings->hideAppleApfsMedia());
    const KConfig config(QStringLiteral("dolphinrc"));
    QVERIFY(!config.group(QStringLiteral("PlacesPanel")).readEntry("HideMacSystemMounts", true));

    PlacesPanel reopened(nullptr);
    reopened.doItemsLayout();
    QVERIFY(reopened.isRowHidden(asset.row()));
    const QModelIndex placeholder = findDevice(model, QStringLiteral("fixed-media"));
    QVERIFY(placeholder.isValid());
    QVERIFY(reopened.isRowHidden(placeholder.row()));
    reopened.setShowAll(true);
    reopened.doItemsLayout();
    for (const auto &name : systemMounts) {
        QVERIFY2(!reopened.isRowHidden(findDevice(model, name).row()), qPrintable(name));
    }

    settings->setHideMacSystemMounts(true);
    QVERIFY(settings->save());
    reopened.doItemsLayout();
    for (const auto &name : systemMounts) {
        QVERIFY2(reopened.isRowHidden(findDevice(model, name).row()), qPrintable(name));
    }
    QVERIFY(model->isHidden(asset));
}

void PlacesPanelTest::testMacViewportMargins()
{
    PlacesPanel panel(nullptr);
    panel.resize(170, 260);
    panel.show();
    const QRect viewport = panel.viewport()->geometry();
    QCOMPARE(viewport.left(), 12);
    QCOMPARE(viewport.top(), 5);
    QVERIFY(panel.rect().right() - viewport.right() >= 4);

    const QModelIndex index = panel.model()->index(0, 0);
    QTRY_VERIFY(panel.visualRect(index).isValid());
    const QPoint itemPosition = panel.visualRect(index).bottomLeft() + QPoint(4, -3);
    QCOMPARE(panel.indexAt(itemPosition), index);
    panel.selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);

    QModelIndexList menuIndexes;
    connect(&panel, &KFilePlacesView::contextMenuAboutToShow, this, [&menuIndexes](const QModelIndex &index, QMenu *menu) {
        menuIndexes.append(index);
        QTimer::singleShot(0, menu, &QMenu::close);
    });

    const QPoint itemGlobal = panel.viewport()->mapToGlobal(itemPosition);
    QContextMenuEvent overItem(QContextMenuEvent::Mouse, itemPosition, itemGlobal);
    QApplication::sendEvent(panel.viewport(), &overItem);
    QCOMPARE(menuIndexes, QModelIndexList{index});

    panel.selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
    const QPoint marginPosition(3, viewport.top() + itemPosition.y());
    QContextMenuEvent overMargin(QContextMenuEvent::Mouse, marginPosition, panel.mapToGlobal(marginPosition));
    QApplication::sendEvent(&panel, &overMargin);
    QCOMPARE(menuIndexes.size(), 2);
    QVERIFY(!menuIndexes.constLast().isValid());
}
#endif

QTEST_MAIN(PlacesPanelTest)

#include "placespaneltest.moc"
